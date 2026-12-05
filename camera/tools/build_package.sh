#!/bin/sh
# Build the drag-and-drop folder: everything a clean Triad Wars directory needs, in one
# folder whose *contents* go next to TriadWars.exe.
#
#   ./camera/tools/build_package.sh [outdir]
#
# outdir defaults to ./dist/TriadWars-DragAndDrop. What goes in:
#
#   dinput8.dll                      built from the two source repositories by build_dll.sh
#                                    (this repository's camera work + the Unlock all fix)
#   LocalServer/                     this repository's localserver/ as source, without
#                                    devdata/ (19 MB of analysis data), state.json (a live
#                                    profile) or logs/ - nothing the game needs
#   model_manager.py                 the preset outfit GUI Player-Model-Changer.bat starts
#   Play-TriadWars*.bat, Change-Look.bat, Player-Model-Changer.bat,
#   Restore-Original-Config.bat      the launchers, from the shipped package
#   SETUP.txt, INSTRUCTIONS.txt      what to do, and the original guide
#
# Nothing is downloaded except the two source repositories build_dll.sh already needs, and
# TriadWars.exe is never touched. The folder is checked before the script claims success:
# the DLL's strings, the server's imports (started and stopped on a spare port), the files
# the launchers name, and no devdata/state.json/logs in the result.
set -eu

here=$(cd "$(dirname "$0")/.." && pwd)          # .../camera
repo=$(cd "$here/.." && pwd)                    # repository root
OUT=${1:-$repo/dist/TriadWars-DragAndDrop}
ZIP="$repo/TriadWars-Menu (1).zip"
PYTHON=${PYTHON:-python3}

say() { echo "== $*"; }
die() { echo "error: $*" >&2; exit 1; }

[ -f "$repo/localserver/server.py" ] || die "no localserver/ next to camera/"
[ -f "$ZIP" ] || die "no shipped package at $ZIP (it holds the launchers and the guide)"

# ---- the DLL ----------------------------------------------------------------------
# build_dll.sh wants the two source checkouts. Use what the caller points at, or clone
# them quietly into a temporary folder: they are public, and this is a build, not a play.
work=$(mktemp -d "${TMPDIR:-/tmp}/twpkg.XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM
FC=${TW_FREECAMERA:-}
TS=${TESTING_SKYBOX:-}
if [ -z "$FC" ] || [ -z "$TS" ]; then
    command -v git >/dev/null 2>&1 || die "set TW_FREECAMERA and TESTING_SKYBOX (git is not installed)"
    say "cloning the two source repositories"
    [ -n "$FC" ] || { git clone -q --depth 1 https://github.com/TheSubsonicTouch/TW_FreeCamera "$work/TW_FreeCamera" \
                      && FC="$work/TW_FreeCamera"; }
    [ -n "$TS" ] || { git clone -q --depth 1 https://github.com/TheSubsonicTouch/TestingSkybox "$work/TestingSkybox" \
                      && TS="$work/TestingSkybox"; }
fi
dll=$(sh "$here/tools/build_dll.sh" "$FC" "$TS" "$work/out" 2>&1 | tee "$work/build_dll.log" | tail -1 | sed 's/^== ok: //')
[ -f "$dll" ] || { tail -30 "$work/build_dll.log" >&2; die "build_dll.sh did not produce a DLL"; }

# ---- assemble ---------------------------------------------------------------------
say "assembling $OUT"
rm -rf "$OUT"
mkdir -p "$OUT/LocalServer/data" "$OUT/LocalServer/tools"
cp "$dll" "$OUT/dinput8.dll"

# the server, as source, without what only a development checkout has
for f in server.py handlers.py state.py schema.py useroptions.py unlock_rules.py README.md \
         cert.pem key.pem start.ps1; do
    [ -f "$repo/localserver/$f" ] || die "localserver/$f is missing"
    cp "$repo/localserver/$f" "$OUT/LocalServer/$f"
done
cp "$repo/localserver/data"/*.json "$OUT/LocalServer/data/"
for f in "$repo/localserver/tools"/*.py; do
    cp "$f" "$OUT/LocalServer/tools/$(basename "$f")"
done

# the launchers and the guide: as shipped, except Play-TriadWars.bat, which this
# repository keeps its own copy of (package/) to add the Python check the player can read
tmpzip="$work/zip"
mkdir -p "$tmpzip"
(cd "$tmpzip" && unzip -q "$ZIP")
for f in Play-TriadWars-FPS.bat Change-Look.bat Player-Model-Changer.bat \
         Restore-Original-Config.bat model_manager.py INSTRUCTIONS.txt; do
    [ -f "$tmpzip/$f" ] || die "$f is not in $ZIP"
    cp "$tmpzip/$f" "$OUT/$f"
done
cp "$repo/package/Play-TriadWars.bat" "$OUT/Play-TriadWars.bat"
grep -q 'where python' "$OUT/Play-TriadWars.bat" || die "package/Play-TriadWars.bat lost its Python check"

# ---- SETUP.txt --------------------------------------------------------------------
cat > "$OUT/SETUP.txt" <<'TXT'
TRIAD WARS - DRAG AND DROP FOLDER
=================================

Everything here goes into your Triad Wars folder, the one with TriadWars.exe in it.
Nothing in it is installed or written anywhere else.


1. INSTALL
----------
Open this folder, press Ctrl+A to select everything inside it, and drag it into the
Triad Wars folder. Drag the CONTENTS, not this folder itself.

Your game folder then has, next to TriadWars.exe:

    dinput8.dll                 the debug menu (INSERT or F1 in game)
    LocalServer\                the offline server
    Play-TriadWars.bat          start here
    Play-TriadWars-FPS.bat      optional, same but asks for an FPS cap
    Change-Look.bat             optional, pick an outfit before you play
    Player-Model-Changer.bat    optional, the same in a window
    Restore-Original-Config.bat optional, undo the config edit

You need Python 3.9 or newer, with "Add python.exe to PATH" ticked when you installed
it, and port 443 free on this PC (close Skype, IIS or any VPN that holds it).


2. PLAY
-------
Double-click Play-TriadWars.bat.

It switches UserOptions.dat to localhost (the original is kept as UserOptions.dat.orig),
starts LocalServer minimised, and launches the game. Leave the minimised server window
open while you play; closing it closes the shop, the map and the save.

In game, INSERT or F1 opens the menu.


3. UNLOCK EVERYTHING
--------------------
Menu -> WARDROBE & UNLOCKS -> Unlock all content, once you are in the world.

That writes the flag into your profile; the server fills it from its own data on the
next request, so you get every job, raid and event, all 145 upgrades and 137 favour
cards, every weapon, vehicle and wardrobe piece, level 50, the money to spend, and your
turf built out. Nothing needs to be running for it except the server you just started.

To go back to the normal story ladder, close the game, open LocalServer\state.json in
Notepad, delete the line that starts with "UnlockBag", and save. Nothing else is undone.


4. IF SOMETHING IS WRONG
------------------------
Python was not found on PATH
    The launcher says so before it starts anything. Install Python 3.9 or newer from
    python.org and tick "Add python.exe to PATH" in the installer.

No server, game sits at the title screen
    Read the minimised server window; if there is none, the launcher stopped on the
    Python check above.

"The server did not start listening on port 443"
    Something else has port 443. Close Skype / IIS / VPN, then try again.

Window opens and closes at once
    Run Play-TriadWars.bat from a Command Prompt to read the message.

Everything back to stock
    Double-click Restore-Original-Config.bat, then delete dinput8.dll, LocalServer\ and
    the .bat files this folder added. TriadWars.exe itself was never modified.


5. WHAT IS DIFFERENT FROM THE ORIGINAL PACKAGE
----------------------------------------------
dinput8.dll here is built from the current sources and carries this repository's fixes;
LocalServer\ is the same server as source, with the data files the new Unlock all content
needs. Play-TriadWars.bat checks for Python before it starts anything, so a missing Python
is a message you can read instead of a window that closes. The devdata\ analysis dump,
your state.json and the server's logs are not part of this folder - none of them is needed
to play. See LocalServer\README.md for the detail.
TXT

# ---- check ------------------------------------------------------------------------
say "checking the folder"
fail=0
for f in dinput8.dll Play-TriadWars.bat LocalServer/server.py LocalServer/handlers.py \
         LocalServer/state.py LocalServer/unlock_rules.py LocalServer/tools/unlock.py \
         LocalServer/data/outfits.json \
         LocalServer/data/weapons.json LocalServer/data/enforcer_upgrades.json \
         SETUP.txt; do
    [ -f "$OUT/$f" ] || { echo "   MISSING: $f" >&2; fail=1; }
done
for unwanted in LocalServer/devdata LocalServer/state.json LocalServer/logs \
                LocalServer/__pycache__; do
    [ -e "$OUT/$unwanted" ] && { echo "   SHOULD NOT BE THERE: $unwanted" >&2; fail=1; }
done
if command -v strings >/dev/null 2>&1; then
    for want in "UnlockBag" "the server fills the profile"; do
        strings -a "$OUT/dinput8.dll" | grep -qF "$want" || { echo "   DLL lacks: $want" >&2; fail=1; }
    done
fi
# the server, started the way the launcher starts it, on a spare port so this check does
# not fight a real one; one request, then it is stopped again
port=$(python3 - <<'EOF'
import socket
s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()
EOF
)
( cd "$OUT/LocalServer" && exec "$PYTHON" server.py --port "$port" >"$work/srv.log" 2>&1 ) &
srv=$!
ok=0
for _ in $(seq 1 40); do
    sleep 0.25
    if "$PYTHON" - "$port" <<'EOF' >/dev/null 2>&1
import socket, ssl, sys
port = int(sys.argv[1])
ctx = ssl._create_unverified_context()
with socket.create_connection(("127.0.0.1", port), timeout=1) as raw:
    with ctx.wrap_socket(raw) as s:
        s.sendall(b"GET /game/api/v1/serializedplayerdata HTTP/1.1\r\nHost: localhost\r\n\r\n")
        s.recv(64)
EOF
    then ok=1; break; fi
done
kill "$srv" 2>/dev/null || true
wait "$srv" 2>/dev/null || true
if [ "$ok" = 1 ]; then
    echo "   the server answers on a fresh profile"
    # what the check start left behind: the profile it made, its log, its bytecode
    rm -f "$OUT/LocalServer/state.json" "$OUT/LocalServer/state.json.tmp"
    rm -rf "$OUT/LocalServer/logs" "$OUT/LocalServer/__pycache__"
else
    echo "   the server did not answer; its log:" >&2
    tail -20 "$work/srv.log" >&2 || true
    fail=1
fi

size=$(du -sh "$OUT" | cut -f1)
echo
echo "   $OUT  ($size)"
ls -1 "$OUT"
[ "$fail" = 0 ] || die "the folder was built but the checks above failed"
say "ok - drag the CONTENTS of $OUT into your Triad Wars folder"
