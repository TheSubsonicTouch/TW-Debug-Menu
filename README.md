# TW-Debug-Menu

Triad Wars debug menu and mod suite.

`TriadWars-Menu (1).zip` is the shipped package: the offline LocalServer, the launchers,
and build 48 of the in-game debug menu (`dinput8.dll`) with its full reference under
`Docs/`.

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
python3 camera/tools/run_tests.py        # 300 camera, 38 menu and 24 path checks
ZIG=/path/to/zig camera/tools/build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox
```

The two repositories the menu is built from are
[TheSubsonicTouch/TW_FreeCamera](https://github.com/TheSubsonicTouch/TW_FreeCamera) and
[TheSubsonicTouch/TestingSkybox](https://github.com/TheSubsonicTouch/TestingSkybox). They
are not vendored here; `build_dll.sh` takes local checkouts of both.
