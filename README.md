# TW-Debug-Menu

Triad Wars debug menu and mod suite.

## What is in here

| | |
| --- | --- |
| `TriadWars-Menu (1).zip` | the shipped package: the offline LocalServer, the launchers, and build 48 of the in-game debug menu (`dinput8.dll`) with its full reference under `Docs/`. `localserver/` is that server as source; `devdata/` (the analysis dump) and `state.json` (your profile) are not in git |
| `camera/` | the **Attach to the player** camera mode, its menu row, its tests, and a script that builds `dinput8.dll` from the two source repositories |
| `localserver/` | the local server the package runs, as source: `state.py`, `handlers.py`, `data/*.json`, `tools/` |
| [`UNLOCK.md`](UNLOCK.md) | **Unlock all content**: what the menu press writes, what the server fills from it, and what the player ends up with |
| [`package/`](package/README.md) | the one launcher this repository changes (`Play-TriadWars.bat`, with the Python check); the build script that assembles the drag-and-drop folder is `camera/tools/build_package.sh` |

## The drag-and-drop folder

`dist/TriadWars-DragAndDrop` is one folder whose **contents** go next to `TriadWars.exe`:
the debug menu DLL, the local server as source, the launchers, `SETUP.txt`. It is built, not
checked in (2.6 MB, ~1 min):

```sh
camera/tools/build_package.sh                       # -> dist/TriadWars-DragAndDrop
TW_FREECAMERA=/path/to/TW_FreeCamera TESTING_SKYBOX=/path/to/TestingSkybox \
    camera/tools/build_package.sh                   # reuse existing checkouts
ZIG=/path/to/zig camera/tools/build_package.sh      # if zig is not on PATH
```

It runs `camera/tools/build_dll.sh` (cloning the two source repositories if they are not
passed in), copies `localserver/` without `devdata/`, `state.json` or `logs/`, and then
checks the result: the DLL's strings, the files the launchers name, nothing left behind,
and the server started on a spare port the way the launcher starts it, answering one
request on a fresh profile. A zip of the same folder is produced next to it.

What it is not: the older `TriadWars-Menu (1).zip` with build 48 of the menu inside. The DLL
here is built from the current sources, so it carries this repository's work; everything
else - the server, the launchers, the guide - is the same, with the Python check in
`Play-TriadWars.bat` and `data/outfits.json`, which is what lets `Change-Look.bat` work
without the analysis dump. Unlocking is the menu's `Unlock all content`, or
`python LocalServer\tools\unlock.py on` if you would rather not use the menu; `off` puts
the story ladder back ([detail](UNLOCK.md#turning-it-on-and-off-without-the-menu)).

## Source work in this repository

The menu's DLL is built from the [TW_FreeCamera](https://github.com/TheSubsonicTouch/TW_FreeCamera)
sources. That repository is not vendored here (it is 4 MB of DLLs and archives); the
modules that are being developed for the menu are, as source, with their tests.

### [`camera/`](camera/README.md) - Attach to the player

A new camera mode for the debug menu: **CAMERA > Attach to the player** (`A` while flying).
The free camera stops flying and rides on the player - their eye, their look, their frame -
and turns with their look input. It is not the follow: there is no offset to keep and
nothing is integrated, so it cannot lag or drift.

* `camera/src/` - the camera module, extended (`fc_attach`, `fc_attached`, `fc_attach_pose`,
  the menu/camera bus, the accessor answer)
* `camera/patch/` - the menu row, its switch, and the patch that puts both into the menu
* `camera/docs/` - how to apply it, and the documentation section for the next build
* `camera/tools/` - the tests, and a script that assembles TW_FreeCamera + TestingSkybox,
  applies the feature, and builds and checks `dinput8.dll` with zig

```sh
python3 camera/tools/run_tests.py        # 300 camera, 38 menu, 24 path and 16 unlock checks
ZIG=/path/to/zig camera/tools/build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox
```

### [`localserver/`](localserver/README.md) - Unlock all content

`UNLOCK > Unlock all content` used to fill the profile from the game's extracted object
database, a file the server does not ship - so on a fresh install it failed and the game
stayed on the tutorial's first job. The press now writes the flag (`UnlockBag.All`, an empty
job board, a joined event) and the server fills the profile from the catalogues it ships:
145 enforcer upgrades, 137 favour cards, all 130 weapons, 247 vehicles, 835 wardrobe pieces,
level 50, the money to spend it with, the turf built out, the seven rivals built and always
raidable, all 116 jobs, and every contact handing over a real card.

```sh
cd localserver/tools
python test_unlock.py test_endpoints.py test_shops.py test_raids.py   # no server needed
python smoke_test.py --port 8443                                      # against a live one
```

The two repositories the menu is built from are
[TheSubsonicTouch/TW_FreeCamera](https://github.com/TheSubsonicTouch/TW_FreeCamera) and
[TheSubsonicTouch/TestingSkybox](https://github.com/TheSubsonicTouch/TestingSkybox). They
are not vendored here; `build_dll.sh` takes local checkouts of both.
