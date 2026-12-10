// test_gore_menu.cpp - the GORE rows, with no game behind them.
//
// Builds against the menu's own model and the gore feature's menu half, with
// TWMENU_TEST replacing the hook installer with gore_core's state. What is
// checked here is the part that cannot be checked in game and gets wrong
// quietly: which way each switch goes, what a click does, that a failed
// signature scan puts the master switch back to off, and that every switch
// follows the runtime rather than the last click.
//
//   python3 gore/tools/run_tests.py

#include <cstdio>
#include <string>

#include "gore_core.h"
#include "gore_menu.h"
#include "menu_core.h"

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

// A fresh menu with the gore rows, built the way buildDebugMenu does it.
void MakeMenu(tw::Menu& m) {
    tw::gore::TestGoreReset();
    m.clear();
    tw::gore::AddGoreRows(m);
    m.setVisible(true);
}

// One frame: the switches take the runtime's state.
void Frame(tw::Menu& m) { tw::gore::SyncGoreRows(m); }

// One click on a row, through the menu's own key path, as the game does it.
void Click(tw::Menu& m, const char* label) {
    tw::MenuItem* row = m.findItem(label);
    if (!row) {
        ++checks;
        ++failures;
        std::printf("FAIL %s:%d  row %s missing\n", __FILE__, __LINE__, label);
        return;
    }
    m.select(static_cast<std::size_t>(row - &m.items()[0]));
    m.handleKey(tw::Key::Select);
}

// One Left/Right press on a row (slider step).
void Step(tw::Menu& m, const char* label, tw::Key key) {
    tw::MenuItem* row = m.findItem(label);
    if (!row) {
        ++checks;
        ++failures;
        std::printf("FAIL %s:%d  row %s missing\n", __FILE__, __LINE__, label);
        return;
    }
    m.select(static_cast<std::size_t>(row - &m.items()[0]));
    m.handleKey(key);
}

void TestRowsExist() {
    tw::Menu m;
    MakeMenu(m);
    CHECK(m.items().size() == 5, "five gore rows, got %zu", m.items().size());
    CHECK(m.findItem(tw::gore::kMasterLabel) != nullptr, "master row");
    CHECK(m.findItem(tw::gore::kDismemberLabel) != nullptr, "dismember row");
    CHECK(m.findItem(tw::gore::kDecalsLabel) != nullptr, "decals row");
    CHECK(m.findItem(tw::gore::kScreenLabel) != nullptr, "screen row");
    CHECK(m.findItem(tw::gore::kIntensityLabel) != nullptr, "intensity row");

    const tw::MenuItem* it = m.findItem(tw::gore::kIntensityLabel);
    CHECK(it && it->kind == tw::ItemKind::Slider, "intensity is a slider");
    CHECK(it && it->minValue == tw::gore::kIntensityMin, "slider min");
    CHECK(it && it->maxValue == tw::gore::kIntensityMax, "slider max");
    CHECK(it && it->step == 0.5f, "slider step");
}

void TestMasterToggle() {
    tw::Menu m;
    MakeMenu(m);

    // Armed: the fake runtime reports its hooks and the row follows.
    Click(m, tw::gore::kMasterLabel);
    CHECK(tw::gore::Master(), "master on after click");
    CHECK(m.status() == "Gore: hooks installed (3/3)", "status: %s", m.status().c_str());
    Frame(m);
    CHECK(m.findItem(tw::gore::kMasterLabel)->toggled, "row shows on");

    // Disarmed: the game's bytes come back.
    Click(m, tw::gore::kMasterLabel);
    CHECK(!tw::gore::Master(), "master off after second click");
    CHECK(m.status() == "Gore: original code restored", "status: %s", m.status().c_str());
    Frame(m);
    CHECK(!m.findItem(tw::gore::kMasterLabel)->toggled, "row shows off");

    // A signature mismatch answers unavailable and leaves the pack off.
    tw::gore::TestGoreFailMaster();
    Click(m, tw::gore::kMasterLabel);
    CHECK(!tw::gore::Master(), "failed arm leaves pack off");
    CHECK(m.status() == "Gore: signature mismatch - unavailable",
          "status: %s", m.status().c_str());
    Frame(m);
    CHECK(!m.findItem(tw::gore::kMasterLabel)->toggled, "row synced back to off");

    // Partial installs are reported honestly.
    tw::gore::TestGoreSetHookCount(2);
    Click(m, tw::gore::kMasterLabel);
    CHECK(tw::gore::Master(), "partial arm still arms");
    CHECK(m.status() == "Gore: hooks installed (2/3)", "status: %s", m.status().c_str());
}

void TestFeatureToggles() {
    tw::Menu m;
    MakeMenu(m);

    // Defaults: all three features on, pack off.
    CHECK(!tw::gore::Master(), "pack off");
    CHECK(tw::gore::Dismember(), "dismember default on");
    CHECK(tw::gore::BloodDecals(), "decals default on");
    CHECK(tw::gore::ScreenBlood(), "screen default on");

    Click(m, tw::gore::kDismemberLabel);
    CHECK(!tw::gore::Dismember(), "dismember off after click");
    CHECK(m.status() == "Dismemberment off", "status: %s", m.status().c_str());
    Frame(m);
    CHECK(!m.findItem(tw::gore::kDismemberLabel)->toggled, "row follows");

    Click(m, tw::gore::kDecalsLabel);
    CHECK(!tw::gore::BloodDecals(), "decals off after click");
    Frame(m);
    CHECK(!m.findItem(tw::gore::kDecalsLabel)->toggled, "decals row follows");

    Click(m, tw::gore::kScreenLabel);
    CHECK(!tw::gore::ScreenBlood(), "screen off after click");
    Frame(m);
    CHECK(!m.findItem(tw::gore::kScreenLabel)->toggled, "screen row follows");

    // Turn them back on.
    Click(m, tw::gore::kDismemberLabel);
    Click(m, tw::gore::kDecalsLabel);
    Click(m, tw::gore::kScreenLabel);
    CHECK(tw::gore::Dismember() && tw::gore::BloodDecals() && tw::gore::ScreenBlood(),
          "all three back on");
}

void TestIntensitySlider() {
    tw::Menu m;
    MakeMenu(m);

    tw::MenuItem* row = m.findItem(tw::gore::kIntensityLabel);
    CHECK(row && row->value == tw::gore::kIntensityDefault, "row starts at default");

    Step(m, tw::gore::kIntensityLabel, tw::Key::Right);
    CHECK(tw::gore::Intensity() == 3.5f, "runtime followed one step, got %.1f",
          static_cast<double>(tw::gore::Intensity()));
    CHECK(row->value == 3.5f, "row value stepped");
    CHECK(m.status() == "Gore intensity: 3.5", "status: %s", m.status().c_str());

    Step(m, tw::gore::kIntensityLabel, tw::Key::Left);
    CHECK(tw::gore::Intensity() == 3.0f, "step back down");

    // The slider cannot leave the documented range.
    for (int i = 0; i < 30; ++i) Step(m, tw::gore::kIntensityLabel, tw::Key::Right);
    CHECK(tw::gore::Intensity() == tw::gore::kIntensityMax, "clamped at max");
    for (int i = 0; i < 60; ++i) Step(m, tw::gore::kIntensityLabel, tw::Key::Left);
    CHECK(tw::gore::Intensity() == tw::gore::kIntensityMin, "clamped at min");

    // A runtime the row does not know about is pulled back by sync.
    tw::gore::SetIntensity(7.0f);
    CHECK(row->value != 7.0f, "row not yet updated");
    Frame(m);
    CHECK(row->value == 7.0f, "sync pulled the row to the runtime");
}

void TestRenderLines() {
    tw::Menu m;
    MakeMenu(m);
    Click(m, tw::gore::kMasterLabel);

    const auto lines = m.renderLines();
    bool sawMaster = false, sawIntensity = false;
    for (const auto& l : lines) {
        if (l.find("Gore Pack [ON]") != std::string::npos) sawMaster = true;
        if (l.find("Gore intensity <") != std::string::npos) sawIntensity = true;
    }
    CHECK(sawMaster, "rendered master row shows ON");
    CHECK(sawIntensity, "rendered intensity row shows its value");
}

}  // namespace

int main() {
    TestRowsExist();
    TestMasterToggle();
    TestFeatureToggles();
    TestIntensitySlider();
    TestRenderLines();

    std::printf("%d check(s), %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
