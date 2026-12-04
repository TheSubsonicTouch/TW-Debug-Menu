# Attach to the player - the camera that rides on your character

A new camera mode for the Triad Wars debug menu: **Attach to the player**. The free camera
stops flying and sits in the player's own eyes - same position, same aim, same frame - and
turns with their look input. Walk, drive, fight and look around, and the view is theirs.

It is not a follow. A follow keeps an offset and copies the player's steps each tick, so it
lags and drifts. Attached has no offset at all: the pose the game writes for its own camera
*is* the camera's pose, taken every frame from the slot the renderer is about to draw from.

```
Insert                    open the menu
CAMERA > Attach to the player    click it (next to "Free Camera")
A                         same thing from the keyboard, while flying
F10                       panic: camera back, attach off
```

## What is in here

```
camera/src/          the camera module's sources, extended (freecam.h/.c, freecam_game.*)
camera/src/freecam_bus.*        new: the menu -> camera hand-over (no locks, one int each way)
camera/patch/        the menu half: the row, its switch, and the patch to the menu's source
camera/patch/upstream/          the camera module's patch, as a diff against the published sources
camera/tools/run_tests.py       builds and runs both test binaries
```

`camera/src/test_freecam.c` is the camera module's own test suite, extended with the
attached-pose checks; `camera/patch/test_attach_menu.cpp` is the row's, with the camera
replaced by plain variables.

## Tests

```sh
python3 camera/tools/run_tests.py
== camera core
300 check(s), 0 failure(s)
== attach row
38 check(s), 0 failure(s)
```

Both are plain C99 / C++17 with no game and no Windows calls, which is the point: the two
things that go wrong quietly - the maths of the pose, and which way the row's switch goes
while the camera is still answering - are checked here rather than in game.

## How it works

**The pose.** The free camera already hooks the game's view accessor (`GetViewMatrix`, the
one function the renderer calls to find out where the camera is). While attached:

* `PeekGameCameraAngles` reads the camera component's own world matrix every tick, as it is
  - the game writes it from the player's look input a frame at a time;
* the accessor hands that same matrix straight back, so what is drawn is the pose the game
  had just written, not a rebuilt one. A matrix rebuilt from cached angles would be a frame
  behind on every turn;
* the matrices are written into the component as well, and both are double buffered, so the
  accessor (which the renderer calls on its own thread) always reads a whole matrix.

**No drift, no lag.** Nothing is integrated and nothing is smoothed: there is no "move by
the player's step" and no "turn by the angle they turned". Each frame replaces the pose.

**The player keeps the controls.** The module already holds the game's keyboard back while
the camera flies. Attached is the opposite case - the camera *is* the player - so the
input hold is off, and the character walks and looks exactly as it does without the mod.

**One switch, one truth.** The menu row shows what the camera says, read once a frame. A
camera that let go on its own (F10, free cam switched off, a car taking the view) puts the
row back to off by itself, and a click while the camera is still answering turns into the
opposite ask rather than the same one twice.

**It survives the camera being replaced.** Getting into a car, a teleport, a cutscene: the
game switches camera objects, the module finds the new one and flies from it. The
attachment is the player's request, not the camera's, so it is carried across.

**Fails safe.** If the player's camera cannot be read, the camera stays where it is and the
log says why; if the eye stops being near the player, the module looks for the camera
again. The eye is never invented.

## Using it

Click **CAMERA > Attach to the player**, or press **A** while the camera is on. The camera
comes on by itself if it was off - attaching to the player means wanting the camera.

While attached the flight keys (`W A S D`, Space/C, the right mouse button) are the
player's, not the camera's. `O` (freeze), `P` (follow) and the keyframe path all let the
attachment go, because they are all ways of watching the player from somewhere else; FL10
or switching free cam off does too. Clicking the row again (or `A`) lets go and leaves the
free camera at the player's last eye position, aimed where they were looking.

## Applying it to the module and the menu

See [`docs/INTEGRATION.md`](docs/INTEGRATION.md). In short:

```sh
python3 camera/patch/apply_menu_patch.py /path/to/TW_FreeCamera
```

which copies the new files in, applies the camera patch, adds the row to the menu's own
source (four exact one- and eight-line insertions, all named in the script), and prints the
two lines `build_menu.sh` needs. It is safe to run twice.

## Limits, stated plainly

* **Not tested in the game.** Nothing here has been run against `TriadWars.exe`: there is
  no copy of the game in this repository. The pose maths and the row are unit tested, and
  the game-side code is written against the published module's own structures and verified
  offsets, but the first in-game run is yours. `TW_MenuLog.txt` says what happened - see
  the troubleshooting section in [`docs/ATTACH-DOCS.md`](docs/ATTACH-DOCS.md).
* **The DLL this repository ships is not rebuilt.** `TriadWars-Menu (1).zip` carries build
  48 of `dinput8.dll`. This feature is source; it needs `build_menu.sh` and `zig` to become
  a DLL, exactly as the module's own README describes.
* **Attached is the game's own camera.** Expect the game's own behaviour: the character's
  head may be in shot where the game puts it, weapon aim is the game's, and a cutscene will
  take the view away (the attachment is re-made when the camera comes back).
