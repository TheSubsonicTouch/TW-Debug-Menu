// weather_menu.cpp - the Weather page in the menu, and the snow over the frame.
//
// See weather_core.h for what the page is and why the snow is drawn rather than asked for.
// The split is the one the rest of camera/patch uses: the model is in weather_core.cpp and
// compiled by camera/patch/test_weather.cpp on any machine, and what needs the menu and the
// renderer is here, behind TW_HAVE_MENU (which the test build turns off).
//
//     menu_core.cpp   patched  tw::AddWeatherRows(menu), beside the other sections
//     win_menu.cpp    patched  tw::TickWeather(dt), and tw::DrawSnow() over the frame
#include "weather_core.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef TW_WEATHER_TEST
#define TW_HAVE_MENU 0
#else
#include <windows.h>
#include <d3d11.h>

#include "imgui.h"
#include "menu_core.h"
#define TW_HAVE_MENU 1
#endif

namespace tw {
namespace {

#if TW_HAVE_MENU

State g_state;
std::vector<Flake> g_flakes;
unsigned g_flake_seed = 0x5eed1234u;   // one fall for the session, so it does not reshuffle
int g_typing = -1;                     // which number row is being typed into, else -1
std::string g_typed;
std::string g_problem;                 // why the last typed number was refused
float g_wanted_amount = -1.0f;         // the engine weather the page asks for, not yet queued
float g_handed_amount = -1.0f;         // the engine weather already handed to the game thread

// What the page shows: the state's rows, with the row being typed into showing the typing.
std::vector<Row> ShownRows() {
    std::vector<Row> rows = Rows(g_state);
    if (g_typing >= 0 && g_typing < static_cast<int>(rows.size())) {
        rows[static_cast<std::size_t>(g_typing)].value = g_typed + "_";
    }
    return rows;
}

// A row's value is "label < value >" everywhere else in this menu, so the page keeps the
// same shape: the value is the row's one option, which the menu draws in the brackets.
std::string ValueOf(const Row& row) { return row.value; }

// Enter on a row. The preset row walks the presets (a Selector), the switch rows flip, the
// number rows start typing, and the status row says what it is looking at.
void Activate(Menu& menu, int row) {
    switch (row) {
    case RowPreset: {
        ChoosePreset(g_state, (g_state.preset + 1) % PresetCount());
        menu.setStatus(StatusLine(g_state));
        break;
    }
    case RowAmount:
    case RowWind:
    case RowSize:
    case RowSun:
        g_typing = row;
        g_typed.clear();
        menu.setStatus("Type a number, Enter takes it, Escape drops it");
        break;
    case RowKeep:
        // Not a switch: the fall keeps falling whatever the menu is doing, and the row says
        // so. Enter on it reports that rather than pretending to turn it on.
        menu.setStatus(g_state.on ? "The snow falls with the menu closed too"
                                  : "No snow to fall - pick a weather above");
        break;
    case RowBlur:
        g_state.motion_blur = !g_state.motion_blur;
        menu.setStatus(g_state.motion_blur ? "Motion blur: trails" : "Motion blur: off");
        break;
    case RowStatus:
        menu.setStatus(StatusLine(g_state));
        break;
    default:
        break;
    }
}

// A number typed into a row: digits, a dot and a percent sign, the same keys the Session
// page takes. Enter or Escape finishes; the rest is refused here rather than stored.
bool TypingKey(int vk, bool& finished) {
    finished = false;
    if (g_typing < 0) return false;
    const char c = static_cast<char>(vk);
    const bool digit = vk >= '0' && vk <= '9';
    const bool pad = vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9;
    if (digit || pad) {
        if (g_typed.size() < 6) g_typed.push_back(static_cast<char>('0' + (vk & 0x0f) % 10));
        return true;
    }
    if (vk == VK_OEM_PERIOD || vk == VK_DECIMAL) {
        if (g_typed.find('.') == std::string::npos && g_typed.size() < 6) g_typed.push_back('.');
        return true;
    }
    if (vk == VK_BACK) {
        if (!g_typed.empty()) g_typed.pop_back();
        return true;
    }
    if (vk == VK_RETURN || vk == VK_ESCAPE) {
        finished = true;
        return true;
    }
    (void)c;
    return false;
}

#endif  // TW_HAVE_MENU

}  // namespace

// ---- the page ------------------------------------------------------------------------

void AddWeatherRows(Menu& menu) {
#if TW_HAVE_MENU
    if (g_flakes.empty()) g_flakes = BuildFlakes(0.0f, g_flake_seed);
    // A fresh menu is the game's own weather; the presets are all in the row.
    const std::vector<Row> rows = ShownRows();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        MenuItem item;
        item.label = rows[i].label;
        item.kind = ItemKind::Selector;
        item.options.assign(1, ValueOf(rows[i]));
        menu.addItem(item);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        MenuItem* item = menu.findItem(rows[i].label);
        if (!item) continue;
        const int which = static_cast<int>(i);
        item->onPick = [&menu, which](const std::string&) {
            Activate(menu, which);
            return std::string();
        };
    }
#else
    (void)menu;
#endif
}

#if TW_HAVE_MENU
namespace {

// The row's value follows the state every frame, whether or not the page was touched: the
// preset row reads the preset's name, the number rows their numbers, and the Status row
// what the fall is doing.
void SyncRows(Menu& menu) {
    const std::vector<Row> rows = ShownRows();
    for (const Row& row : rows) {
        MenuItem* item = menu.findItem(row.label);
        if (!item || item->options.empty()) continue;
        if (item->options[0] != row.value) item->options[0] = row.value;
    }
}

}  // namespace
#endif

void TickWeatherMenu(Menu& menu) {
#if TW_HAVE_MENU
    SyncRows(menu);
#else
    (void)menu;
#endif
}

void TickWeather(float dt) {
#if TW_HAVE_MENU
    // The caller hands in the frame's delta (ImGui's own, from the presentation time), so the
    // fall keeps time at the speed the game is actually running and stops when it stops. A
    // loading pause arrives as one huge delta and is capped here, not in the caller.
    const float step = Advance(dt);

    // The engine's own weather follows the page. It is not written from here: a write into
    // the game's memory goes through the menu's job queue, which lives in win_menu.cpp, and
    // this hand-over is how the queue learns there is one to make (WeatherTakeEngineAmount).
    g_wanted_amount = EngineFor(g_state).amount;
    if (!g_state.on) {
        // Off: the fall is not kept running behind the scenes, and there is one flake list
        // for as long as the weather is off, so switching it on does not allocate. The
        // engine weather is still asked for once - that is what hands the game's own
        // weather back after a fall.
        g_wanted_amount = EngineFor(g_state).amount;
        return;
    }
    g_state.seconds += step;
    const int flakes = FlakeCount(g_state.density);
    if (static_cast<int>(g_flakes.size()) != flakes) {
        g_flakes = BuildFlakes(g_state.density, g_flake_seed + static_cast<unsigned>(flakes));
    }
#else
    (void)dt;
#endif
}

// ---- the keys ------------------------------------------------------------------------

bool WeatherTakeEngineAmount(float& amount) {
#if TW_HAVE_MENU
    // True once, the first frame after the page's weather changed: the caller queues the
    // write, and a still snow does not ask again. A write into the game's memory belongs on
    // the game thread, so nothing here touches it.
    if (g_wanted_amount == g_handed_amount) return false;
    g_handed_amount = g_wanted_amount;
    amount = g_wanted_amount;
    return true;
#else
    (void)amount;
    return false;
#endif
}

bool WeatherTyping() {
#if TW_HAVE_MENU
    return g_typing >= 0;
#else
    return false;
#endif
}

bool WeatherKey(int vk) {
#if TW_HAVE_MENU
    if (g_typing < 0) return false;
    bool finished = false;
    if (!TypingKey(vk, finished)) return false;
    if (finished) {
        bool accepted = false;
        if (vk == VK_RETURN) {
            switch (g_typing) {
            case RowAmount: { float v; if (ParsePercent(g_typed, v)) { g_state.density = v; accepted = true; } break; }
            case RowWind:   { float v; if (ParsePercent(g_typed, v)) { g_state.wind = v; accepted = true; } break; }
            case RowSize:   { float v; if (ParseSize(g_typed, v)) { g_state.size = v; accepted = true; } break; }
            case RowSun:    { float v; if (ParsePercent(g_typed, v)) { g_state.sun = v; accepted = true; } break; }
            default: break;
            }
        }
        if (!accepted && vk == VK_RETURN) g_problem = "not a number - left as it was";
        if (accepted) g_problem.clear();
        g_typing = -1;
        g_typed.clear();
    }
    return true;
#else
    (void)vk;
    return false;
#endif
}

const char* WeatherProblem() {
#if TW_HAVE_MENU
    return g_problem.empty() ? "" : g_problem.c_str();
#else
    return "";
#endif
}

void WeatherClearProblem() {
#if TW_HAVE_MENU
    g_problem.clear();
#endif
}

// ---- the drawing ---------------------------------------------------------------------

void BuildSnowDrawList(std::vector<Flake>& out, float seconds) {
    (void)seconds;
    out.clear();
#if TW_HAVE_MENU
    if (!g_state.on) return;
    out = g_flakes;
#endif
}

void DrawSnow() {
#if TW_HAVE_MENU
    if (!g_state.on) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (size.x <= 0.0f || size.y <= 0.0f) return;

    // The haze the Sun row stands for: a flat wash over the picture, drawn first so the
    // flakes are on top of it. Low sun is a thicker wash, and a blizzard a whiter one.
    const float wash = (1.0f - SunAmount(g_state)) * 0.22f;
    if (wash > 0.004f) {
        dl->AddRectFilled(ImVec2(0, 0), size,
                          ImGui::GetColorU32(ImVec4(0.86f, 0.90f, 0.96f, wash)));
    }

    const float trail = g_state.motion_blur ? 1.0f : 0.0f;
    const ImU32 colour = ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    for (const Flake& f : g_flakes) {
        const float x = FlakeX(f, g_state.seconds, g_state.wind) * size.x;
        const float y = FlakeY(f, g_state.seconds, g_state.wind) * size.y;
        const float r = 0.5f * g_state.size * f.size;
        const float a = f.alpha;
        const ImU32 c = ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, a));
        // A trail is the flake's own line, behind it: the same flake a moment ago, drawn
        // with the same arithmetic so the trail follows the drift and the wind.
        if (trail > 0.0f) {
            const float px = FlakeX(f, g_state.seconds - 0.06f, g_state.wind) * size.x;
            const float py = FlakeY(f, g_state.seconds - 0.06f, g_state.wind) * size.y;
            dl->AddLine(ImVec2(px, py), ImVec2(x, y),
                        ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, a * 0.45f)),
                        r * 1.2f);
        }
        dl->AddCircleFilled(ImVec2(x, y), r, c, 8);
    }
    (void)colour;
#endif
}

}  // namespace tw
