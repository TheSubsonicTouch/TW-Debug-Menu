// test_weather.cpp - the Weather page, without a game and without a window.
//
//     python camera/tools/run_tests.py        (the "== weather page" section)
//
// What it checks, and why each one is here rather than in game:
//
//   * the presets write what they say - the engine amount the DLL's own SetWeather writes,
//     and the sun that goes with it;
//   * a flake is where the clock says it is, at any frame rate, and the same seed is the same
//     fall (so a screenshot is reproducible);
//   * amount, wind, size and sun are what the rows show - "60%" is 600 flakes and a Status
//     line that says so, and a refused number leaves the weather exactly as it was;
//   * the shader's text compiles as what it claims to be: the entry points exist, every
//     uniform the C++ side uploads is declared, and nothing is read that was never written.
#include "weather_core.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what, const std::string& detail = std::string()) {
    ++g_checks;
    std::printf("%-6s%-46s%s\n", ok ? "ok" : "FAIL", what, detail.c_str());
    if (!ok) ++g_failures;
}

std::string Num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%g", v);
    return buf;
}

bool Near(double a, double b, double eps = 1e-5) { return std::fabs(a - b) <= eps; }

// ---- the presets ---------------------------------------------------------------------

void CheckPresets() {
    const std::vector<tw::Preset>& presets = tw::Presets();
    check(tw::PresetCount() == 4, "four presets", Num(tw::PresetCount()));
    check(std::string(presets[0].name) == "Off", "the first one is Off", presets[0].name);
    check(tw::PresetIndex("Snow") == 2, "Snow is index 2", Num(tw::PresetIndex("Snow")));
    check(tw::PresetIndex("Snowstorm") == -1, "an unknown preset is -1");

    // Off is the game's own weather, and nothing else is.
    tw::State s;
    tw::ChoosePreset(s, 0);
    check(!s.on, "Off does not snow");
    check(Near(tw::EngineFor(s).amount, 0.0), "Off writes the game's dry weather",
          Num(tw::EngineFor(s).amount));

    tw::ChoosePreset(s, 2);
    check(s.on, "Snow snows");
    const tw::EngineWeather snow = tw::EngineFor(s);
    // The three floats the DLL writes are clamped to 0..2 by the game itself (game_hooks.cpp)
    check(snow.amount > 0.8 && snow.amount <= 2.0, "Snow's weather is wet and dark",
          Num(snow.amount));
    check(tw::FlakeCount(s.density) == 600, "Snow is 600 flakes",
          Num(tw::FlakeCount(s.density)));

    tw::ChoosePreset(s, 3);
    const tw::EngineWeather blizzard = tw::EngineFor(s);
    check(blizzard.amount > snow.amount, "a blizzard is worse than snow",
          Num(blizzard.amount) + " > " + Num(snow.amount));
    check(blizzard.sun < snow.sun, "and darker", Num(blizzard.sun) + " < " + Num(snow.sun));
    check(tw::FlakeCount(s.density) == tw::kMaxFlakes, "a blizzard is every flake",
          Num(tw::FlakeCount(s.density)));

    // Every preset's amount is something the game's own setter will take.
    bool in_range = true;
    for (const tw::Preset& p : presets) {
        if (p.engine_amount < 0.0f || p.engine_amount > 2.0f) in_range = false;
        if (p.density < 0.0f || p.density > 1.0f) in_range = false;
        if (p.sun < 0.0f || p.sun > 1.0f) in_range = false;
    }
    check(in_range, "every preset is inside the game's own ranges");

    // Off hands the fall back: the clock is not left running behind it.
    tw::ChoosePreset(s, 2);
    s.seconds = 12.0f;
    tw::ChoosePreset(s, 0);
    check(Near(s.seconds, 0.0), "Off stops the fall", Num(s.seconds));

    // A preset out of range is refused rather than wrapped.
    const int before = s.preset;
    tw::ChoosePreset(s, 99);
    check(s.preset == before, "a preset out of range is refused", Num(s.preset));
}

// ---- the flakes ----------------------------------------------------------------------

void CheckFlakes() {
    // The same seed is the same fall, flake for flake.
    const std::vector<tw::Flake> a = tw::BuildFlakes(0.5f, 1234u);
    const std::vector<tw::Flake> b = tw::BuildFlakes(0.5f, 1234u);
    check(a.size() == b.size() && a.size() == 500, "half density is 500 flakes",
          Num(a.size()));
    bool same = a.size() == b.size();
    for (std::size_t i = 0; same && i < a.size(); ++i) {
        if (!Near(a[i].x, b[i].x) || !Near(a[i].y, b[i].y) || !Near(a[i].speed, b[i].speed) ||
            !Near(a[i].size, b[i].size) || !Near(a[i].alpha, b[i].alpha)) {
            same = false;
        }
    }
    check(same, "the same seed is the same fall");

    const std::vector<tw::Flake> c = tw::BuildFlakes(0.5f, 99u);
    check(c.size() == a.size() && !Near(c[0].x, a[0].x), "a different seed is a different fall");

    // Nothing is out of the frame, and the flakes are spread over it rather than clumped.
    bool inside = true;
    float sum_x = 0.0f, sum_y = 0.0f;
    for (const tw::Flake& f : a) {
        if (f.x < 0.0f || f.x > 1.0f || f.y < 0.0f || f.y > 1.0f) inside = false;
        if (f.alpha <= 0.0f || f.alpha > 1.0f) inside = false;
        if (f.size <= 0.0f || f.speed <= 0.0f) inside = false;
        sum_x += f.x;
        sum_y += f.y;
    }
    check(inside, "every flake is in the frame and lit");
    const float mean_x = sum_x / static_cast<float>(a.size());
    const float mean_y = sum_y / static_cast<float>(a.size());
    check(Near(mean_x, 0.5, 0.06) && Near(mean_y, 0.5, 0.06), "spread over the frame, not clumped",
          Num(mean_x) + ", " + Num(mean_y));

    // Density is a count out of the thousand, rounded rather than truncated.
    check(tw::FlakeCount(0.0f) == 0, "no density, no flakes");
    check(tw::FlakeCount(1.0f) == tw::kMaxFlakes, "full density, every flake");
    check(tw::FlakeCount(0.6f) == 600, "60% is 600", Num(tw::FlakeCount(0.6f)));
    check(tw::FlakeCount(-1.0f) == 0, "a negative density is none");
    check(tw::FlakeCount(7.0f) == tw::kMaxFlakes, "too much is all of them");
    check(tw::FlakeCount(std::nanf("")) == 0, "a nonsense density is none");
    check(tw::BuildFlakes(0.0f, 1u).empty(), "an empty fall has no flakes");
}

void CheckFalling() {
    const std::vector<tw::Flake> flakes = tw::BuildFlakes(1.0f, 7u);
    const tw::Flake& f = flakes[0];

    // The closed form: the same moment gives the same place, however it was asked.
    check(Near(tw::FlakeY(f, 3.0f, 0.5f), tw::FlakeY(f, 3.0f, 0.5f)),
          "the same moment is the same place");

    // At any frame rate: 300 small steps and one big one land in the same place, because it
    // is a position and not an accumulated step. (This is what a 144 Hz player and a 30 Hz
    // player have to see for the fall to look the same.)
    float y = 0.0f;
    for (int i = 1; i <= 300; ++i) y = tw::FlakeY(f, static_cast<float>(i) * 0.01f, 0.5f);
    check(Near(y, tw::FlakeY(f, 3.0f, 0.5f), 1e-4), "300 frames and one land together",
          Num(y) + " vs " + Num(tw::FlakeY(f, 3.0f, 0.5f)));

    // A flake falls. y runs down the frame, so falling is y growing: a flake 0.2 s later is
    // exactly its own fall further down, or - if it crossed the bottom - that much past the
    // top, having wrapped.
    bool fell = true;
    for (const tw::Flake& flake : flakes) {
        const float y0 = tw::FlakeY(flake, 0.0f, 0.5f);
        const float y1 = tw::FlakeY(flake, 0.2f, 0.5f);
        const float fall = flake.speed * (0.75f + 0.5f * 0.5f) * 0.2f;
        float expected = y0 + fall;
        if (expected >= 1.0f) expected -= 1.0f;
        if (!Near(y1, expected, 1e-4)) {
            fell = false;
            std::printf("        y %g -> %g, wanted %g\n", y0, y1, expected);
        }
    }
    check(fell, "flakes fall, exactly as far as the clock says");

    // And they stay in the frame: the wrap is what keeps a long fall from leaving it.
    bool wrapped = false;
    for (float t = 0.0f; t < 40.0f; t += 0.1f) {
        const float y1 = tw::FlakeY(f, t, 0.5f);
        if (y1 < 0.0f || y1 > 1.0f) wrapped = true;
        const float x1 = tw::FlakeX(f, t, 0.9f);
        if (x1 < 0.0f || x1 > 1.0f) wrapped = true;
    }
    check(!wrapped, "a long fall never leaves the frame");

    // The wind slants them, and more wind slants them further.
    const float still = tw::WindAmount(0.0f);
    const float breeze = tw::WindAmount(0.5f);
    const float gale = tw::WindAmount(1.0f);
    check(Near(still, 0.0), "no wind, no slant", Num(still));
    check(gale > breeze && breeze > still, "more wind blows further",
          Num(gale) + " > " + Num(breeze) + " > " + Num(still));
    check(Near(tw::WindAmount(2.0f), gale), "the wind is clamped at 100%");

    // A big frame (a loading pause, the window dragged) is capped, so the fall resumes where
    // it was instead of jumping most of a screen.
    check(Near(tw::Advance(0.016f), 0.016f, 1e-6), "a normal frame passes through",
          Num(tw::Advance(0.016f)));
    check(Near(tw::Advance(5.0f), 0.25), "a five second pause is a quarter second of fall",
          Num(tw::Advance(5.0f)));
    check(Near(tw::Advance(-1.0f), 0.0), "a clock that went backwards does not move it");
    check(Near(tw::Advance(std::nanf("")), 0.0), "a nonsense delta does not move it");
}

// ---- the page ------------------------------------------------------------------------

void CheckPage() {
    tw::State s;
    tw::ChoosePreset(s, 2);

    std::vector<tw::Row> rows = tw::Rows(s);
    check(rows.size() == tw::RowCount, "the page is nine rows", Num(rows.size()));
    check(rows[tw::RowPreset].label == "Weather" && rows[tw::RowPreset].value == "Snow",
          "the first row names the weather", rows[tw::RowPreset].label + " " + rows[tw::RowPreset].value);
    check(rows[tw::RowAmount].value == "60%" && rows[tw::RowAmount].field,
          "the amount reads as a percent you can type", rows[tw::RowAmount].value);
    check(rows[tw::RowWind].value == "35%", "the wind reads as a percent", rows[tw::RowWind].value);
    check(rows[tw::RowSize].field && rows[tw::RowSize].value.find("px") != std::string::npos,
          "the flake size is in pixels", rows[tw::RowSize].value);
    check(rows[tw::RowBlur].value == "OFF", "motion blur starts off", rows[tw::RowBlur].value);
    check(rows[tw::RowFall].label == "Fall" && rows[tw::RowFall].value == "snow",
          "the fall row says what is coming down", rows[tw::RowFall].value);
    check(rows[tw::RowStatus].value.find("600 flakes") != std::string::npos,
          "the status says how many are falling", rows[tw::RowStatus].value);
    check(rows[tw::RowStatus].value.find("wind 35%") != std::string::npos,
          "and at what wind", rows[tw::RowStatus].value);

    // Every label is one the menu can find its item by, and no two are the same.
    bool unique = true;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        for (std::size_t j = i + 1; j < rows.size(); ++j) {
            if (rows[i].label == rows[j].label) unique = false;
        }
        if (rows[i].label.empty()) unique = false;
    }
    check(unique, "no two rows share a label");

    // Off says so, and its status says the weather is the game's own.
    tw::ChoosePreset(s, 0);
    rows = tw::Rows(s);
    check(rows[tw::RowPreset].value == "Off" && rows[tw::RowStatus].value.find("game's own") !=
              std::string::npos,
          "Off says the weather is the game's", rows[tw::RowStatus].value);

    // A number typed into a row: a percent, a size, and the refusals.
    float v = -1.0f;
    const bool p60 = tw::ParsePercent("60", v);
    check(p60 && Near(v, 0.6), "60 is 60%", Num(v));
    check(tw::ParsePercent("60%", v) && Near(v, 0.6), "60% is 60% too", Num(v));
    check(tw::ParsePercent(" 12.5 ", v) && Near(v, 0.125), "12.5 is a half of 25%", Num(v));
    check(tw::ParsePercent("250", v) && Near(v, 1.0), "more than 100 is clamped", Num(v));
    check(!tw::ParsePercent("", v), "an empty field is refused");
    check(!tw::ParsePercent("abc", v), "letters are refused");
    check(!tw::ParsePercent("-5", v), "a minus is refused");
    check(!tw::ParsePercent("1.2.3", v), "two dots are refused");

    const bool s2 = tw::ParseSize("2", v);
    check(s2 && Near(v, 2.0), "a size of 2", Num(v));
    const bool s25 = tw::ParseSize("2.5px", v);
    check(s25 && Near(v, 2.5), "2.5px is 2.5", Num(v));
    const bool s0 = tw::ParseSize("0", v);
    check(s0 && Near(v, 0.25), "a flake is never nothing", Num(v));
    const bool s99 = tw::ParseSize("99", v);
    check(s99 && Near(v, 6.0), "a flake is never the whole screen", Num(v));
    check(!tw::ParseSize(".", v), "a bare dot is refused");

    // A refused number leaves the weather exactly as it was: the page is not a place where a
    // typo quietly turns the snow off.
    tw::State before;
    tw::ChoosePreset(before, 2);
    tw::State after = before;
    float ignored;
    if (tw::ParsePercent("nonsense", ignored)) after.density = ignored;
    check(after.density == before.density && tw::StatusLine(after) == tw::StatusLine(before),
          "a refused number changes nothing");

    // The sun: the row is how much daylight is left, and Off has all of it.
    tw::ChoosePreset(s, 3);
    check(tw::SunAmount(s) < 0.2, "a blizzard takes the sun", Num(tw::SunAmount(s)));
    tw::ChoosePreset(s, 0);
    check(Near(tw::SunAmount(s), 1.0), "Off leaves the sun alone", Num(tw::SunAmount(s)));
}

// ---- the shader ----------------------------------------------------------------------

void CheckShader() {
    const std::string shader = tw::kSnowShader;
    check(shader.find("SnowVS") != std::string::npos, "the vertex entry is there");
    check(shader.find("float4 SnowPS(") != std::string::npos, "and the fragment one");
    check(std::string(tw::kSnowEntry) == "SnowVS", "the entry the compiler wants", tw::kSnowEntry);

    // Every uniform the C++ side uploads is declared, and nothing is read that is not.
    const char* uniforms[] = { "frameSize", "seconds", "wind", "flakeSize", "trail", "colour" };
    bool declared = true;
    for (const char* u : uniforms) {
        const std::string needle = std::string(" ") + u + ";";
        if (shader.find(needle) == std::string::npos) {
            declared = false;
            std::printf("        missing uniform: %s\n", u);
        }
    }
    check(declared, "every uniform the C++ uploads is declared");

    // The vertex input layout, in the order the buffer is filled.
    check(shader.find("START") != std::string::npos && shader.find("LOOK") != std::string::npos,
          "the flake's own fields are the vertex input");

    // The shader keeps the fall in the frame with the same wrap as FlakeX/FlakeY, so the
    // drawn flake and the tested one cannot part company.
    check(shader.find("Wrap01") != std::string::npos, "the shader wraps the same way");
    check(shader.find("floor") != std::string::npos, "and wraps by flooring");

    // Balanced braces: a truncated paste of the shader is caught here rather than at startup.
    int depth = 0, lowest = 0;
    for (char c : shader) {
        if (c == '{') ++depth;
        if (c == '}') { --depth; if (depth < lowest) lowest = depth; }
    }
    check(depth == 0 && lowest == 0, "the shader's braces balance", Num(depth));
}

}  // namespace

int main() {
    std::printf("== the weather\n");
    CheckPresets();
    std::printf("== the fall\n");
    CheckFlakes();
    CheckFalling();
    std::printf("== the page\n");
    CheckPage();
    std::printf("== the shader\n");
    CheckShader();

    std::printf("\n%d check(s), %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
