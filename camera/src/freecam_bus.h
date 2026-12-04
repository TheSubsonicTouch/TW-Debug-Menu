/* FreeCam bus - one-way doors between the menu and the camera.
 *
 * The menu and the camera run on different threads, and the camera's state belongs to
 * the camera's thread: it was built there, the game's matrices are written there, and
 * every switch in it (freeze, follow, playback) is made there. So the menu does not
 * touch fc_state at all. It asks for a change here, and the camera thread takes the
 * request on its next tick and publishes what it ended up doing.
 *
 * Two slots, no locks:
 *
 *   request   what the menu last asked for (-1 none, 0 off, 1 on). It stays set until
 *             the camera thread takes it, so asking before the camera has found the
 *             player's view is not lost; asking twice replaces the first ask.
 *   state     what the camera thread has (-1 never published, 0 off, 1 on), plus a
 *             counter that goes up on every publish, so a reader can tell a fresh
 *             answer from a stale one.
 *
 * A plain int written by one thread and read by another is not a guarantee in the
 * abstract; it is what the rest of this module uses for the same hand-over (g_want,
 * g_live), it is what Windows guarantees for aligned ints, and the value is small
 * enough that a torn read is not possible. The generation counter makes a reader's
 * decision "did this change since I last looked" reliable.
 */
#ifndef FREECAM_BUS_H
#define FREECAM_BUS_H

#ifdef __cplusplus
extern "C" {
#endif

/* Nothing has been asked for / nothing has been published. */
#define FC_BUS_NONE (-1)

/* Menu side: ask for the camera to be attached to the player (1) or let go (0).
 * Replaces any request that has not been taken yet. */
void fc_bus_request(int on);

/* Camera side: take the request. Returns FC_BUS_NONE when there is nothing to do,
 * otherwise 0 or 1, and clears it so the same ask is not applied twice. */
int fc_bus_take_request(void);

/* Camera side: say what is true now. Bumps the generation counter. */
void fc_bus_publish(int attached);

/* Menu side: what the camera last said. FC_BUS_NONE until it has said anything. */
int fc_bus_published(void);

/* Menu side: goes up every time the camera publishes. Compare with the value you saw
 * last to know whether anything changed at all. */
int fc_bus_generation(void);

/* Back to the starting state. For tests and for a clean install; the game never needs
 * it, but a restart of the camera thread does. */
void fc_bus_reset(void);

/* The text the menu's row shows: "on", "off", "pending", or "waiting for the camera". */
const char *fc_bus_state_text(int request, int published, int pending);

#ifdef __cplusplus
}
#endif

#endif /* FREECAM_BUS_H */
