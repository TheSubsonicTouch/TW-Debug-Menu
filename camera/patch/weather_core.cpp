// weather_core.cpp - the Weather page's model, its flakes and its shader, without a window.
//
// See weather_core.h for what the page is for and why the snow is drawn rather than asked
// for. Everything here is arithmetic and strings: it builds, and is checked, on any machine
// (camera/patch/test_weather.cpp). The menu rows and the drawing are in weather_menu.cpp,
// behind TW_HAVE_MENU.
#include "weather_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace tw {
namespace {

const float kPi = 3.14159265358979323846f;

// One step of a 32-bit generator, the same one on both sides of the build so a seed is a
// fall. Deterministic on purpose: the test can name the flakes it expects.
struct Rng {
    unsigned value;
    explicit Rng(unsigned seed) : value(seed ? seed : 0x9e3779b9u) {}
    unsigned next() {
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
        return value;
    }
    float unit() { return static_cast<float>(next() & 0xffffff) / static_cast<float>(0xffffff); }
    float range(float lo, float hi) { return lo + (hi - lo) * unit(); }
};

float Wrap01(float v) {
    v -= std::floor(v);
    return v < 0.0f ? v + 1.0f : v;
}

float Clamp01(float v) {
    if (!(v == v)) return 0.0f;    // NaN reads as off, not as the top of the range
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

}  // namespace

// ---- the flakes ----------------------------------------------------------------------

float FlakeX(const Flake& flake, float seconds, float wind) {
    // The wander is the flake's own sine, so it drifts around its column and comes back; the
    // wind is a steady slant on top of it. Both are in frame fractions, so the picture keeps
    // its shape when the window changes size.
    const float drift = std::sin(flake.phase + seconds * (0.4f + 0.6f * flake.wander));
    const float slant = WindAmount(wind) * seconds * (0.35f + 0.65f * flake.alpha);
    return Wrap01(flake.x + drift * flake.wander + slant);
}

float FlakeY(const Flake& flake, float seconds, float wind) {
    // frame-heights per second, faster in a stronger wind: the same fall at 60 fps and at
    // 144 fps, because it is a position and not a step.
    const float speed = flake.speed * (0.75f + 0.5f * wind);
    return Wrap01(flake.y + speed * seconds);
}

int FlakeCount(float density) {
    const float d = Clamp01(density);
    int n = static_cast<int>(d * static_cast<float>(kMaxFlakes) + 0.5f);
    if (n < 0) n = 0;
    if (n > kMaxFlakes) n = kMaxFlakes;
    return n;
}

std::vector<Flake> BuildFlakes(float density, unsigned seed) {
    Rng rng(seed);
    const int count = FlakeCount(density);
    std::vector<Flake> out;
    out.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        Flake f;
        // The near flakes are bigger, faster and more opaque than the far ones, which is
        // what makes a flat picture read as something with depth in it.
        const float depth = rng.unit();               // 0 far .. 1 near
        f.x = rng.unit();
        f.y = rng.unit();
        f.speed = 0.06f + 0.16f * depth;
        f.size = 0.7f + 2.3f * depth;
        f.phase = rng.range(0.0f, 2.0f * kPi);
        f.wander = 0.004f + 0.020f * depth;
        f.alpha = 0.35f + 0.65f * depth;
        out.push_back(f);
    }
    return out;
}

// ---- the presets ---------------------------------------------------------------------

const std::vector<Preset>& Presets() {
    // The names are the row's options, and the numbers are the whole weather: what the fall
    // does, what the engine is told, and how much light is left. "Off" is first so a fresh
    // menu is the game's own weather, with nothing to undo.
    static const std::vector<Preset> presets = {
        // name        speed   wind   engine  sun   density
        { "Off",       0.00f, 0.00f,  0.00f,  1.00f, 0.00f },
        { "Flurries",  0.09f, 0.18f,  0.55f,  0.55f, 0.22f },
        { "Snow",      0.13f, 0.35f,  1.10f,  0.25f, 0.60f },
        { "Blizzard",  0.22f, 0.90f,  1.90f,  0.08f, 1.00f },
    };
    return presets;
}

int PresetCount() { return static_cast<int>(Presets().size()); }

int PresetIndex(const std::string& name) {
    const std::vector<Preset>& presets = Presets();
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (name == presets[i].name) return static_cast<int>(i);
    }
    return -1;
}

// ---- what the page acts on -----------------------------------------------------------

void ChoosePreset(State& state, int preset) {
    if (preset < 0 || preset >= PresetCount()) return;
    const Preset& p = Presets()[static_cast<std::size_t>(preset)];
    state.preset = preset;
    state.on = preset != 0;
    state.density = p.density;
    state.wind = p.wind;
    state.sun = p.sun;
    if (!state.on) {
        // Off hands the fall back as well as the weather: a stopped fall is not a snow that
        // is still coming down invisibly at 1000 flakes a second.
        state.seconds = 0.0f;
        state.motion_blur = false;
    }
}

float WindAmount(float wind) {
    // Frame fractions per second of steady slant, squared so the bottom of the row is a
    // gentle drift and the top is a blizzard rather than a linear blow.
    const float w = Clamp01(wind);
    return 0.06f * w * w * (w > 0.75f ? 4.0f : 1.0f + 3.0f * w);
}

float SunAmount(const State& state) {
    // The engine's own sky owns its light, and the page cannot write that (the sky is a
    // resource, see weather_core.h). So "Sun" is how much of a white haze is laid over the
    // picture to stand in for the light going: the lower the row, the flatter the light.
    if (!state.on) return 1.0f;
    return Clamp01(state.sun);
}

EngineWeather EngineFor(const State& state) {
    EngineWeather w;
    const std::vector<Preset>& presets = Presets();
    const Preset& p = presets[static_cast<std::size_t>(
        state.preset >= 0 && state.preset < PresetCount() ? state.preset : 0)];
    w.amount = state.on ? p.engine_amount : 0.0f;
    w.sun = SunAmount(state);
    return w;
}

float Advance(float dt) {
    // A frame that took longer than a quarter of a second was not a frame: the window was
    // being dragged, or the game was loading. Capping it means the fall picks up where it
    // stopped instead of jumping across the screen.
    if (!(dt == dt) || dt <= 0.0f) return 0.0f;
    return dt > 0.25f ? 0.25f : dt;
}

bool ParsePercent(const std::string& text, float& out) {
    std::string digits;
    bool seen_dot = false;
    for (char c : text) {
        if (c == '%' || c == ' ' || c == '\t') continue;
        if (c == '.' && !seen_dot && !digits.empty()) { seen_dot = true; digits.push_back(c); continue; }
        if (c < '0' || c > '9') return false;
        digits.push_back(c);
        if (digits.size() > 6) return false;
    }
    if (digits.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(digits.c_str(), &end);
    if (end == digits.c_str()) return false;
    double pct = v;
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    out = static_cast<float>(pct / 100.0);
    return true;
}

bool ParseSize(const std::string& text, float& out) {
    std::string digits;
    bool seen_dot = false;
    for (char c : text) {
        if (c == ' ' || c == 'x' || c == 'X' || c == 'p' || c == 'P') continue;
        if (c == '.' && !seen_dot) { seen_dot = true; digits.push_back(c); continue; }
        if (c < '0' || c > '9') return false;
        digits.push_back(c);
    }
    if (digits.empty() || digits == ".") return false;
    char* end = nullptr;
    const double v = std::strtod(digits.c_str(), &end);
    if (end == digits.c_str()) return false;
    double px = v;
    if (px < 0.25) px = 0.25;
    if (px > 6.0) px = 6.0;
    out = static_cast<float>(px);
    return true;
}

std::string StatusLine(const State& state) {
    char buf[160];
    if (!state.on) {
        std::snprintf(buf, sizeof(buf), "Off: the game's own weather");
        return buf;
    }
    const Preset& p = Presets()[static_cast<std::size_t>(
        state.preset > 0 && state.preset < PresetCount() ? state.preset : 2)];
    std::snprintf(buf, sizeof(buf), "%s: %d flakes, wind %d%%, sun %d%%", p.name,
                  FlakeCount(state.density), static_cast<int>(state.wind * 100.0f + 0.5f),
                  static_cast<int>(SunAmount(state) * 100.0f + 0.5f));
    return buf;
}

std::vector<Row> Rows(const State& state) {
    char buf[96];
    std::vector<Row> rows;
    const std::vector<Preset>& presets = Presets();
    const int preset = (state.preset >= 0 && state.preset < PresetCount()) ? state.preset : 0;
    rows.push_back({ "Weather", presets[static_cast<std::size_t>(preset)].name, false });

    // What is coming down. There is one kind - snow - because that is what the presets are;
    // the row says so plainly rather than offering a picker with nothing behind it.
    rows.push_back({ "Fall", state.on ? "snow" : "-", false });

    std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(state.density * 100.0f + 0.5f));
    rows.push_back({ "Amount", buf, true });
    std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(state.wind * 100.0f + 0.5f));
    rows.push_back({ "Wind", buf, true });
    std::snprintf(buf, sizeof(buf), "%.2f px", static_cast<double>(state.size));
    rows.push_back({ "Flake size", buf, true });
    std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(SunAmount(state) * 100.0f + 0.5f));
    rows.push_back({ "Sun", buf, true });

    rows.push_back({ "Snow keeps falling while the menu is closed",
                     state.on ? (state.motion_blur ? "ON, with trails" : "ON") : "OFF", false });
    rows.push_back({ "Motion blur", state.motion_blur ? "ON" : "OFF", false });
    rows.push_back({ "Status", StatusLine(state), false });
    return rows;
}

// ---- the shader ----------------------------------------------------------------------
//
// One quad per flake, placed by the vertex shader from the same closed form as FlakeX and
// FlakeY, so the GPU and the test agree by construction. Each flake's column of the vertex
// buffer carries its own row of these numbers:
//
//     x0 y0 speed size phase wander alpha  (8 floats: the flake's start and its look)
//
// and the per-frame values (seconds, wind, frame size, flake size, the colour) are uniforms,
// so a frame is one small buffer upload and one draw call whether it has 100 flakes or 1000.
const char* const kSnowEntry = "SnowVS";

const char* const kSnowShader = R"(
cbuffer Frame : register(b0)
{
    float2 frameSize;    // the picture, in pixels
    float  seconds;      // how long the fall has been going
    float  wind;         // 0..1
    float  flakeSize;    // the Flake size row, in pixels
    float  trail;        // 0..1, the motion blur row
    float2 pad;
    float4 colour;       // the flakes' colour and opacity
};

struct FlakeIn
{
    float2 start   : START;    // x0, y0: where the flake is at t=0, 0..1
    float4 look    : LOOK;     // speed, size, phase, wander
    float2 extra   : EXTRA;    // alpha, a spare
};

struct VOut
{
    float4 pos   : SV_POSITION;
    float2 uv    : TEXCOORD0;
    float4 col   : COLOR0;
};

static float Wrap01(float v) { return v - floor(v); }

VOut SnowVS(FlakeIn f, uint id : SV_VertexID)
{
    // The quad's four corners, in the order a triangle strip wants them.
    static const float2 corners[4] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 1) };

    const float3 flake = float3(f.start, f.look.x);          // x, y, speed
    const float  windF = wind;
    const float  drift = sin(f.look.z + seconds * (0.4 + 0.6 * f.look.w));

    // the same arithmetic as weather_core.cpp's FlakeX/FlakeY
    const float x = Wrap01(flake.x + drift * f.look.w + 0.06 * windF * windF * seconds);
    const float y = Wrap01(flake.y + flake.z * (0.75 + 0.5 * windF) * seconds);

    // a flake leaving the bottom of the frame is drawn just above the top of it, so the
    // wrap is not a visible pop at the edge of the picture
    const float top = (y * frameSize.y > frameSize.y - 2.0) ? -2.0 : y * frameSize.y;
    const float centreX = x * frameSize.x;
    const float centreY = top;

    // a trail is the flake's quad stretched along its own fall, behind it
    const float2 stretch = float2(1.0 + trail * 0.5, 1.0 + trail * 2.0);
    const float2 size = flakeSize * f.look.y * stretch;
    const float2 p = float2(centreX, centreY) + (corners[id] - 0.5) * size;

    VOut o;
    o.pos = float4(p.x / frameSize.x * 2.0 - 1.0, 1.0 - p.y / frameSize.y * 2.0, 0.0, 1.0);
    o.uv = corners[id];
    o.col = float4(colour.rgb, colour.a * f.extra.x);
    return o;
}

float4 SnowPS(VOut i : VOut) : SV_TARGET
{
    // a round flake: the fragment fades out toward the edge of its quad
    const float2 d = i.uv * 2.0 - 1.0;
    const float r2 = dot(d, d);
    if (r2 > 1.0) discard;
    const float soft = 1.0 - smoothstep(0.55, 1.0, r2);
    return float4(i.col.rgb, i.col.a * soft);
}
)";

}  // namespace tw
