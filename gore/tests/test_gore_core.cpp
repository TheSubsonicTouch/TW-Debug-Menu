// test_gore_core.cpp - the gore mod's formulas, event ring and blob layout,
// with no game and no Windows. The parts that cannot be checked in game and
// get wrong quietly: the amplification math at the slider's ends, the decal
// extra count, event expiry, and whether a splatter is drawn the same way
// twice for the same seed.
//
//   python3 gore/tools/run_tests.py

#include <cmath>
#include <cstdio>

#include "gore_core.h"
#include "gore_menu.h"

namespace {

int checks = 0;
int failures = 0;

#define CHECK(cond, ...) do {                                   \
    ++checks;                                                   \
    if (!(cond)) {                                              \
        ++failures;                                             \
        std::printf("FAIL %s:%d  ", __FILE__, __LINE__);        \
        std::printf(__VA_ARGS__);                               \
        std::printf("\n");                                      \
    }                                                           \
} while (0)

using tw::gore::Blob;
using tw::gore::SplatterEvent;

void TestAmplifiedDamage() {
    using tw::gore::AmplifiedDamage;
    using tw::gore::kIntensityDefault;

    // Intensity 1.0 passes damage through: the toggle must not silently
    // change anything at the bottom of the slider.
    CHECK(AmplifiedDamage(10, 1.0f) == 10, "k=1 must pass through");
    CHECK(AmplifiedDamage(1, 1.0f) == 1, "k=1 smallest hit");
    // The default slider value triples it.
    CHECK(AmplifiedDamage(10, kIntensityDefault) == 30, "default triples");
    // Top of the slider.
    CHECK(AmplifiedDamage(10, 8.0f) == 80, "k=8 multiplies by 8");
    // Clamped intensity below the minimum behaves as the minimum.
    CHECK(AmplifiedDamage(10, 0.0f) == 10, "clamped low == min");
    CHECK(AmplifiedDamage(10, -5.0f) == 10, "negative clamps to min");
    // NaN must not poison the result.
    CHECK(AmplifiedDamage(10, std::nanf("")) == 10, "NaN clamps to min");
    // Overkill ceiling: big enough for the game's severity math to always
    // land in its heaviest bucket, small enough to never overflow an int.
    CHECK(AmplifiedDamage(100000, 8.0f) == 250000, "ceiling at 250000");
    CHECK(AmplifiedDamage(200000, 8.0f) == 250000, "ceiling holds");
    // Heals and zero are not damage; they stay untouched at any intensity.
    CHECK(AmplifiedDamage(0, 8.0f) == 0, "zero stays zero");
    CHECK(AmplifiedDamage(-25, 8.0f) == -25, "heal untouched");
}

void TestExtraDecalSpawns() {
    using tw::gore::ExtraDecalSpawns;

    CHECK(ExtraDecalSpawns(1.0f) == 1, "bottom of slider: one extra");
    CHECK(ExtraDecalSpawns(2.0f) == 1, "k=2 -> 1");
    CHECK(ExtraDecalSpawns(3.0f) == 2, "default -> 2");
    CHECK(ExtraDecalSpawns(4.0f) == 2, "k=4 -> 2");
    CHECK(ExtraDecalSpawns(6.0f) == 3, "k=6 -> 3");
    CHECK(ExtraDecalSpawns(8.0f) == 4, "top of slider -> 4");
    // Out-of-range intensities clamp before the rounding.
    CHECK(ExtraDecalSpawns(0.0f) == 1, "clamped low never returns 0");
    CHECK(ExtraDecalSpawns(99.0f) == 4, "clamped high never exceeds 4");
    CHECK(ExtraDecalSpawns(std::nanf("")) == 1, "NaN -> 1");
}

void TestClampIntensity() {
    using tw::gore::ClampIntensity;
    CHECK(ClampIntensity(3.3f) == 3.3f, "in range untouched");
    CHECK(ClampIntensity(0.5f) == 1.0f, "below min");
    CHECK(ClampIntensity(80.0f) == 8.0f, "above max");
    CHECK(ClampIntensity(std::nanf("")) == 1.0f, "NaN -> min");
}

void TestRingOrderAndTtl() {
    using tw::gore::ClearSplatters;
    using tw::gore::FetchSplatters;
    using tw::gore::PostSplatter;
    using tw::gore::SplatterTtl;

    ClearSplatters();
    CHECK(PostSplatter(100.0, 1.0f, false), "post 1");
    CHECK(PostSplatter(101.0, 2.0f, true), "post 2");
    SplatterEvent out[8];
    int n = FetchSplatters(101.5, out, 8);
    CHECK(n == 2, "both live, got %d", n);
    if (n == 2) {
        CHECK(out[0].timePosted == 100.0, "oldest first");
        CHECK(out[0].strong == false, "first is the light one");
        CHECK(out[1].strong == true, "second is the strong one");
    }
    // Light events live 2s, strong ones 4s (Dinky's screen debris fades).
    CHECK(SplatterTtl(out[0]) == 2.0, "light ttl 2s");
    CHECK(SplatterTtl(out[1]) == 4.0, "strong ttl 4s");
    n = FetchSplatters(103.0, out, 8);
    CHECK(n == 1, "light expired at +3s, strong still live, got %d", n);
    n = FetchSplatters(106.0, out, 8);
    CHECK(n == 0, "everything expired at +6s, got %d", n);

    // Non-finite time is refused rather than stored.
    CHECK(!PostSplatter(std::nanf(""), 1.0f, true), "NaN time refused");

    // The ring keeps the newest 32.
    ClearSplatters();
    for (int i = 0; i < 40; ++i)
        CHECK(PostSplatter(200.0 + i * 0.01, 1.0f, false), "post %d", i);
    n = FetchSplatters(201.0, out, 8);
    CHECK(n == 8, "fetch caps at maxOut, got %d", n);
    SplatterEvent many[64];
    n = FetchSplatters(201.0, many, 64);
    CHECK(n == 32, "ring keeps 32, got %d", n);
    if (n == 32) {
        CHECK(many[0].timePosted == 200.0 + 8 * 0.01, "oldest kept is #8");
        CHECK(many[31].timePosted == 200.0 + 39 * 0.01, "newest kept is #39");
    }

    ClearSplatters();
    n = FetchSplatters(300.0, out, 8);
    CHECK(n == 0, "clear empties the ring");
}

void TestLayoutDeterminism() {
    using tw::gore::MakeSplatterLayout;

    Blob a[24], b[24];
    const int na = MakeSplatterLayout(12345u, 2.0f, true, a, 24);
    const int nb = MakeSplatterLayout(12345u, 2.0f, true, b, 24);
    CHECK(na == nb, "same seed same count (%d vs %d)", na, nb);
    bool same = na == nb;
    for (int i = 0; same && i < na; ++i)
        same = a[i].x == b[i].x && a[i].y == b[i].y && a[i].r == b[i].r &&
               a[i].alpha == b[i].alpha;
    CHECK(same, "same seed same layout");

    // A different seed splatters differently (not a strict guarantee, but a
    // collision on every blob would be a broken generator).
    Blob c[24];
    const int nc = MakeSplatterLayout(54321u, 2.0f, true, c, 24);
    bool differs = nc != na;
    for (int i = 0; !differs && i < na; ++i)
        differs = a[i].x != c[i].x || a[i].y != c[i].y;
    CHECK(differs, "different seed different layout");

    // Count follows scale: light hit small, kill big, both bounded.
    const int light = MakeSplatterLayout(7u, 0.6f, false, a, 24);
    const int kill = MakeSplatterLayout(7u, 4.0f, true, b, 24);
    CHECK(light >= 6 && light <= 24, "light count in [6,24], got %d", light);
    CHECK(kill >= 6 && kill <= 24, "kill count in [6,24], got %d", kill);
    CHECK(kill > light, "kill splatters more than a light hit (%d > %d)", kill, light);

    // maxOut is respected.
    const int capped = MakeSplatterLayout(7u, 4.0f, true, c, 8);
    CHECK(capped == 8, "capped at maxOut, got %d", capped);

    // Every blob is on screen with a sane radius and alpha.
    const int n = MakeSplatterLayout(999u, 3.0f, true, a, 24);
    bool sane = true;
    for (int i = 0; i < n; ++i) {
        if (!(a[i].x >= 0.0f && a[i].x <= 1.0f)) sane = false;
        if (!(a[i].y >= 0.0f && a[i].y <= 1.0f)) sane = false;
        if (!(a[i].r > 0.0f && a[i].r < 0.5f)) sane = false;
        if (!(a[i].alpha > 0.0f && a[i].alpha <= 1.0f)) sane = false;
    }
    CHECK(sane, "all blobs normalised");
    CHECK(MakeSplatterLayout(1u, 1.0f, true, nullptr, 4) == 0, "null out -> 0");
    CHECK(MakeSplatterLayout(1u, 1.0f, true, a, 0) == 0, "maxOut 0 -> 0");
}

void TestStateDefaults() {
    using namespace tw::gore;
    ResetState();
    CHECK(!Master(), "master starts off");
    CHECK(Dismember(), "dismemberment defaults on");
    CHECK(BloodDecals(), "blood decals default on");
    CHECK(ScreenBlood(), "screen blood default on");
    CHECK(Intensity() == kIntensityDefault, "intensity default");
    CHECK(State().hits.load() == 0, "counters start at 0");
}

}  // namespace

int main() {
    TestAmplifiedDamage();
    TestExtraDecalSpawns();
    TestClampIntensity();
    TestRingOrderAndTtl();
    TestLayoutDeterminism();
    TestStateDefaults();

    std::printf("%d check(s), %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
