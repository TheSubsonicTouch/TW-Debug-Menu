// gore_core.cpp - see gore_core.h. Plain C++17: no Windows, no game, no ImGui.

#include "gore_core.h"

#include <chrono>
#include <cmath>

namespace tw {
namespace gore {

GoreState& State() {
    static GoreState s;   // NSDMIs carry the pack's defaults
    return s;
}

float ClampIntensity(float v) {
    if (!(v > kIntensityMin)) return kIntensityMin;   // also catches NaN
    if (v > kIntensityMax) return kIntensityMax;
    return v;
}

void ResetState() {
    GoreState& st = State();
    st.master.store(false);
    st.dismember.store(true);
    st.bloodDecals.store(true);
    st.screenBlood.store(true);
    st.intensity.store(kIntensityDefault);
    st.hits.store(0);
    st.deaths.store(0);
    st.decalExtras.store(0);
    st.splatters.store(0);
    ClearSplatters();
}

int AmplifiedDamage(int damage, float intensity) {
    if (damage <= 0) return damage;             // heals and zero stay untouched
    const float k = ClampIntensity(intensity);
    const double scaled = static_cast<double>(damage) * static_cast<double>(k);
    // Hard ceiling: far above any real hit, far below integer overflow, and
    // enough that the game's own severity math (damage / maxHealth) always
    // lands in its heaviest bucket.
    constexpr double kMax = 250000.0;
    if (scaled >= kMax) return static_cast<int>(kMax);
    return static_cast<int>(scaled);
}

int ExtraDecalSpawns(float intensity) {
    const float k = ClampIntensity(intensity);
    int extras = static_cast<int>(std::lround(k * 0.5f));
    if (extras < 1) extras = 1;
    if (extras > 4) extras = 4;
    return extras;
}

double Now() {
    using clock = std::chrono::steady_clock;
    static const clock::time_point start = clock::now();
    return std::chrono::duration<double>(clock::now() - start).count();
}

double SplatterTtl(const SplatterEvent& e) {
    return e.strong ? 4.0 : 2.0;
}

namespace {

constexpr int kRingSize = 32;
SplatterEvent g_ring[kRingSize];
// Seqlock per slot: the hooks post from game threads, the overlay reads from
// the render thread, and a half-written event (new seed, old timestamp) would
// splatter at the wrong age. Even sequence = stable, odd = write in progress.
std::atomic<std::uint32_t> g_slotSeq[kRingSize];
std::atomic<std::uint32_t> g_posted{0};   // total posted; slot = (posted-1) % kRingSize

bool ReadSlot(std::uint32_t seq, SplatterEvent* out) {
    const std::uint32_t slot = seq % kRingSize;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::uint32_t s1 = g_slotSeq[slot].load(std::memory_order_acquire);
        if (s1 & 1u) continue;                     // writer mid-flight
        const SplatterEvent e = g_ring[slot];      // copy
        const std::uint32_t s2 = g_slotSeq[slot].load(std::memory_order_acquire);
        if (s1 == s2 && !(s1 & 1u)) {
            *out = e;
            return true;
        }
    }
    return false;   // writer was unusually busy; skip this event
}

}  // namespace

bool PostSplatter(double now, float scale, bool strong) {
    if (!std::isfinite(now)) return false;
    SplatterEvent e;
    e.timePosted = now;
    e.scale = scale;
    e.strong = strong;
    // A cheap deterministic seed from the counter and the timestamp so two
    // kills in the same frame still splatter differently.
    const std::uint32_t tick = static_cast<std::uint32_t>(now * 1000.0);
    e.seed = tick * 2654435761u ^ (g_posted.load(std::memory_order_relaxed) + 1u) * 2246822519u;
    if (e.seed == 0) e.seed = 1;

    const std::uint32_t n = g_posted.fetch_add(1, std::memory_order_acq_rel) + 1;
    const std::uint32_t slot = (n - 1) % kRingSize;
    const std::uint32_t s0 = g_slotSeq[slot].fetch_add(1, std::memory_order_acq_rel) + 1;
    g_ring[slot] = e;
    g_slotSeq[slot].store(s0 + 1, std::memory_order_release);   // even again
    State().splatters.fetch_add(1, std::memory_order_relaxed);
    return true;
}

int FetchSplatters(double now, SplatterEvent* out, int maxOut) {
    if (!out || maxOut <= 0) return 0;
    const std::uint32_t posted = g_posted.load(std::memory_order_acquire);
    int count = 0;
    // Oldest first: walk the last min(posted, kRingSize) events in order.
    const std::uint32_t total = posted < kRingSize ? posted : kRingSize;
    for (std::uint32_t i = 0; i < total && count < maxOut; ++i) {
        // index of the i-th oldest among the retained ones
        const std::uint32_t seq = posted - total + i;      // 0-based sequence number
        SplatterEvent e;
        if (!ReadSlot(seq, &e)) continue;
        if (now - e.timePosted > SplatterTtl(e)) continue;
        out[count++] = e;
    }
    return count;
}

void ClearSplatters() {
    g_posted.store(0, std::memory_order_release);
}

int MakeSplatterLayout(std::uint32_t seed, float scale, bool strong,
                       Blob* out, int maxOut) {
    if (!out || maxOut <= 0) return 0;
    if (scale < 0.1f) scale = 0.1f;
    if (scale > 4.0f) scale = 4.0f;

    int want = static_cast<int>(6.0f + scale * 3.0f);
    if (want < 6) want = 6;
    if (want > 24) want = 24;
    if (want > maxOut) want = maxOut;

    // xorshift32: tiny, deterministic, no library state.
    std::uint32_t s = seed ? seed : 0x9E3779B9u;
    auto next = [&s]() -> std::uint32_t {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    };
    auto unit = [&next]() -> float {
        return static_cast<float>(next() & 0xFFFFFF) / static_cast<float>(0xFFFFFF);
    };

    for (int i = 0; i < want; ++i) {
        Blob b;
        const float pick = unit();
        if (strong && pick < 0.45f) {
            // A corner: both coordinates pushed outwards.
            const int corner = static_cast<int>(next() & 3);
            const float u = unit();
            const float v = unit();
            b.x = (corner & 1) ? 1.0f - u * 0.18f : u * 0.18f;
            b.y = (corner & 2) ? 1.0f - v * 0.18f : v * 0.18f;
        } else if (pick < (strong ? 0.80f : 0.55f)) {
            // An edge: one coordinate near the border, the other anywhere.
            const int edge = static_cast<int>(next() & 3);
            const float u = unit();
            const float depth = 0.04f + unit() * 0.16f;   // how far in from the edge
            switch (edge) {
            case 0: b.x = depth;            b.y = u; break;
            case 1: b.x = 1.0f - depth;     b.y = u; break;
            case 2: b.x = u;                b.y = depth; break;
            default: b.x = u;               b.y = 1.0f - depth; break;
            }
        } else {
            // Scattered, with a mild pull towards the nearest border so the
            // middle of the screen stays readable.
            b.x = unit();
            b.y = unit();
            if (b.x > 0.5f) b.x = 1.0f - (1.0f - b.x) * 0.6f;
            else b.x *= 0.6f;
            if (b.y > 0.5f) b.y = 1.0f - (1.0f - b.y) * 0.6f;
            else b.y *= 0.6f;
        }

        // Radius in fractions of the short edge: a kill is a proper splatter,
        // a light hit is a few drops.
        const float rBase = strong ? 0.020f : 0.011f;
        b.r = rBase * scale * (0.45f + unit() * 1.1f);
        b.alpha = 0.35f + unit() * 0.45f;
        out[i] = b;
    }
    return want;
}

}  // namespace gore
}  // namespace tw
