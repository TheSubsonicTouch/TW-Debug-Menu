// gore_hooks.h - the gore mod's runtime half: where it hooks the game, and
// what the menu's render loop calls every frame.
//
// Windows + TriadWars.exe only. The menu rows never see any of this: they go
// through the six setters/getters declared in gore_menu.h (implemented by
// gore_hooks.cpp). This header is what win_menu.cpp needs - the overlay and
// the "is there anything to draw" probe.
#pragma once

#include <string>

namespace tw {
namespace gore {

// Arms or disarms the pack.
//
// ON : locates the three game functions (RVA hint, then string scan; each
//      candidate must match the byte prologue captured from the real
//      executable), builds trampolines, and patches the entry points with
//      absolute jumps - with every other thread suspended, the freecam way.
// OFF: puts the game's own bytes back.
//
// Returns the status line for the menu. A build whose bytes do not match
// answers "unavailable" and patches nothing; that is the whole safety story.
std::string SetMaster(bool on);

// Feature flags the hooks read on every call (cheap relaxed atomics).
void SetDismember(bool on);
void SetBloodDecals(bool on);
void SetScreenBlood(bool on);
void SetIntensity(float v);

bool Master();
bool Dismember();
bool BloodDecals();
bool ScreenBlood();
float Intensity();

// The screen-blood drawing lives in gore_overlay.h (it needs ImGui; this
// header does not).

}  // namespace gore
}  // namespace tw
