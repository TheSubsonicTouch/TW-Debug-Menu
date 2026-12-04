// test_attach_bus.cpp - the whole path, from a click to the camera's state and back.
//
// This is the integration test the feature needs: the real menu row (compiled exactly as
// the menu compiles it, no test switches), the real hand-over, and the real camera core's
// fc_attach - with only the game replaced, because the game cannot run here.
//
// The substitution is at the link, not in the code under test: freecam_attach_menu.cpp is
// built against the module's own freecam_game.h, and this file provides the three
// functions it calls (FreeCamSetAttached / FreeCamAttached / FreeCamAttachStatus) plus a
// fake camera thread that does what Loop() does - takes the ask off the bus, attaches,
// publishes. So a click here goes through every piece of code the game would run except
// the memory reads.
//
//   python camera/tools/run_tests.py

#include <cmath>
#include <cstdio>
#include <string>

#include "freecam.h"
#include "freecam_bus.h"
#include "freecam_attach_menu.h"
#include "freecam_game.h"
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

// --- the camera, standing in for the game ------------------------------------------

fc_state g_cam;          // the camera's own state, the real one
bool     g_live = false; // the camera thread's "a camera has been found"
float    g_eye[3] = { 10.0f, 20.0f, 30.0f };
float    g_yaw = 0.4f, g_pitch = 0.1f;
int      g_attachCalls = 0;

// What the camera thread does with the menu's ask: take it, and apply it.
void CameraTick() {
    const int want = fc_bus_take_request();
    if (want == FC_BUS_NONE) return;
    if (!g_live) {                       // no camera yet: the ask waits
        fc_bus_request(want);
        return;
    }
    if (want) {
        fc_attach(&g_cam, 1);
        g_attachCalls++;
    } else {
        fc_attach(&g_cam, 0);
    }
    fc_bus_publish(want);
}

// The first frame of an attachment: the game's own camera pose arrives.
void CameraFrame() {
    if (!fc_attached(&g_cam)) return;
    fc_mat world;
    fc_attach_pose(&g_cam, g_eye, g_yaw, g_pitch, 0.0f, &world);
}

void Reset() {
    fc_config cfg;
    fc_config_defaults(&cfg);
    fc_init(&g_cam, &cfg);
    fc_mat start;
    fc_mat_from_pose(&start, g_eye, g_yaw, g_pitch, 0);
    fc_set_active(&g_cam, 1, &start);
    fc_bus_reset();
    g_live = true;
}

}  // namespace

// --- the three calls the menu makes, wired to the real camera core ------------------

namespace tw {
namespace game {

std::string FreeCamSetAttached(bool on) {
    if (on && fc_bus_published() == 1) return "Attach: already attached to the player";
    fc_bus_request(on);
    return on ? "Attach: queued - the camera attaches as soon as it has found the player"
              : "Attach: letting go of the player";
}

bool FreeCamAttached() { return fc_bus_published() == 1; }

std::string FreeCamAttachStatus() {
    const int state = fc_bus_published();
    if (state == FC_BUS_NONE) return "Attach: waiting for the camera";
    if (state == 1) return "Attach: on - looking through the player's eyes";
    return "Attach: off - the camera is its own";
}

}  // namespace game
}  // namespace tw

namespace {

void Frame(tw::Menu &m) { tw::menu::SyncAttachRow(m); }

void Click(tw::Menu &m) {
    tw::MenuItem *row = m.findItem(tw::menu::kAttachLabel);
    m.select(static_cast<std::size_t>(row - &m.items()[0]));
    m.handleKey(tw::Key::Select);
}

bool RowOn(tw::Menu &m) {
    const tw::MenuItem *row = m.findItem(tw::menu::kAttachLabel);
    return row && row->toggled;
}

void MakeMenu(tw::Menu &m) {
    m.clear();
    tw::MenuItem fc;
    fc.label = "Free Camera";
    fc.kind = tw::ItemKind::Toggle;
    m.addItem(fc);
    tw::menu::AddAttachRow(m);
    m.setVisible(true);
}

// One click, one frame of the camera, one frame of the menu: the round trip.
void test_click_reaches_the_camera(void) {
    Reset();
    tw::Menu m;
    MakeMenu(m);

    Frame(m);
    CHECK(!RowOn(m), "off to begin with");
    CHECK(!fc_attached(&g_cam), "and the camera is not attached");

    const int before = g_attachCalls;
    Click(m);
    // the click goes out through FreeCamSetAttached, which leaves the ask on the bus; the
    // camera thread is what turns it into a change
    CameraTick();
    CHECK(fc_attached(&g_cam), "the camera takes the ask and attaches");
    CHECK(g_attachCalls == before + 1, "through the camera core's own fc_attach");

    CameraFrame();
    fc_mat got;
    float pos[3], yaw = 0.0f, pitch = 0.0f;
    fc_mat_from_pose(&got, g_cam.pos, g_cam.yaw, g_cam.pitch, 0);
    fc_mat_to_pose(&got, pos, &yaw, &pitch, 0);
    CHECK(std::fabs(pos[0] - g_eye[0]) < 1e-3 && std::fabs(pos[1] - g_eye[1]) < 1e-3 &&
          std::fabs(pos[2] - g_eye[2]) < 1e-3,
          "and the camera's pose is the player's eye (%.2f %.2f %.2f)", pos[0], pos[1], pos[2]);
    CHECK(std::fabs(yaw - g_yaw) < 1e-3 && std::fabs(pitch - g_pitch) < 1e-3,
          "looking where the player looks (%.3f %.3f, wanted %.3f %.3f)", yaw, pitch, g_yaw, g_pitch);

    Frame(m);
    CHECK(RowOn(m), "the row shows on once the camera has answered");
    CHECK(!tw::menu::AttachPending(), "with nothing pending any more");
}

void test_click_again_lets_go(void) {
    Reset();
    tw::Menu m;
    MakeMenu(m);
    Click(m);
    CameraTick();
    Frame(m);
    CHECK(RowOn(m) && fc_attached(&g_cam), "attached");

    Click(m);
    CameraTick();
    CHECK(!fc_attached(&g_cam), "a second click detaches through fc_attach");
    Frame(m);
    CHECK(!RowOn(m), "and the row shows off");
}

// The camera is not up yet (a loading screen). The click must not be lost, and the row
// must not claim it worked.
void test_ask_waits_for_the_camera(void) {
    Reset();
    g_live = false;                   // no camera found yet
    tw::Menu m;
    MakeMenu(m);
    Frame(m);

    Click(m);
    CameraTick();                     // the thread runs but has nothing to attach to
    CHECK(!fc_attached(&g_cam), "nothing is attached before there is a camera");
    Frame(m);
    CHECK(RowOn(m), "the row shows the ask");
    CHECK(tw::menu::AttachPending(), "and says it is pending");

    g_live = true;                    // the camera is found
    CameraTick();
    CHECK(fc_attached(&g_cam), "the ask kept on the bus is applied as soon as there is a camera");
    Frame(m);
    CHECK(RowOn(m), "and the row stays on");
    CHECK(!tw::menu::AttachPending(), "no longer pending");
}

// F10 / free cam off: the camera lets go without being asked. The row must follow.
void test_camera_lets_go_on_its_own(void) {
    Reset();
    tw::Menu m;
    MakeMenu(m);
    Click(m);
    CameraTick();
    Frame(m);
    CHECK(RowOn(m), "attached");

    fc_attach(&g_cam, 0);             // the camera side lets go on its own
    fc_bus_publish(0);
    Frame(m);
    CHECK(!RowOn(m), "the row follows the camera, not the last click");
    CHECK(tw::game::FreeCamAttached() == false, "and the reader the menu uses agrees");
}

// Attached is not following: the camera keeps its own pose from the player's, and the
// player's controls are the player's.
void test_attached_is_not_following(void) {
    Reset();
    float player[3] = { 1.0f, 2.0f, 3.0f };
    fc_attach(&g_cam, 1);
    CHECK(!fc_following(&g_cam), "no follow is left on");
    fc_follow(&g_cam, player, 1);
    CHECK(!fc_attached(&g_cam), "following drops the attachment (one camera, one mode)");
    CHECK(fc_following(&g_cam), "and the follow takes over");
    fc_attach(&g_cam, 1);
    CHECK(fc_attached(&g_cam) && !fc_following(&g_cam), "and attaching drops the follow");
}

}  // namespace

int main() {
    test_click_reaches_the_camera();
    test_click_again_lets_go();
    test_ask_waits_for_the_camera();
    test_camera_lets_go_on_its_own();
    test_attached_is_not_following();

    std::printf("%d check(s), %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
