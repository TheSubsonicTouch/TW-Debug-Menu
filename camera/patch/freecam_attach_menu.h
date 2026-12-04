// freecam_attach_menu.h - the debug menu's "Attach to the player" feature.
//
// This is the menu half of the attachment: the row itself, what its switch says, and
// the one-line status. It talks to the camera through the module's public interface
// (FreeCamSetAttached / FreeCamAttached / FreeCamAttachStatus), never to its state, and
// it can be built and tested with no game, no Windows and no camera at all - the test
// binary swaps the three camera calls for plain variables with TWMENU_TEST.
//
// The row's switch follows the camera, not the last click:
//
//   * the status is read once per frame before a click is handled (poll), so a camera
//     that let go of the player on its own - F10, a chase camera that came back, free
//     cam switched off - puts the row back to off without being asked;
//   * the row remembers whether it asked (its own intent) for the one tick between the
//     click and the camera's answer, so a click on a camera that has not answered yet
//     turns into the opposite ask rather than into the same one twice;
//   * clicking on does not need the camera to be running: the camera is switched on by
//     the same ask and the attach waits on its bus until there is a player to attach to.
#pragma once

#include <string>

namespace tw {

class Menu;   // the menu's own model (menu_core.h); only the two helpers below need it

namespace menu {

// What the row is, in the menu's own words. Change here, not at the call sites.
extern const char *const kAttachLabel;      // "Attach to the player"
extern const char *const kAttachHint;       // the one-liner under the menu's help
extern const char *const kAttachHotkey;     // "A"

// What the camera said the last time it published (true = attached), or
// kAttachUnknown before it has said anything.
constexpr int kAttachUnknown = -1;
int AttachReadCamera();

// A click on the row has flipped the switch to `clickedOn`. Sends the ask the click
// means (which is not always that value - see the pending note above) and returns the
// line for the status bar.
std::string AttachApply(bool clickedOn);

// The switch as it should be drawn: the camera's answer when there is one, the row's own
// ask while the answer is on its way. This is the whole reason the row can be trusted.
bool AttachToggled(bool lastToggled);

// One line for the status bar: what the camera says, plus how to undo it.
std::string AttachStatusLine();

// True when the menu wants the camera attached and the camera has not answered yet.
bool AttachPending();

// --- what the menu's own source calls ----------------------------------------------
//
// Both take the menu's model, so they compile only where menu_core.h is available; the
// test binary includes it too, which is the point - the row is built and clicked in the
// tests with no game behind it.

// Adds the row, right where the menu's camera switches are. Call it from buildDebugMenu,
// next to the "Free Camera" toggle.
void AddAttachRow(Menu& menu);

// Once a frame, before input is handled, so the switch shows what the camera is doing.
// A camera that let go on its own (F10, a chase camera coming back, free cam switched
// off) puts the row back to off here, without anybody clicking.
void SyncAttachRow(Menu& menu);

}  // namespace menu
}  // namespace tw
