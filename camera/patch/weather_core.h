// weather_core.h - the debug menu's Weather page: presets, snowfall, wind, and the shader.
//
// The game's own weather is one number. The DLL already writes it (game_hooks.cpp's
// SetWeather, the three floats at the weather singleton's +0x34..+0x3c, clamped 0..2), and
// what that number does is the game's business: a wet street, more or less light. There is
// no snow in it - the engine's presets are Sunny, Cloudy, Light rain and Heavy rain, and the
// authoring tools it shipped with have no snowfall layer to ask for. So a snowed-in Los
// Santos is not something the engine can be told to draw, the same way its sky colours are
// not something outside the resource was able to write (see Docs, build 31).
//
// What this page does instead is what build 31 does for the sky: the part the engine cannot
// be asked for is drawn, by the menu's own renderer, over the frame it is already drawing.
// Snow is a few thousand points falling in the camera's frame, with a wind, a drift and a
// size of their own, drawn behind the menu's window so the falling flakes do not cover it.
// Beside that the page sets the engine's own weather amount (so the light and the wet
// street agree with the snow) and turns the sun down (so a snowstorm is not lit like noon).
//
// Everything decidable without a window is here and tested by camera/patch/test_weather.cpp:
// the presets and what each one writes, the falls' arithmetic (where a flake is after t
// seconds, wrapped to the frame), the density a percent of a thousand flakes is, and the
// shader's source and its compile errors. The drawing itself is behind TW_HAVE_MENU.
//
//     Weather            < Off | Flurries | Snow | Blizzard >   Enter: walk the presets
//     Fall               < snow >       what is coming down (the presets' own fall)
//     Amount             < 60% >        Enter: type a number
//     Wind               < 30% >
//     Flake size         < 2 px >
//     Sun                < 25% >        how far the sun is turned down
//     Snow keeps falling while the menu is closed
//     Motion blur        < ON >
//     Status             < Snow: 600 flakes, wind 30% >
#pragma once

#include <string>
#include <vector>

namespace tw {

// One flake, in the frame's own fractions rather than in pixels: x and y are 0..1 across the
// picture, so a fall looks the same at any resolution and does not have to be rebuilt when
// the window is resized.
struct Flake {
    float x = 0.0f;         // 0..1 across the frame
    float y = 0.0f;         // 0..1 down the frame
    float speed = 0.0f;     // frame-heights per second at 100% wind
    float size = 1.0f;      // pixels at 100% size
    float phase = 0.0f;     // where in its wander this flake is, 0..2pi
    float wander = 0.0f;    // how far it swings across, in frame fractions
    float alpha = 1.0f;     // its own opacity, so the fall has depth
};

// The engine's weather amount, 0..2, and the fields the DLL writes for a preset.
struct EngineWeather {
    float amount = 0.0f;    // the three floats at the weather singleton's +0x34..+0x3c
    float sun = 1.0f;       // 0..1, how much daylight is left (see SunAmount)
};

// Where one flake is at `seconds` into the fall.
//
// The fall is a closed form, not an integration: a flake that has fallen for t seconds is
// exactly where t says it is, whatever the frame rate was, and asking twice about the same
// moment gives the same answer. The vertical position wraps, so a flake leaving the bottom
// comes back in at the top; the horizontal wander is a sine of the flake's own phase, which
// keeps a flake drifting around its column instead of blowing off the side of the screen.
float FlakeX(const Flake& flake, float seconds, float wind);
float FlakeY(const Flake& flake, float seconds, float wind);

// The flakes for a density (0..1) out of kMaxFlakes, built from a seed so the same seed is
// the same fall - which is what the test checks, and what makes a screenshot reproducible.
constexpr int kMaxFlakes = 1000;
std::vector<Flake> BuildFlakes(float density, unsigned seed);

// How many flakes a density means, 0..kMaxFlakes.
int FlakeCount(float density);

// ---- the presets ---------------------------------------------------------------------
//
// A preset is a whole weather, not a number: the fall's speed and slant, the engine's
// amount, how much sun is left, and how thick the fog gets. "Off" is the game's own weather
// handed back untouched.

struct Preset {
    const char* name;
    float speed;            // frame-heights per second, before the wind
    float wind;             // 0..1, the default wind (the row can override it)
    float engine_amount;    // the game's own weather amount, 0..2
    float sun;              // how much sun is left, 0..1
    float density;          // 0..1, an empty street to a white-out
};

const std::vector<Preset>& Presets();
int PresetCount();
// The index of the preset with this name, or -1.
int PresetIndex(const std::string& name);

// ---- what the page acts on -----------------------------------------------------------

struct State {
    bool on = false;              // the snow is falling (a preset other than Off is chosen)
    int preset = 0;               // into Presets()
    float density = 0.6f;         // 0..1, as the Amount row shows it in percent
    float wind = 0.35f;           // 0..1, the wind row
    float size = 1.0f;            // 0.25..3, as the Flake size row shows it
    float sun = 0.25f;            // 0..1, how much daylight is left
    bool motion_blur = false;     // the overlay blends a trail behind the flakes
    float seconds = 0.0f;         // how long the fall has been going, for FlakeX/Y
};

// The eleven rows, in the order the page draws them, as (label, value). The value is what
// the row shows on the right; the action rows' value is their hint.
struct Row {
    std::string label;
    std::string value;
    bool field;             // Enter on it types a number rather than running it
};

enum PanelRow {
    RowPreset = 0,
    RowFall,
    RowAmount,
    RowWind,
    RowSize,
    RowSun,
    RowKeep,
    RowBlur,
    RowStatus,
    RowCount
};

std::vector<Row> Rows(const State& state);

// What the Status row says: "Snow: 600 flakes, wind 30%" or "Off: the game's own weather".
std::string StatusLine(const State& state);

// A preset chosen from the row: sets the state's preset, density, wind and sun to it. Off
// switches the snow off and hands the weather back.
void ChoosePreset(State& state, int preset);

// The sun, from the amount the top row is set to: 0..1, where 1 is the game's own.
float SunAmount(const State& state);

// The engine weather a state asks for, to be written by the game half.
EngineWeather EngineFor(const State& state);

// The wind in frame-fractions per second that a flake drifts at, from the wind row: 0 is
// straight down, 1 is a blizzard blowing across.
float WindAmount(float wind);

// The per-second advance of `state.seconds` and of the flake alpha's shimmer, from a delta
// in seconds. A long frame (a loading pause, the window being dragged) is capped, so the
// fall resumes where it was instead of jumping a whole screen when the game comes back.
float Advance(float dt);

// A number typed into the Amount/Wind/Size/Sun rows: "60" or "60%" is 0.6. Values outside
// 0..100 are clamped, and anything that is not a number is refused rather than read as 0.
bool ParsePercent(const std::string& text, float& out);
bool ParseSize(const std::string& text, float& out);

// ---- the shader ----------------------------------------------------------------------
//
// The flakes are drawn by a shader of the menu's own rather than by two hundred thousand
// ImGui circles, so the whole fall is one draw call and costs the same at 1000 flakes as at
// 100. The vertex shader places each flake's quad from the same closed form as FlakeX/FlakeY,
// so what the test checks is what is drawn.
extern const char* const kSnowShader;
extern const char* const kSnowEntry;     // "SnowVS", the entry the effects compiler wants

// ---- the menu half -------------------------------------------------------------------
//
// The rows, the keys and the drawing. Built only where there is a menu and a renderer
// (TW_HAVE_MENU, off in the test build); weather_menu.cpp is the only file that needs it.
class Menu;

// Adds the page's rows to a menu that is already built, in the order shown above.
void AddWeatherRows(Menu& menu);

// Once a frame while the menu is drawn: the rows follow the state.
void TickWeatherMenu(Menu& menu);

// Once a frame, whether the menu is open or not: the fall's clock advances and the flake
// list follows the Amount row. A fall set going keeps falling with the menu closed, which
// is the row that says so.
void TickWeather(float dt);

// The engine weather the page wants, once, on the first frame after it changed. The caller
// queues it (win_menu.cpp's job queue is where a write into the game's memory belongs), and
// a still snow asks for nothing, so this is not sixty writes a second. False when there is
// nothing new to write, or when the snow is off and the game's own weather is already back.
bool WeatherTakeEngineAmount(float& amount);

// True while a number row is being typed into, and the key that is typed into it. A digit,
// a dot, Backspace, Enter or Escape while typing; returns true when the page took it, in
// which case the menu's own handling is skipped. The same arrangement as the Session page's
// SessionTyping/SessionKey, and the same names win_menu.cpp's poller calls.
bool WeatherTyping();
bool WeatherKey(int vk);

// Why the last typed number was refused, for the Status row; empty when nothing was. It
// survives the frame it happened in, so the reason is on screen rather than gone before the
// draw.
const char* WeatherProblem();
void WeatherClearProblem();

// The snow itself, over the frame: a haze for the sun the fall takes away, then the flakes
// behind the menu's window so they never cover it. Does nothing when the snow is off.
void DrawSnow();

// The flakes the drawing will use, for a test that wants to look at them without a renderer.
void BuildSnowDrawList(std::vector<Flake>& out, float seconds);

}  // namespace tw
