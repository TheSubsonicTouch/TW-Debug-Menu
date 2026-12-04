// test_attach_menu.cpp - the "Attach to the player" row, with no game behind it.
//
// Builds against the menu's own model (menu_core.h) and the attach feature's menu half,
// with TWMENU_TEST replacing the camera's three calls with plain variables. What is
// checked here is the part that cannot be checked in game and gets wrong quietly: which
// way the switch goes, what a click means while the camera is still answering, and
// whether the row follows a camera that let go on its own.
//
//   python camera/tools/run_tests.py

#include <cstdio>
#include <string>

#include "freecam_attach_menu.h"
#include "menu_core.h"

// --- the camera, replaced -----------------------------------------------------------

void TestAttachSetAttached(bool on);
void TestAttachForget();
void TestAttachSilent();
void TestAttachAccept(bool accepted);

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

// A fresh row, the way buildDebugMenu adds it. Built in place: the row's click closes
// over the menu it belongs to, so it must outlive this call.
void MakeMenu(tw::Menu &m) {
    TestAttachForget();
    m.clear();
    tw::MenuItem freecam;
    freecam.label = "Free Camera";
    freecam.kind = tw::ItemKind::Toggle;
    m.addItem(freecam);
    tw::menu::AddAttachRow(m);
    m.setVisible(true);          // a click only counts while the menu is up
}

// One frame of the menu: read the camera, then let the row say what it says.
void Frame(tw::Menu &m) { tw::menu::SyncAttachRow(m); }

// One click on the row, through the menu's own key path, exactly as the game does it.
void Click(tw::Menu &m) {
    tw::MenuItem *row = m.findItem(tw::menu::kAttachLabel);
    m.select(static_cast<std::size_t>(row - &m.items()[0]));
    m.handleKey(tw::Key::Select);
}

bool RowOn(tw::Menu &m) {
    const tw::MenuItem *row = m.findItem(tw::menu::kAttachLabel);
    return row && row->toggled;
}

bool CameraOn() {
    // the test camera's answer, read through the feature's own reader
    return tw::menu::AttachReadCamera() == 1;
}

void test_row_is_built(void) {
    tw::Menu m;
    MakeMenu(m);
    const tw::MenuItem *row = m.findItem(tw::menu::kAttachLabel);
    CHECK(row != nullptr, "the row is in the menu");
    CHECK(row && row->kind == tw::ItemKind::Toggle, "as a switch");
    CHECK(row && row->label == "Attach to the player", "with the name the docs use");
    CHECK(row && !row->toggled, "off to begin with");
    CHECK(!CameraOn(), "and the camera says so too");
    CHECK(m.items().size() == 2, "it sits next to the Free Camera switch");
    CHECK(m.items()[0].label == "Free Camera", "after it");
}

void test_click_turns_it_on_and_off(void) {
    tw::Menu m;
    MakeMenu(m);
    Frame(m);

    Click(m);
    CHECK(RowOn(m), "a click shows on at once");
    CHECK(CameraOn(), "the camera has it");
    CHECK(m.status().find("on") != std::string::npos, "and the status line says on (%s)",
          m.status().c_str());

    Frame(m);
    CHECK(RowOn(m), "and it stays on the next frame");

    Click(m);
    CHECK(!RowOn(m), "a second click shows off");
    CHECK(!CameraOn(), "and the camera let go");
    CHECK(m.status().find("off") != std::string::npos, "the status line says off");
}

// The camera takes a frame or two to answer (it has to find the player first). The row
// has to show what was asked, and a second click has to undo it - not repeat it.
void test_pending_then_answered(void) {
    tw::Menu m;
    MakeMenu(m);
    TestAttachAccept(false);     // the camera cannot take the attach yet
    Frame(m);

    Click(m);
    CHECK(RowOn(m), "a click the camera has not answered yet still shows on");
    CHECK(tw::menu::AttachPending(), "and the row knows it is pending");
    CHECK(!CameraOn(), "the camera is not attached yet");

    Frame(m);
    CHECK(RowOn(m), "still on while it waits");
    CHECK(tw::menu::AttachPending(), "still pending");

    // a second click while the first is still in the air is the opposite ask
    Click(m);
    CHECK(!RowOn(m), "a second click while pending asks the other way");
    CHECK(!tw::menu::AttachPending(), "and that ask is answered at once");

    // now the camera turns the first one on by itself: the row must follow it
    TestAttachAccept(true);
    TestAttachSetAttached(true);
    Frame(m);
    CHECK(RowOn(m), "the row follows the camera when it attaches on its own");
    CHECK(!tw::menu::AttachPending(), "nothing is pending any more");
}

// F10, free cam switched off, or a chase camera coming back: the camera lets go without
// the menu being asked. The row has to show that, or the next click does nothing.
void test_camera_lets_go_on_its_own(void) {
    tw::Menu m;
    MakeMenu(m);
    Frame(m);
    Click(m);
    CHECK(RowOn(m) && CameraOn(), "on after the click");

    TestAttachSetAttached(false);      // F10
    Frame(m);
    CHECK(!RowOn(m), "the row shows off after the camera let go");
    CHECK(!CameraOn(), "and the camera agrees");

    Click(m);
    CHECK(RowOn(m) && CameraOn(), "so the next click turns it on again, not off");
}

// A camera that is not there at all (no game module, or the thread never started) must
// not leave the row stuck on.
void test_camera_refuses(void) {
    tw::Menu m;
    MakeMenu(m);
    TestAttachAccept(false);
    Frame(m);

    Click(m);
    CHECK(RowOn(m), "the click shows at once (the ask is out)");
    CHECK(m.status().find("Attach:") == 0, "the status line is about the attach (%s)",
          m.status().c_str());
    CHECK(tw::menu::AttachPending(), "and it is pending, not done");
}

void test_status_line_and_names(void) {
    tw::Menu m;
    MakeMenu(m);
    Frame(m);
    const std::string off = tw::menu::AttachStatusLine();
    CHECK(off.find("off") != std::string::npos, "off reads off (%s)", off.c_str());
    CHECK(off.find("A") != std::string::npos, "and says which key does it");

    Click(m);
    Frame(m);
    const std::string on = tw::menu::AttachStatusLine();
    CHECK(on.find("on") != std::string::npos, "on reads on (%s)", on.c_str());
    CHECK(on.find("player") != std::string::npos, "and says whose eyes");

    CHECK(tw::menu::kAttachHotkey && tw::menu::kAttachHotkey[0] == 'A', "the key is A");
    CHECK(tw::menu::kAttachHint && tw::menu::kAttachHint[0] != '\0', "there is a one-liner");
}

// Before the camera has ever run (right after the game starts, or on a build where the
// camera module did not come up) the row says so rather than pretending to be off.
void test_camera_has_not_answered_yet(void) {
    tw::Menu m;
    TestAttachSilent();
    tw::MenuItem freecam;
    freecam.label = "Free Camera";
    freecam.kind = tw::ItemKind::Toggle;
    m.addItem(freecam);
    tw::menu::AddAttachRow(m);
    m.setVisible(true);

    Frame(m);
    CHECK(!RowOn(m), "no answer yet reads as off on the row");
    const std::string line = tw::menu::AttachStatusLine();
    CHECK(line.find("waiting") != std::string::npos, "and the status says it is waiting (%s)",
          line.c_str());
}

}  // namespace

int main() {
    test_row_is_built();
    test_click_turns_it_on_and_off();
    test_pending_then_answered();
    test_camera_lets_go_on_its_own();
    test_camera_refuses();
    test_status_line_and_names();
    test_camera_has_not_answered_yet();

    std::printf("%d check(s), %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
