// gore_menu.h - the debug menu's GORE section: the rows themselves.
//
// This is the menu half only, exactly like freecam_attach_menu: the labels,
// AddGoreRows (where the rows go) and SyncGoreRows (what the switches say once
// a frame). It talks to the runtime through the six setters/getters below and
// never touches hook state directly, so it builds and tests with no game, no
// Windows and no hooks at all - the TWMENU_TEST build replaces those six
// calls with plain variables.
#pragma once

#include <string>

namespace tw {

class Menu;   // menu_core.h; only Add/Sync need it here

namespace gore {

// What the rows say, in the menu's own words. Change here, not at call sites.
extern const char* const kMasterLabel;      // "Gore Pack"
extern const char* const kDismemberLabel;   // "Dismemberment"
extern const char* const kDecalsLabel;      // "Blood decals"
extern const char* const kScreenLabel;      // "Screen blood"
extern const char* const kIntensityLabel;   // "Gore intensity"

// --- the runtime surface the rows drive -----------------------------------
//
// Non-test builds: implemented in gore_hooks.cpp (install/remove the hooks,
// flip the flags). TWMENU_TEST builds: plain variables in gore_menu.cpp.

// Arms the pack: locates and installs the hooks, or takes them back out.
// Returns the status line for the menu ("Gore: hooks installed (3/3)" ...).
std::string SetMaster(bool on);

void SetDismember(bool on);
void SetBloodDecals(bool on);
void SetScreenBlood(bool on);
void SetIntensity(float v);

bool Master();
bool Dismember();
bool BloodDecals();
bool ScreenBlood();
float Intensity();

// --- what the menu's own source calls --------------------------------------
//
// Both take the menu's model, so they compile only where menu_core.h is
// available; the test binary includes it too, which is the point.

// Adds the GORE rows at the end of the menu. Call from buildDebugMenu.
void AddGoreRows(Menu& menu);

// Once a frame, before the rows are drawn, so every switch shows the state
// the runtime actually has (a failed install puts the master switch back).
void SyncGoreRows(Menu& menu);

// --- test surface (TWMENU_TEST only) ---------------------------------------
// Lets a test pretend the runtime answered, like TestAttach* does.
#ifdef TWMENU_TEST
void TestGoreReset();                 // state back to defaults
void TestGoreFailMaster();            // next SetMaster(true) fails, once
void TestGoreSetHookCount(int n);     // how many hooks the fake runtime has
#endif

}  // namespace gore
}  // namespace tw
