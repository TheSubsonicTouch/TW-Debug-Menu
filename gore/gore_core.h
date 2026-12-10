// gore_core.h - the gore mod's portable heart: feature state, the damage and
// decal formulas, and the splatter event ring that feeds the screen-blood
// overlay. No Windows, no game, no ImGui: everything here is plain C++17 so
// the unit tests can run it anywhere and the hooks can share one source of
// truth for what "gore is on" means.
//
// The feature set is the port of Zippy's Gore Mod: Enhanced (Garry's Mod,
// workshop 3729298708) - its dismemberment toggle and gore - with the blood
// pool / screen-debris ideas from Dinky's Gore Pack. See gore/README.md for
// the feature-by-feature mapping.
#pragma once

#include <atomic>
#include <cstdint>

namespace tw {
namespace gore {

// --- feature state --------------------------------------------------------
//
// One struct of atomics shared by the menu rows (which write) and the game
// hooks (which read). `master` is the switch that installs/removes the hooks;
// the rest only mean anything while master is on.

// Defaults, also used by the menu when it builds its rows.
constexpr float kIntensityDefault = 3.0f;
constexpr float kIntensityMin = 1.0f;
constexpr float kIntensityMax = 8.0f;

struct GoreState {
    // Written by the menu, read by the hooks. Defaults are the pack's
    // defaults: off, every feature on, intensity 3.0.
    std::atomic<bool> master{false};         // the pack is armed (hooks installed)
    std::atomic<bool> dismember{true};       // overkill damage: the dismemberment toggle
    std::atomic<bool> bloodDecals{true};     // extra blood decals per hit
    std::atomic<bool> screenBlood{true};     // blood splatter on the screen
    std::atomic<float> intensity{kIntensityDefault};

    // Counters, for the status line and tests.
    std::atomic<std::uint32_t> hits{0};          // amplified damage events
    std::atomic<std::uint32_t> deaths{0};        // deaths seen while armed
    std::atomic<std::uint32_t> decalExtras{0};   // extra decal spawns issued
    std::atomic<std::uint32_t> splatters{0};     // screen events posted
};

// The single shared state object (defined in gore_core.cpp).
GoreState& State();

// Clamps into [kIntensityMin, kIntensityMax].
float ClampIntensity(float v);

// Reset everything to the defaults (tests, and a defensive reset if the menu
// is rebuilt while the game is running).
void ResetState();

// --- formulas (pure, unit-tested) -----------------------------------------

// The damage the hook feeds the game when the dismemberment toggle is on:
// damage scaled by intensity and clamped so a big slider value cannot turn
// into integer overflow. Intensity 1.0 passes the damage through unchanged.
int AmplifiedDamage(int damage, float intensity);

// Extra calls to the game's decal spawner per hit while blood decals are on.
// At least 1 (that is the point of the toggle), at most 4.
int ExtraDecalSpawns(float intensity);

// --- splatter events (detour -> overlay) ----------------------------------
//
// The hooks post, the overlay fetches. A fixed ring of 32 events; posting
// overwrites the oldest. Events expire after their own time-to-live so a
// burst of kills does not paint the screen forever.

struct SplatterEvent {
    double timePosted;   // seconds, gore::Now()
    float scale;         // 0.6 = light hit splash, 1..4 = kill splatter
    bool strong;         // true = a death (bigger, longer, with vignette)
    std::uint32_t seed;  // makes the blob layout reproducible
};

// Monotonic seconds for event timestamps (steady clock, never wall time).
double Now();

// Seconds an event stays visible.
double SplatterTtl(const SplatterEvent& e);

// Posts an event; `now` is usually Now(). Returns false only if the caller
// passes a non-finite time (defensive; the ring itself never fails).
bool PostSplatter(double now, float scale, bool strong);

// Copies every event younger than its TTL relative to `now` into out[] and
// returns how many. The ring is drained in posting order, oldest first.
int FetchSplatters(double now, SplatterEvent* out, int maxOut);

// Clears the ring (menu toggles, tests).
void ClearSplatters();

// --- screen blob layout ---------------------------------------------------
//
// The overlay draws circles; this decides where they go. Normalised screen
// coordinates (0..1), deterministic for a seed so the same kill always
// splatters the same way.

struct Blob {
    float x, y;   // normalised position
    float r;      // radius, as a fraction of the short screen edge
    float alpha;  // 0..1
};

// Fills out[] with `maxOut` blobs and returns the count actually written:
// 6 + scale*3 clamped to [6, 24]. Strong splatters lean towards the screen
// edges (that is where Dinky's screen debris sits); light hits scatter more.
int MakeSplatterLayout(std::uint32_t seed, float scale, bool strong,
                       Blob* out, int maxOut);

}  // namespace gore
}  // namespace tw
