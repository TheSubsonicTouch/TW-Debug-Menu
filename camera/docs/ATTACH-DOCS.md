# Attach to the player - the feature, in the menu's own words

This is the section to fold into the debug menu's documentation (`INSTRUCTIONS.txt` and
`Docs/DebugMenu-Full-Reference.txt`) once the module is rebuilt. It is written the way the
rest of that document is: what it does, how to use it, what to type, and what to do when it
does not work. It carries no build number of its own - the rebuild picks the next one.

---

## Attach to the player

The free camera can now be **attached to the player**: instead of flying on its own, it
sits in the player's own eyes - exactly where their camera is, looking exactly where they
look - and turns as they turn. Walk down a street, drive, fight, look over a railing: the
view is theirs, live, with nothing to catch up.

It is not the follow (P). A follow keeps its distance and copies the player's steps, so it
lags on a turn and drifts over time. Attached has no distance to keep: the pose the game
writes for its own camera is used for the camera's pose, every frame, so there is nothing
to lag and nothing to drift.

### Using it

    Insert                              open the menu
    CAMERA > Attach to the player       click it, next to "Free Camera"
    A                                   the same thing from the keyboard while flying

  - Clicking it with the camera off switches the camera on as well. Attaching to the
    player implies wanting the camera; one click is one click.
  - The status line says what happened: "Attach: on - looking through the player's eyes",
    or "Attach: queued - the camera attaches as soon as it has found the player" when the
    camera has not found the player's own camera yet (a loading screen, a cutscene).
  - The row's switch shows what the camera is doing, not what was last clicked. If the
    camera lets go on its own - F10, free cam switched off, a car taking the view - the
    row goes back to off with it, and the next click turns it on again rather than off.
  - A second click (or `A`) lets go. The free camera stays where the player's eyes were,
    aimed where they were looking, and flies from there.

### What it does to the controls

  - **Nothing.** While attached the character has the keyboard, the mouse and the pad
    exactly as they do without the mod: walk, run, fight, shoot, drive, interact, look
    around. The camera's flight keys (`W A S D`, Space/C, the right mouse button, the
    arrow keys) are the character's while attached, not the camera's.
  - That is the difference from flying. With free cam on and no attachment the camera is
    yours and the character is held back. Attached is the opposite: the character is
    yours and the camera is theirs.
  - `O` (freeze), `P` (follow), `L`/`J` (the keyframe path), F10 and switching free cam
    off all let the attachment go, because every one of them is a way of watching the
    player from somewhere else. The log records which one did it.

### What it does to the game

  - The matrices in the camera component are written with the player's pose, as the
    game's own camera wrote them; the view accessor answers with them too, so the picture
    follows even where the game redraws its camera every frame.
  - Nothing else about the game changes: no field is flagged, no AI is touched, no other
    camera is patched. Switching the attachment off puts the game's own camera back, the
    same way switching free cam off always has.
  - Getting into a car, a teleport or a cutscene replaces the game's camera object. The
    module finds the new one as it always did, and the attachment is made again on it,
    because the attachment is your request, not the camera's.

### In TW_MenuLog.txt

Turn the camera on, attach, and look for these lines in this order:

    FreeCam: camera thread up (build 40: ...)
    FreeCam: switched on, asking the renderer which camera it draws
    FreeCam: using the camera the renderer asks for at 0000... view +0x40, world +0x80, ...
    FreeCam: on at x y z (yaw ..., pitch ...)
    FreeCam: attached to the player at x y z - the camera sits at the eye and looks where
             the player looks (pull-back 0.0 m); the player has the controls, A lets go
    FreeCam: camera at x y z, view accessor hooked, answered 118 of 120 calls, ...
             attached to the player, the eye answered

`the eye answered` is the count of times the renderer asked for the view and got the
player's own pose. It climbing means the picture is the player's view.

And the way out:

    FreeCam: detached from the player; the camera stays at x y z, aimed where the player
             was looking
    FreeCam: off after 0 units

### If it does not work

    FreeCam: attach asked for before the camera was found; it is kept until there is one
    FreeCam: cannot attach - the player's transform is not readable yet

Both mean you are not in the world yet, or the character has not spawned: get into Hong
Kong, then click it again (the ask is kept, so it attaches by itself once the camera comes
up).

    FreeCam: attached to the player, but the renderer has not asked this camera for its
             view since; the eye is copied, the picture may not be

The attachment is on, and the pose is right, but the game is drawing through a different
function on this build. Send the log - the lines above it say which camera was picked.

    FreeCam: the camera object is gone from 0000..., resolving again

Normal when you get into a car or a cutscene starts. The attachment is re-made on the new
camera; the line before it should say so.

    Free camera: game module not found

The menu cannot see `TriadWars.exe` at all - usually the wrong DLL for the game build.
Nothing was changed.

### Where it lives in the sources

The menu's DLL is built from two repositories: **TW_FreeCamera** (the menu and the camera
module, `FreeCam/menu/`) and **TestingSkybox** (the rest of the menu's sources and Dear
ImGui). The attachment is four new module files (`freecam_bus.*`, `freecam_attach_menu.*`),
the `fc_attach*` calls in the camera core, and four insertions into the menu's own sources -
all of it enumerated in `camera/docs/INTEGRATION.md`.

Build 48 of the DLL that ships in `TriadWars-Menu (1).zip` was not built from those
repositories as they are published - it carries the spawner, noclip, wardrobe and animation
browser, which are not in either checkout. A rebuild from them carries this feature and the
camera; it is not a drop-in replacement for build 48 unless those later sections are given
up. Keep the shipped DLL if you want them, and treat this as the patch to fold into the
build that has everything.

### Turning it off

Click the row again, press `A`, or press F10. There is no state to get stuck in: F10 puts
the camera back and lets go of the player from anywhere, and so does switching free cam
off. The rest of the game is untouched, and deleting `dinput8.dll` removes all of it.

---

## Changelog entry

For the "WHAT CHANGED IN THIS BUILD" section:

> - **Attach to the player.** CAMERA > "Attach to the player", or `A` while
>   flying: the free camera stops flying and rides on the player, at their eye and looking
>   where they look, turning with their look. It is not the follow - there is no offset to
>   keep and nothing is integrated, so it cannot lag or drift: the pose the game writes for
>   its own camera is the camera's pose, every frame, answered through the view accessor as
>   well. The player keeps the controls entirely, which is the point; `O`, `P`, the
>   keyframe path, F10 and switching free cam off all let go, and the row's switch follows
>   the camera rather than the last click. The attachment survives the game replacing its
>   camera (car, teleport, cutscene) and is never re-made against a camera that has wandered
>   off the player. Experimental: not yet measured in game, and the first run should be
>   watched with TW_MenuLog.txt open. 300 camera checks, 38 menu checks and 24 checks of
>   the full click-to-camera path pass; the DLL builds from the two source repositories
>   with `camera/tools/build_dll.sh` and the built binary is checked for the row, the
>   exports and the absence of process-touching imports.
