# TW-Debug-Menu

Triad Wars debug menu and mod suite.

## What is in here

| | |
| --- | --- |
| `TriadWars-Menu (1).zip` | the shipped package: the offline LocalServer, the launchers, and build 48 of the in-game debug menu (`dinput8.dll`) with its full reference under `Docs/`. `localserver/` is that server as source; `devdata/` (the analysis dump) and `state.json` (your profile) are not in git |
| `camera/` | the **Attach to the player** camera mode, its menu row, its tests, and a script that builds `dinput8.dll` from the two source repositories |
| `localserver/` | the local server the package runs, as source: `state.py`, `handlers.py`, `data/*.json`, `tools/` |
| [`UNLOCK.md`](UNLOCK.md) | **Unlock all content**: what the menu press writes, what the server fills from it, and what the player ends up with |
| [`WEATHER.md`](WEATHER.md) | **Weather**: the snow page - what the game can and cannot be asked for, the presets, and how the fall is drawn |
| [`PLAYER-SIZE.md`](PLAYER-SIZE.md) | **Player size**: big player (3x), mini player (0.4x) and any size typed by hand - the transform node it writes, the B / V / N keys, and what a running game is the only thing that can prove |
| [`package/`](package/README.md) | the one launcher this repository changes (`Play-TriadWars.bat`, with the Python check); the build script that assembles the drag-and-drop folder is `camera/tools/build_package.sh` |

## Download it

** [`downloads/TriadWars-Drag-and-Drop.zip`](downloads/TriadWars-Drag-and-Drop.zip) ** - drop it
into your Triad Wars folder (the one with `TriadWars.exe`), or right-click it and
"Extract All..." pointing at that folder. The files land beside the exe: `dinput8.dll`, the
launchers, `LocalServer\`, `python\`. Nothing to install, no Python needed.

The zip is committed here on purpose - `release/` is build output and does not travel with
the repository, which is why an earlier one was hard to find. `camera/tools/build_package.sh`
writes this copy as well as the ones in `release/`, so they cannot drift apart.

## The drag-and-drop folder

`release/TriadWars-DragAndDrop` is one folder whose **contents** go next to `TriadWars.exe`:
the debug menu DLL, the local server, **a whole CPython 3.13 for Windows inside `python\`**,
the launchers, `SETUP.txt`. Nothing has to be installed - not even Python. It is built, not
checked in (23 MB, ~2 min including the DLL):

```sh
camera/tools/build_package.sh                       # -> release/... + two zips
TW_FREECAMERA=/path/to/TW_FreeCamera TESTING_SKYBOX=/path/to/TestingSkybox \
    camera/tools/build_package.sh                   # reuse existing checkouts
ZIG=/path/to/zig camera/tools/build_package.sh      # if zig is not on PATH
```

Three zips are written beside it, in `release/`:

| Zip | For |
| --- | --- |
| `TriadWars-Drag-and-Drop.zip` | **the one to hand out**: files at the root, so drop it on the Triad Wars folder (or extract it there) and they land beside `TriadWars.exe` - one action, no subfolder |
| `TriadWars-Menu-and-Server.zip` | the same files, same layout, without the extra compression pass |
| `TriadWars-DragAndDrop.zip` | the same files inside a folder, for dragging by hand |

It runs `camera/tools/build_dll.sh` (cloning the two source repositories if they are not
passed in), fetches the embeddable Python from PyPI (`python-embed`, which repackages
python.org's own zip; `TWP_SDIST_CACHE` keeps a copy), copies `localserver/` without
`devdata/`, `state.json` or `logs/`, and then checks the result: the DLL's strings, every
module the server imports present in `python313.zip` or as a `.pyd`, nothing left behind,
and the server started on a spare port the way the launcher starts it.

What it is not: the older `TriadWars-Menu (1).zip` with build 48 of the menu inside. The DLL
here is built from the current sources, so it carries this repository's work. The launchers
are the shipped ones adapted to the bundled Python (`package/`), and `data/outfits.json` is
what lets `Change-Look.bat` work without the analysis dump. Unlocking is the menu's
`Unlock all content`, or `python\python.exe LocalServer\tools\unlock.py on`; `off` puts the
story ladder back ([detail](UNLOCK.md#turning-it-on-and-off-without-the-menu)).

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
python3 camera/tools/run_tests.py        # 300 camera, 38 menu, 24 path, 73 weather, 93 size, 16 unlock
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
