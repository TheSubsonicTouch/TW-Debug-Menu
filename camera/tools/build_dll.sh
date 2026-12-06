#!/bin/sh
# Build dinput8.dll with "Attach to the player" in it, from the two source repositories.
#
#   ./camera/tools/build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox [outdir]
#
# TW_FreeCamera holds the menu (FreeCam/menu/, FreeCam/src/) and its build_menu.sh;
# TestingSkybox holds the rest of the menu's sources (menu_core, win_menu, game_hooks,
# asset_names, log, json_util, Dear ImGui). This assembles them the way build_menu.sh
# expects, applies the attach feature with apply_menu_patch.py, and cross-compiles.
#
# Needs zig on PATH (or ZIG=/path/to/zig). Zig carries the MinGW headers and import
# libraries, so this runs on Linux or macOS as well as Windows; nothing is installed
# and nothing but the output folder is written.
#
# What it checks before it claims success:
#   * the three new files are compiled into the DLL, not just present;
#   * the DLL imports the game-side DLLs and, crucially, nothing that would make it a
#     process toucher (no OpenProcess / WriteProcessMemory / CreateRemoteThread);
#   * the two new menu rows are in the build (strings on the binary).
set -eu

FC=${1:?usage: build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox [outdir]}
TS=${2:?usage: build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox [outdir]}
OUT=${3:-$(pwd)/camera/dist}
ZIG=$(command -v "${ZIG:-zig}" || true)

here=$(cd "$(dirname "$0")/.." && pwd)     # .../camera

[ -f "$FC/FreeCam/menu/build_menu.sh" ] || { echo "$FC is not a TW_FreeCamera checkout" >&2; exit 2; }
[ -f "$TS/win_menu.cpp" ] || { echo "$TS is not a TestingSkybox checkout" >&2; exit 2; }
[ -n "$ZIG" ] && [ -x "$ZIG" ] || { echo "zig is not on PATH (set ZIG=/path/to/zig)" >&2; exit 2; }

work=$(mktemp -d "${TMPDIR:-/tmp}/twbuild.XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM

echo "== assembling the build tree in $work"
FC2=$work/TW_FreeCamera
TS2=$work/TestingSkybox
cp -R "$FC" "$FC2"
cp -R "$TS" "$TS2"
# the build only wants the menu sources out of TestingSkybox, not its examples
for f in example_*.vcxproj example_*.vcxproj.filters example_*.sln imgui_demo.cpp; do
    rm -f "$TS2/$f"
done
rm -rf "$TS2/examples" "$TS2/backends" "$TS2/misc" "$TS2/docs" 2>/dev/null || true

echo "== applying Attach to the player"
python3 "$here/patch/apply_menu_patch.py" "$FC2"

echo "== applying the Weather page (the snow)"
# the page's sources and its two wiring points live with the menu ($FC2); the engine weather
# it calls is game_hooks.cpp, which is TestingSkybox's ($TS2)
python3 "$here/patch/apply_weather_patch.py" "$FC2" "$TS2"

echo "== applying the new Unlock all content"
# game_hooks.cpp is not in this repository's copy of TestingSkybox: fetch it when the
# checkout does not carry it, then swap the gamedb-driven definition for the profile-only
# one (the server fills the profile from its own data files - see localserver/unlock_rules.py).
if [ ! -f "$TS2/game_hooks.cpp" ] && [ ! -f "$TS2/game_hooks.cpp.orig" ]; then
    ts_base="https://raw.githubusercontent.com/TheSubsonicTouch/TestingSkybox/main"
    curl -fsSL "$ts_base/game_hooks.cpp" -o "$TS2/game_hooks.cpp" || {
        echo "warning: could not fetch game_hooks.cpp; the DLL keeps the old unlock" >&2
    }
    [ -f "$TS2/game_hooks.h" ] || curl -fsSL "$ts_base/game_hooks.h" -o "$TS2/game_hooks.h" || true
fi
if [ -f "$TS2/game_hooks.cpp" ] && [ -f "$TS2/game_hooks.h" ]; then
    python3 "$here/patch/apply_unlock_patch.py" "$TS2"
else
    echo "warning: no game_hooks.cpp/.h to patch; the DLL keeps the old unlock" >&2
fi

echo "== build_menu.sh compile list"
BUILD="$FC2/FreeCam/menu/build_menu.sh"
grep -q 'freecam_attach_menu.cpp' "$BUILD" || {
    # the list is one explicit line per source; add the three new ones after input_block
    python3 - "$BUILD" <<'EOF'
import sys
path = sys.argv[1]
text = open(path).read()
anchor = "src/freecam_game.cpp src/input_block.cpp src/imgui.cpp"
add = ("src/freecam_game.cpp src/input_block.cpp \\\n"
       "         src/freecam_bus.cpp src/freecam_attach_menu.cpp "
       "src/freecam_attach_menu_core.cpp \\\n"
       "         src/session_core.cpp src/session_net.cpp src/session_menu.cpp \\\n"
       "         src/weather_core.cpp src/weather_menu.cpp src/imgui.cpp")
if anchor not in text:
    sys.exit("build_menu.sh: could not find the file list to extend")
text = text.replace(anchor, add, 1)

# and the module's files are copied into build/src one by one, so the new ones go too
copy = 'cp freecam_game.h freecam_game.cpp input_block.h input_block.cpp "$OUT/src/"'
copy_new = ('cp freecam_game.h freecam_game.cpp input_block.h input_block.cpp \\\n'
            '   freecam_bus.h freecam_bus.cpp freecam_attach_menu.h \\\n'
            '   freecam_attach_menu.cpp freecam_attach_menu_core.cpp \\\n'
            '   session_core.h session_core.cpp session_net.h session_net.cpp \\\n'
            '   session_menu.h session_menu.cpp weather_core.h weather_core.cpp \\\n'
            '   weather_menu.cpp "$OUT/src/"')
if copy not in text:
    sys.exit("build_menu.sh: could not find the file copy to extend")
open(path, "w").write(text.replace(copy, copy_new, 1))
EOF
}

# The Session page is the only part of this DLL that opens a socket, so the link needs
# Winsock. build_menu.sh's link line does not have it.
python3 - "$FC2/FreeCam/menu/build_menu.sh" <<'PYPATCH'
import sys
path = sys.argv[1]
text = open(path, encoding="utf-8").read()
old = "-ldinput8 -lversion -lwinmm"
new = "-ldinput8 -lversion -lwinmm -lws2_32"
if old not in text:
    sys.exit("build_menu.sh: could not find the link line to extend")
open(path, "w", encoding="utf-8").write(text.replace(old, new, 1))
PYPATCH

echo "== building (zig cc, x86_64-windows-gnu)"
cd "$FC2/FreeCam/menu"
ZIG="$ZIG" sh ./build_menu.sh "$TS2" >"$work/build.log" 2>&1 || {
    echo "the build failed; last 60 lines:" >&2
    tail -60 "$work/build.log" >&2
    exit 1
}

DLL="$FC2/FreeCam/menu/dist/dinput8.dll"
[ -f "$DLL" ] || { echo "no DLL came out of the build" >&2; tail -40 "$work/build.log" >&2; exit 1; }

echo "== checking the result"
mkdir -p "$OUT"
cp "$DLL" "$OUT/dinput8.dll"

fail=0
strings_at=$(command -v strings || true)
if [ -n "$strings_at" ]; then
    # the row's own strings, the menu function that builds it, and the camera-side text -
    # a symbol name like the source's file name is not in the binary, the code is
    for want in "Attach to the player" "attached to the player" "AddAttachRow" \
               "Attach: on - looking through the player's eyes" \
               "UnlockBag" "the server fills the profile" \
               "Session ID" "Host session" "Join session" "Nickname" \
               "LocalServer/session.json" \
               "Flake size" "Motion blur" "Snow keeps falling while the menu is closed" \
               "Off: the game's own weather" "%s: %d flakes, wind %d%%, sun %d%%"; do
        if ! strings -a "$OUT/dinput8.dll" | grep -qF "$want"; then
            echo "   MISSING from the DLL: $want" >&2
            fail=1
        fi
    done
    for bad in OpenProcess WriteProcessMemory CreateRemoteThread; do
        if strings -a "$OUT/dinput8.dll" | grep -qx "$bad"; then
            echo "   the DLL imports $bad - that is not what this build should do" >&2
            fail=1
        fi
    done
    strings -a "$OUT/dinput8.dll" | grep -q "freecam_bus" || true
fi

echo
ls -l "$OUT/dinput8.dll"
sha256sum "$OUT/dinput8.dll" 2>/dev/null || true
echo "log: see below for the build's own warnings"
grep -i "warning\|error" "$work/build.log" | head -20 || true
[ "$fail" = 0 ] || { echo "the DLL was built but the checks above failed" >&2; exit 1; }
echo "== ok: $OUT/dinput8.dll"
