// gore_menu.cpp - see gore_menu.h.
//
// The menu half of the gore pack. In the real build the six setters/getters
// are implemented by gore_hooks.cpp (they install and remove the game hooks);
// in the TWMENU_TEST build they are plain variables right here, so the row
// tests click through the menu's own key path with no game behind it.

#include "gore_menu.h"

#include <cstdio>

// The rows work on the menu model and clamp through the core's constants in
// both builds; only the state's home differs (gore_core::State everywhere,
// with the test's fail/hook-count pretence on top under TWMENU_TEST).
#include "gore_core.h"
#include "menu_core.h"

namespace tw {
namespace gore {

const char* const kMasterLabel = "Gore Pack";
const char* const kDismemberLabel = "Dismemberment";
const char* const kDecalsLabel = "Blood decals";
const char* const kScreenLabel = "Screen blood";
const char* const kIntensityLabel = "Gore intensity";

#ifdef TWMENU_TEST

// --- the runtime, replaced by gore_core's own state -----------------------
//
// Same single source of truth the hooks use in the real build: the tests
// click the rows, the rows call these six, and everything lands in
// gore_core::State() where the formulas and tests can see it. Only the two
// things the fake runtime has to pretend about - a failing signature scan
// and how many hooks it would have - live out here.

namespace {
bool g_failNextMaster = false;
int g_hookCount = 3;
}  // namespace

std::string SetMaster(bool on) {
    if (on && g_failNextMaster) {
        g_failNextMaster = false;
        State().master.store(false);
        return "Gore: signature mismatch - unavailable";
    }
    State().master.store(on);
    if (on) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "Gore: hooks installed (%d/3)", g_hookCount);
        return std::string(buf);
    }
    return "Gore: original code restored";
}

void SetDismember(bool on) { State().dismember.store(on); }
void SetBloodDecals(bool on) { State().bloodDecals.store(on); }
void SetScreenBlood(bool on) { State().screenBlood.store(on); }
void SetIntensity(float v) { State().intensity.store(ClampIntensity(v)); }

bool Master() { return State().master.load(); }
bool Dismember() { return State().dismember.load(); }
bool BloodDecals() { return State().bloodDecals.load(); }
bool ScreenBlood() { return State().screenBlood.load(); }
float Intensity() { return State().intensity.load(); }

void TestGoreReset() {
    ResetState();
    g_failNextMaster = false;
    g_hookCount = 3;
}

void TestGoreFailMaster() { g_failNextMaster = true; }
void TestGoreSetHookCount(int n) { g_hookCount = n; }

#else

// Real build: the six functions come from gore_hooks.h / gore_hooks.cpp.

#endif

// --- the rows -------------------------------------------------------------

void AddGoreRows(Menu& menu) {
    MenuItem master;
    master.label = kMasterLabel;
    master.kind = ItemKind::Toggle;
    master.toggled = Master();
    master.onToggle = [&menu](bool on) { menu.setStatus(SetMaster(on)); };
    menu.addItem(master);

    MenuItem dismember;
    dismember.label = kDismemberLabel;
    dismember.kind = ItemKind::Toggle;
    dismember.toggled = Dismember();
    dismember.onToggle = [&menu](bool on) {
        SetDismember(on);
        menu.setStatus(std::string("Dismemberment ") + (on ? "on" : "off"));
    };
    menu.addItem(dismember);

    MenuItem decals;
    decals.label = kDecalsLabel;
    decals.kind = ItemKind::Toggle;
    decals.toggled = BloodDecals();
    decals.onToggle = [&menu](bool on) {
        SetBloodDecals(on);
        menu.setStatus(std::string("Blood decals ") + (on ? "on" : "off"));
    };
    menu.addItem(decals);

    MenuItem screen;
    screen.label = kScreenLabel;
    screen.kind = ItemKind::Toggle;
    screen.toggled = ScreenBlood();
    screen.onToggle = [&menu](bool on) {
        SetScreenBlood(on);
        menu.setStatus(std::string("Screen blood ") + (on ? "on" : "off"));
    };
    menu.addItem(screen);

    MenuItem intensity;
    intensity.label = kIntensityLabel;
    intensity.kind = ItemKind::Slider;
    intensity.value = ClampIntensity(Intensity());
    intensity.minValue = kIntensityMin;
    intensity.maxValue = kIntensityMax;
    intensity.step = 0.5f;
    intensity.onChange = [&menu](float v) {
        SetIntensity(v);
        char buf[48];
        std::snprintf(buf, sizeof buf, "Gore intensity: %.1f", static_cast<double>(ClampIntensity(v)));
        menu.setStatus(buf);
    };
    menu.addItem(intensity);
}

void SyncGoreRows(Menu& menu) {
    if (MenuItem* row = menu.findItem(kMasterLabel)) row->toggled = Master();
    if (MenuItem* row = menu.findItem(kDismemberLabel)) row->toggled = Dismember();
    if (MenuItem* row = menu.findItem(kDecalsLabel)) row->toggled = BloodDecals();
    if (MenuItem* row = menu.findItem(kScreenLabel)) row->toggled = ScreenBlood();
    if (MenuItem* row = menu.findItem(kIntensityLabel)) {
        const float want = ClampIntensity(Intensity());
        // Only correct the row when the runtime and it disagree (a clamp, a
        // test, a reset) so a drag in progress is not fought every frame.
        if (row->value < want - 0.01f || row->value > want + 0.01f) row->value = want;
    }
}

}  // namespace gore
}  // namespace tw
