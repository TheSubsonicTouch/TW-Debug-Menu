// freecam_attach_menu.cpp - see freecam_attach_menu.h.
//
// The menu's copy of what the camera is doing. One int each way:
//
//   g_camera    the last answer read from the camera (kAttachUnknown until it answers)
//   g_want      what the row last asked for (kAttachUnknown until it is clicked)
//
// "Pending" is the tick between a click and the camera's answer. The row shows the ask
// while it is pending and the camera's answer the rest of the time, so it never lies in
// either direction: no on that goes back to off by itself, and no click that does
// nothing because the row was already drawn as on.

#include "freecam_attach_menu.h"

#ifdef TWMENU_TEST
// The test build has no game. These three are the camera's whole menu-facing surface.
static bool  g_testAttached = false;
static bool  g_testAnswered = false;
static bool  g_testAccepted = true;
void TestAttachSetAttached(bool on) { if (g_testAccepted) { g_testAttached = on; g_testAnswered = true; } }
// A camera that is running and has nothing attached - the usual starting point.
void TestAttachForget() { g_testAttached = false; g_testAnswered = true; }
// A camera that has never run: it has not said anything, so the row says so.
void TestAttachSilent() { g_testAttached = false; g_testAnswered = false; }
void TestAttachAccept(bool accepted) { g_testAccepted = accepted; }
#else
#include "freecam_game.h"
#endif

namespace tw {
namespace menu {

const char *const kAttachLabel = "Attach to the player";
const char *const kAttachHint =
    "A: the camera rides on the player - their eye, their look, no catch-up";
const char *const kAttachHotkey = "A";

namespace {

int g_camera = kAttachUnknown;   // the camera's last published answer
int g_want = kAttachUnknown;     // what this row last asked for

bool Attached() {
#ifdef TWMENU_TEST
    return g_testAnswered && g_testAttached;
#else
    return game::FreeCamAttached();
#endif
}

std::string Send(bool on) {
#ifdef TWMENU_TEST
    TestAttachSetAttached(on);
    if (!g_testAccepted) return "Attach: not available";
    return on ? std::string("Attach: on - looking through the player's eyes")
              : std::string("Attach: off - the camera is its own");
#else
    return game::FreeCamSetAttached(on);
#endif
}

std::string CameraStatus() {
#ifdef TWMENU_TEST
    return g_testAnswered ? (g_testAttached ? std::string("Attach: on - looking through the player's eyes")
                                            : std::string("Attach: off - the camera is its own"))
                          : std::string("Attach: waiting for the camera");
#else
    return game::FreeCamAttachStatus();
#endif
}

}  // namespace

int AttachReadCamera() {
    g_camera = Attached() ? 1 : 0;
    // The camera agreeing with the ask is the answer; nothing is pending any more.
    if (g_want != kAttachUnknown && (g_want == 1) == (g_camera == 1)) g_want = kAttachUnknown;
    return g_camera;
}

bool AttachToggled(bool lastToggled) {
    (void)lastToggled;      // the camera is the truth; the old switch value is not
    if (g_want != kAttachUnknown) return g_want == 1;
    g_camera = Attached() ? 1 : 0;
    return g_camera == 1;
}

bool AttachPending() {
    if (g_want == kAttachUnknown) return false;
    return (g_want == 1) != (Attached() ? 1 : 0);
}

std::string AttachApply(bool clickedOn) {
    // The menu has already flipped the switch before this is called. What the ask is
    // depends on the row's own state, not on that flipped value: while an ask is pending
    // the row shows the ask, so the next click is the opposite one. Reading the old
    // switch value instead would make a second click repeat the first while the camera
    // was still answering.
    const bool wantOn = !(AttachToggled(!clickedOn));
    if (wantOn == Attached()) {
        g_want = kAttachUnknown;
        return CameraStatus();
    }

    g_want = wantOn ? 1 : 0;
    std::string line = Send(wantOn);
    g_camera = Attached() ? 1 : 0;
    if ((g_want == 1) == (g_camera == 1)) g_want = kAttachUnknown;   // answered at once
    return line;
}

std::string AttachStatusLine() {
    std::string line = CameraStatus();
    if (line.find("off") != std::string::npos) {
        line += " - click, or press A in game, to ride on the player";
    }
    return line;
}

}  // namespace menu
}  // namespace tw
