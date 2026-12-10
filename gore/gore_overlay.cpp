// gore_overlay.cpp - see gore_overlay.h.
//
// Blood on the lens. The events come from the hooks (deaths, big hits); the
// layout comes from gore_core's seeded generator, so the same kill always
// splatters the same way and a test can assert on it. Everything fades out on
// its event's own TTL, so the screen cleans itself.

#include "gore_overlay.h"

#include "gore_core.h"
#include "gore_menu.h"   // ScreenBlood()

#include "imgui.h"

#include <cmath>

namespace tw {
namespace gore {

namespace {

// Dark blood, slightly varied per blob so it does not read as one flat red.
ImU32 BloodColor(float alpha, std::uint32_t seed) {
    const std::uint32_t jitter = (seed >> 3) & 0x1F;          // 0..31
    const int r = 96 + static_cast<int>(jitter);               // 96..127
    const int g = 6 + static_cast<int>((seed >> 8) & 0x0F);    // 6..21
    const int b = 6 + static_cast<int>((seed >> 12) & 0x0F);   // 6..21
    int a = static_cast<int>(alpha * 235.0f);
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    return IM_COL32(r, g, b, a);
}

}  // namespace

bool OverlayActive() {
    if (!ScreenBlood()) return false;
    SplatterEvent buf[32];
    const int n = FetchSplatters(Now(), buf, 32);
    return n > 0;
}

void DrawOverlay() {
    if (!ScreenBlood()) return;

    SplatterEvent events[32];
    const int count = FetchSplatters(Now(), events, 32);
    if (count <= 0) return;

    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (!dl) return;

    const float w = io.DisplaySize.x;
    const float h = io.DisplaySize.y;
    if (w < 1.0f || h < 1.0f) return;
    const float shortEdge = w < h ? w : h;

    Blob blobs[24];

    for (int e = 0; e < count; ++e) {
        const SplatterEvent& ev = events[e];
        const double age = Now() - ev.timePosted;
        const double ttl = SplatterTtl(ev);
        if (age < 0.0 || age > ttl) continue;
        // Ease out: full strength for the first third, then a smooth fade.
        const double fadeAt = ttl / 3.0;
        float fade = 1.0f;
        if (age > fadeAt) fade = static_cast<float>(1.0 - (age - fadeAt) / (ttl - fadeAt));
        if (fade <= 0.0f) continue;

        // A strong splatter tints the screen edges first, Dinky-style.
        if (ev.strong) {
            const int tint = static_cast<int>(46.0f * fade);
            if (tint > 0) {
                const ImU32 c = IM_COL32(70, 4, 4, tint);
                dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, h * 0.10f), c);
                dl->AddRectFilled(ImVec2(0, h * 0.90f), ImVec2(w, h), c);
                dl->AddRectFilled(ImVec2(0, 0), ImVec2(w * 0.08f, h), c);
                dl->AddRectFilled(ImVec2(w * 0.92f, 0), ImVec2(w, h), c);
            }
        }

        const int n = MakeSplatterLayout(ev.seed, ev.scale, ev.strong, blobs, 24);
        for (int i = 0; i < n; ++i) {
            const Blob& b = blobs[i];
            const float px = b.x * w;
            const float py = b.y * h;
            const float radius = b.r * shortEdge;
            const float alpha = b.alpha * fade;
            if (alpha < 0.03f || radius < 0.5f) continue;
            dl->AddCircleFilled(ImVec2(px, py), radius, BloodColor(alpha, ev.seed + i * 977u));
            // A smaller bright core makes the drop look wet.
            dl->AddCircleFilled(ImVec2(px - radius * 0.25f, py - radius * 0.25f),
                                radius * 0.45f,
                                BloodColor(alpha * 0.8f, ev.seed + i * 977u + 13u));
        }
    }
}

}  // namespace gore
}  // namespace tw
