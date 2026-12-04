# Putting "Attach to the player" into the menu build

The debug menu that ships as `dinput8.dll` is built from the **TW_FreeCamera** repository:

```
TW_FreeCamera/
  FreeCam/menu/            the debug menu sources (this is the DLL)
    freecam_game.cpp/.h    the free camera, as a module of the menu
    menu_core.cpp/.h       the menu model (rows, keys, status line)
    patched/               the copies build_menu.sh uses for the menu's own files
    build_menu.sh          builds dist/dinput8.dll with zig
  FreeCam/src/             the portable camera core (freecam.c/.h, tests)
```

This directory holds the whole feature: the extended camera module, the menu row, the
tests, and the patch that puts them into such a checkout.

## Zero commands, if you want the DLL

```sh
ZIG=/path/to/zig ./camera/tools/build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox
```

assembles both repositories, applies everything below, builds `dinput8.dll` and checks it
(see [README "Building the DLL"](../README.md#building-the-dll)). The rest of this page is
what that script does, for when you would rather do it by hand or debug one step.

## One command

```sh
python3 camera/patch/apply_menu_patch.py /path/to/TW_FreeCamera            # apply
python3 camera/patch/apply_menu_patch.py /path/to/TW_FreeCamera --dry-run  # show only
```

What it does, in order:

| | target | what |
|---|---|---|
| copy | `FreeCam/src/freecam.h` `.c` | `fc_attach`, `fc_attached`, `fc_attach_pose` |
| copy | `FreeCam/src/freecam_glue.cpp` | the core as C++, for the host tests |
| copy | `FreeCam/src/test_freecam.c` | the attached-pose and bus tests (300 checks) |
| copy | `FreeCam/menu/freecam_bus.h` `.cpp` | **new**: the menu -> camera hand-over |
| copy | `FreeCam/menu/freecam_attach_menu.h` `.cpp` | **new**: the row and its switch |
| copy | `FreeCam/menu/freecam_attach_menu_core.cpp` | **new**: `AddAttachRow` / `SyncAttachRow` |
| patch | `FreeCam/menu/freecam_game.h` | the menu-facing calls (`FreeCamSetAttached`, ...) |
| patch | `FreeCam/menu/freecam_game.cpp` | the `A` key, the bus, the eye, the accessor |
| edit | `FreeCam/menu/patched/menu_core.h` | `Menu::findItem` |
| edit | `FreeCam/menu/patched/menu_core.cpp` | `#include "freecam_attach_menu.h"`, and `AddAttachRow(menu)` after "Free Camera" |
| edit | `FreeCam/menu/patched/win_menu.cpp` | `#include "freecam_attach_menu.h"`, and `tw::menu::SyncAttachRow(g_menu)` at the top of `renderFrame` |

Every patch is context-checked against the published sources before anything is written;
every edit is a single-line anchor and a single insertion, so the menu's own source can be
diffed and read by eye. The script is a no-op the second time it is run, and says so.

## Then the two lists build_menu.sh keeps

`build_menu.sh` has two explicit lists, and the new files have to be in both. The script
above adds them; by hand they are:

```sh
# 1. the files copied into build/src before compiling
cp freecam_game.h freecam_game.cpp input_block.h input_block.cpp \
   freecam_bus.h freecam_bus.cpp freecam_attach_menu.h \
   freecam_attach_menu.cpp freecam_attach_menu_core.cpp "$OUT/src/"

# 2. the compile list
for f in src/dinput8_proxy.cpp src/win_menu.cpp src/menu_core.cpp src/log.cpp \
         src/game_hooks.cpp src/asset_names.cpp src/spawn_guard_stub.cpp \
         src/freecam_game.cpp src/input_block.cpp \
         src/freecam_bus.cpp src/freecam_attach_menu.cpp src/freecam_attach_menu_core.cpp \
         src/imgui.cpp ...
```

`freecam_bus.cpp` is the C file's code built as C++ (the two are kept identical below their
header comment), so it goes through the same `c++` loop as the rest and nothing needs a C
line of its own. `-I. -Iwin -Isrc` already find the new headers.

## Checking it before the game

```sh
# the two unit-test binaries, anywhere with a C and a C++ compiler
python3 camera/tools/run_tests.py

# the row is built by the menu's real buildDebugMenu - this prints the row list
cd /path/to/TW_FreeCamera/FreeCam/menu
g++ -std=c++17 -I. -Ipatched -DTWMENU_TEST -o /tmp/rowcheck -x c++ - \
    patched/menu_core.cpp freecam_attach_menu.cpp freecam_attach_menu_core.cpp <<'EOF'
#include "menu_core.h"
#include <cstdio>
int main() {
    tw::Menu m; tw::DebugHooks h;
    tw::buildDebugMenu(m, h);
    for (const auto &it : m.items()) std::printf("%-28s %s\n", it.label.c_str(),
                                                  it.toggled ? "ON" : "OFF");
    return m.findItem("Attach to the player") ? 0 : 1;
}
EOF
/tmp/rowcheck
```

The `-DTWMENU_TEST` build swaps the camera's three calls for plain variables, so this runs
with no game and no Windows. Expected:

```
Weather                      OFF
Teleport to waypoint         OFF
Free Camera                  OFF
Attach to the player         OFF
...
```

## The menu's change, in full

Three edits, and this is all of them:

```diff
--- a/FreeCam/menu/patched/menu_core.h
+++ b/FreeCam/menu/patched/menu_core.h
     const std::vector<MenuItem>& items() const { return items_; }
+
+    // The row with this label, or nullptr. Used by the attach row, whose switch is
+    // put back to what the camera says once a frame.
+    MenuItem* findItem(const std::string& label) {
+        for (MenuItem& it : items_)
+            if (it.label == label) return &it;
+        return nullptr;
+    }

--- a/FreeCam/menu/patched/menu_core.cpp
+++ b/FreeCam/menu/patched/menu_core.cpp
 #include "menu_core.h"
+
+#include "freecam_attach_menu.h"
 ...
     menu.addItem(freecam);
+
+    // Attach to the player: the camera rides on their eyes instead of flying.
+    tw::menu::AddAttachRow(menu);

--- a/FreeCam/menu/patched/win_menu.cpp
+++ b/FreeCam/menu/patched/win_menu.cpp
 void renderFrame() {
+    // The attach row shows what the camera says, not the last click: a camera that let
+    // go on its own (F10, a car, free cam switched off) puts the row back to off here.
+    tw::menu::SyncAttachRow(g_menu);
```

Nothing else in the menu changes: the "Free Camera" toggle, the keys, the status bar and
the corner hotkey display are untouched.

## What the build produces

`dist/dinput8.dll`, about 1.4 MB, exports unchanged (`DirectInput8Create`,
`DllCanGetClassObject`, ...), imports the DirectInput/D3D11 set and **not** `OpenProcess`,
`WriteProcessMemory` or `CreateRemoteThread`. `camera/patch/apply_menu_patch.py` is safe to
run twice; `build_dll.sh` builds from a scratch copy and leaves the checkouts untouched.

## After the module is rebuilt into a DLL

Follow the module's own `build_menu.sh` and packaging steps. Testing in game is described
in [`ATTACH-DOCS.md`](ATTACH-DOCS.md), including the log lines to look for and what
each one means.
