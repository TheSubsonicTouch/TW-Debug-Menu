#!/bin/sh
# Build the drag-and-drop folder: everything a clean Triad Wars directory needs, in one
# folder whose *contents* go next to TriadWars.exe.
#
#   ./camera/tools/build_package.sh [outdir]
#
# outdir defaults to ./release/TriadWars-DragAndDrop, next to the two zips it writes. What
# goes in:
#
#   dinput8.dll                      built from the two source repositories by build_dll.sh
#                                    (this repository's camera work + the Unlock all fix)
#   LocalServer/                     this repository's localserver/ as source, without
#                                    devdata/ (19 MB of analysis data), state.json (a live
#                                    profile) or logs/ - nothing the game needs
#   python/                          a whole CPython 3.13 for Windows, the embeddable build,
#                                    so the player installs nothing: the launchers use it
#   Play-TriadWars*.bat, Change-Look.bat, Player-Model-Changer.bat,
#   Restore-Original-Config.bat      the launchers, adapted for the bundled python/
#   SETUP.txt, INSTRUCTIONS.txt      what to do, and the original guide
#
# Nothing to install: the one requirement the package had - Python 3.9+ on PATH - is met by
# the copy in python/. Downloaded: the two source repositories build_dll.sh needs, and the
# 20 MB embeddable Python from PyPI (python-embed, which repackages python.org's own zip).
# TriadWars.exe is never touched. The folder is checked before the script claims success:
# the DLL's strings, the server's imports (started and stopped on a spare port), the files
# the launchers name, and no devdata/state.json/logs in the result.
set -eu

here=$(cd "$(dirname "$0")/.." && pwd)          # .../camera
repo=$(cd "$here/.." && pwd)                    # repository root
OUT=${1:-$repo/release/TriadWars-DragAndDrop}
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

# ---- the bundled Python -----------------------------------------------------------
# The server is python; every launcher needs an interpreter on PATH. Shipping one removes
# the only step a player could get wrong: python.org's embeddable zip is unpacked inside the
# folder and used by path (..\python\python.exe). It is fetched through PyPI because that
# is the one host this build can rely on; the archive is python.org's own, unmodified.
say "fetching the bundled Python"
"$PYTHON" - "$work/python" "${TWP_SDIST_CACHE:-}" <<'EOF'
import json, os, shutil, sys, tarfile, urllib.request, zipfile

dest, cache = sys.argv[1], (sys.argv[2] or "")
sdist = os.path.join(cache, "python_embed-3.13.0.tar.gz") if cache else ""
if not sdist or not os.path.isfile(sdist):
    meta = json.load(urllib.request.urlopen("https://pypi.org/pypi/python-embed/3.13.0/json"))
    url = meta["urls"][0]["url"]
    print("   %s" % url.rsplit("/", 1)[-1])
    sdist = os.path.join(dest + ".tar.gz")
    urllib.request.urlretrieve(url, sdist)
    if cache:
        os.makedirs(cache, exist_ok=True)
        shutil.copyfile(sdist, os.path.join(cache, "python_embed-3.13.0.tar.gz"))
else:
    print("   python_embed-3.13.0.tar.gz (cached)")
os.makedirs(dest, exist_ok=True)
with tarfile.open(sdist, "r:gz") as archive:
    inner = [m for m in archive.getmembers() if m.name.endswith("python_embed/data.zip")]
    if not inner:
        sys.exit("python-embed: no data.zip in %s" % sdist)
    data = os.path.join(dest, "data.zip")
    with archive.extractfile(inner[0]) as src, open(data, "wb") as out:
        out.write(src.read())
with zipfile.ZipFile(data) as archive:
    archive.extractall(dest)
os.remove(data)
print("   %s" % ", ".join(sorted(os.listdir(os.path.join(dest, "cp313")))[:4]))
EOF
PYBIN="$work/python/cp313"
[ -f "$PYBIN/python.exe" ] || die "the bundled Python did not unpack (no python.exe)"
# The embeddable _pth hides the standard library from the search path; put it back, or
# import http.server fails. site stays off: nothing is installed into it.
cat > "$PYBIN/python313._pth" <<'PTH'
python313.zip
.
PTH
[ -f "$PYBIN/python313.zip" ] || die "the bundled Python has no standard library (python313.zip)"

# ---- assemble ---------------------------------------------------------------------
say "assembling $OUT"
rm -rf "$OUT"
mkdir -p "$OUT/LocalServer/data" "$OUT/LocalServer/tools" "$OUT/python"
cp "$dll" "$OUT/dinput8.dll"
cp -R "$PYBIN/." "$OUT/python/"
[ -f "$OUT/python/python.exe" ] || die "the folder's python/ has no python.exe"
# the extracted archive comes without the executable bit; a zip made from this should have it
chmod +x "$OUT"/python/*.exe 2>/dev/null || true

# the server, as source, without what only a development checkout has
for f in server.py handlers.py state.py schema.py useroptions.py unlock_rules.py \
         session.py sessionpeer.py README.md cert.pem key.pem start.ps1; do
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
for f in Play-TriadWars-FPS.bat Change-Look.bat Restore-Original-Config.bat INSTRUCTIONS.txt; do
    [ -f "$tmpzip/$f" ] || die "$f is not in $ZIP"
    cp "$tmpzip/$f" "$OUT/$f"
done
# The launchers that call python. The shipped copies look for one on PATH; these use the
# bundle. Player-Model-Changer.bat is different in kind: the shipped one starts
# model_manager.py, a Tk GUI, and Tk is not in the embeddable Python (another 13 MB and 1100
# files). The picker it offered is a numbered console menu, which is what it starts now.
for f in Change-Look.bat Restore-Original-Config.bat Player-Model-Changer.bat; do
    cp "$repo/package/$f" "$OUT/$f"
done
cp "$repo/package/Play-TriadWars.bat" "$OUT/Play-TriadWars.bat"
# the session launcher sits with the others, next to TriadWars.exe: it has to run from the
# game folder, because that is where UserOptions.dat and LocalServer/ are.
cp "$repo/localserver/Multiplayer-Session.bat" "$OUT/Multiplayer-Session.bat"
grep -q 'python.exe' "$OUT/Play-TriadWars.bat" || die "package/Play-TriadWars.bat does not use the bundled python"

# ---- SETUP.txt --------------------------------------------------------------------
cat > "$OUT/SETUP.txt" <<'TXT'
TRIAD WARS - DRAG AND DROP FOLDER
=================================

Everything here goes into your Triad Wars folder, the one with TriadWars.exe in it.
There is nothing to install, and nothing else to download.


1. INSTALL - ONE STEP
---------------------
Put these files next to TriadWars.exe. Three ways, all fine:

  Drag the zip    Drag TriadWars-Drag-and-Drop.zip onto your Triad Wars folder, or open it
                  and drag everything inside it out. Either way the files must land beside
                  TriadWars.exe, not in a subfolder.

  Extract the zip Right-click the .zip, "Extract All...", and point it straight at your
                  Triad Wars folder (the one with TriadWars.exe in it). Say yes when it
                  asks to merge.

  From the folder Open the unzipped folder - the one with Play-TriadWars.bat in it - press
                  Ctrl+A to select everything inside it, and drag it into your Triad Wars
                  folder. Drag the CONTENTS, not the folder itself.

A useful check: after the copy, Play-TriadWars.bat is in the same window as TriadWars.exe.
If it is in a folder instead, drag its contents up one level and delete the empty folder.

Your game folder then has, next to TriadWars.exe:

    dinput8.dll                 the debug menu (INSERT or F1 in game)
    LocalServer\                the offline server
    python\                     the Python the server runs - leave it alone
    Play-TriadWars.bat          start here
    Play-TriadWars-FPS.bat      optional, same but asks for an FPS cap
    Multiplayer-Session.bat     optional, host or join a session on your network
    Change-Look.bat             optional, pick an outfit before you play
    Player-Model-Changer.bat    optional, the same picker
    Restore-Original-Config.bat optional, undo the config edit

You do not need Python installed. The server runs on the copy in python\, wherever you
put the game folder. The only thing to check is port 443: close Skype, IIS or any VPN
that may be holding it.


2. PLAY
-------
Double-click Play-TriadWars.bat.

It switches UserOptions.dat to localhost (the original is kept as UserOptions.dat.orig),
starts LocalServer minimised on the bundled Python, and launches the game. Leave the
minimised server window open while you play; closing it closes the shop, the map and the
save.

In game, INSERT or F1 opens the menu. The Weather page is near the top: pick Flurries,
Snow or Blizzard and it starts snowing - it keeps snowing with the menu closed, and Off
puts the game's own weather back.


3. UNLOCK EVERYTHING
--------------------
Menu -> WARDROBE & UNLOCKS -> Unlock all content, once you are in the world.

That writes the flag into your profile; the server fills it from its own data the next
time it reads the profile, so you get every job, raid and event, all 145 upgrades and 137
favour cards, every weapon, vehicle and wardrobe piece, level 50, the money to spend, and
your turf built out.

If you would rather not use the menu - or the menu is not in this build - the same switch
is a script in the folder. Close the game and the server first, then:

    python\python.exe LocalServer\tools\unlock.py on       everything, as above
    python\python.exe LocalServer\tools\unlock.py status   which way it is now
    python\python.exe LocalServer\tools\unlock.py off      back to the story ladder

"off" deletes UnlockBag from your profile and nothing else, so what you earned stays. Do
not edit state.json by hand for this: it is indented, the bag is a dozen lines, and cutting
them out by eye is how a profile stops being readable.

Close the server before you run either of those (a server that is already running keeps the
old profile in memory), then start the game again: the server fills the profile the first
time it reads it after the switch.


4. PLAY WITH A FRIEND ON YOUR NETWORK
-------------------------------------
Two players, one session. Your friend's gang shows up on your map in place of one of the
seven computer rivals, so you raid each other's real turf; the raid screen names them and
the leaderboard adds up both sides. Nobody runs a server: the machine that hosts *is* the
server, and both players must be on the same network (same WiFi or router).

  1. One of you hosts. In game, press INSERT, open the Session page and press
     "Host session". The Session row says HOST and the Session ID row shows a six-digit
     number. (Or close the game and run  Multiplayer-Session.bat host )
  2. Give the other player the Session ID - and nothing else, unless you set a password.
  3. They close the game (if it was open), then double-click
     Multiplayer-Session.bat  and run, for example:
         join 123456 192.168.1.5
     where 123456 is the ID and 192.168.1.5 is your machine's address (the host's
     launcher prints it, and the Session page shows it as "Host address").
  4. They start Play-TriadWars.bat. The Session page shows JOINED and the Players row
     lists both players. Their world map is now the host's.

Joining has to be done before the game starts because the client picks the machine to talk
to when it starts; the ID and password in the menu are what the two machines use to find
each other afterwards. "Leave session" in the menu (or Multiplayer-Session.bat stop) puts
the seven computer rivals back.

If the host sets a password, it is four digits, and the joiner adds it to the command:
    join 123456 192.168.1.5 1234

Windows will ask to allow the server through the firewall the first time; say yes, for
private networks. Nothing is forwarded and no internet connection is involved.


5. IF SOMETHING IS WRONG
------------------------
"The Python that came with this folder is missing"
    The python\ folder did not come along - usually because only the .bat files were
    dragged out of the zip. Drag everything in again.

"A friend cannot join my session"
    Both machines must be on the same network, and Windows' firewall must allow it. The
    host's address is printed by  Multiplayer-Session.bat host ; the joiner needs that
    address and the six-digit Session ID, and must run the join command from this folder.

"The server did not start listening on port 443"
    Something else has port 443. Close Skype / IIS / VPN, then try again.

Window opens and closes at once
    Run Play-TriadWars.bat from a Command Prompt to read the message.

Everything back to stock
    Double-click Restore-Original-Config.bat, then delete dinput8.dll, LocalServer\,
    python\ and the .bat files this folder added. TriadWars.exe itself was never modified.


6. WHAT IS DIFFERENT FROM THE ORIGINAL PACKAGE
----------------------------------------------
dinput8.dll here is built from the current sources and carries this repository's fixes;
LocalServer\ is the same server as source, with the data files the new Unlock all content
needs. python\ is new: it is the CPython embeddable build, so the folder needs no Python
installed. Player-Model-Changer.bat opens the numbered outfit picker instead of a Tk window,
because the embeddable Python has no Tk - it is the same choice from the same profile. The
devdata\ analysis dump, your state.json and the server's logs are not part of this folder;
none of them is needed to play. See LocalServer\README.md for the detail.
TXT

# ---- check ------------------------------------------------------------------------
say "checking the folder"
fail=0

# The one drag that goes wrong is leaving python/ out of the zip. Whether the bundled
# interpreter can run *here* is a different question: it is a Windows binary, so this build
# (Linux) can only read it. What is checked instead is what actually goes missing - that
# every module the server imports is in the bundle, either in python313.zip or as a .pyd.
"$PYTHON" - "$OUT" <<'EOF' || fail=1
import ast, json, os, sys, zipfile

out = sys.argv[1]
py = os.path.join(out, "python")
if not os.path.isfile(os.path.join(py, "python313.zip")):
    sys.exit("   python/python313.zip is missing")
with zipfile.ZipFile(os.path.join(py, "python313.zip")) as z:
    # the frozen standard library arrives compiled: argparse.pyc, http/server.pyc, ...
    stdlib = {n.split("/")[0].rsplit(".", 1)[0] for n in z.namelist()}
have = stdlib | {n[:-4] for n in os.listdir(py) if n.endswith(".pyd")}

# tools/ also holds the unpacking helpers that need capstone, pefile and minidump - packages
# a developer installs to read the game's binaries, never needed to play. They are shipped as
# source and left out of this sweep, with this list being the whole of it.
# (twre and dump are the root: the readers of a binary - cb, keys, findimm, memberwrites,
# schema_dump - import one of them. errands.py imports symhash, which needs a debugger's
# symbols; that is the data builder, not the server.)
ANALYSIS_ONLY = {"dump", "twre", "schema_dump", "cb", "keys", "findimm", "memberwrites",
                 "vtable", "symhash", "qcmp", "errands", "favour_rewards", "challenges"}
local = set()
sources = []
for root in (os.path.join(out, "LocalServer"), os.path.join(out, "LocalServer", "tools")):
    for name in os.listdir(root):
        if name.endswith(".py") and name[:-3] not in ANALYSIS_ONLY:
            sources.append(os.path.join(root, name))
            local.add(name[:-3])
have |= local

wanted = set()
for path in sources:
    with open(path, encoding="utf-8", errors="replace") as f:
        tree = ast.parse(f.read(), path)
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            wanted.update(a.name.split(".")[0] for a in node.names)
        elif isinstance(node, ast.ImportFrom) and node.module and node.level == 0:
            wanted.add(node.module.split(".")[0])
# Modules built into python313.dll rather than shipped as a file, plus the C types that
# come with them (struct and socket are partly built in, partly .pyd; both are present).
builtin = {"sys", "time", "math", "itertools", "errno", "gc", "io", "_thread", "marshal",
           "_socket", "_struct", "struct", "socket", "array", "select", "atexit", "_io",
           "binascii", "_ssl", "hashlib", "_hashlib", "zlib", "_json", "json", "_random",
           "unicodedata", "_datetime", "datetime", "_signal", "fcntl", "_codecs"}
missing = sorted(wanted - have - builtin)
if missing:
    print("   the bundled Python is missing: %s" % ", ".join(missing), file=sys.stderr)
    sys.exit(1)
print("   the bundled Python has all %d modules the server imports" % len(wanted))
EOF

# On a Windows host the interpreter can be run as well: the whole folder moved somewhere
# else, so the relative ..\python\python.exe path is what starts the server.
case "$(uname -s 2>/dev/null || echo unknown)" in
MINGW*|MSYS*|CYGWIN*|Windows*)
    scratch="$work/moved"
    mkdir -p "$scratch"
    cp -R "$OUT/python" "$scratch/python"
    cp -R "$OUT/LocalServer" "$scratch/LocalServer"
    port2=$("$PYTHON" - <<'EOF'
import socket
s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()
EOF
)
    ( cd "$scratch/LocalServer" && exec "$scratch/python/python.exe" server.py --port "$port2" \
        >"$work/moved.log" 2>&1 ) &
    mvpid=$!
    moved_ok=0
    for _ in $(seq 1 40); do
        sleep 0.25
        if "$PYTHON" - "$port2" <<'EOF' >/dev/null 2>&1
import socket, ssl, sys
port = int(sys.argv[1])
ctx = ssl._create_unverified_context()
with socket.create_connection(("127.0.0.1", port), timeout=1) as raw:
    with ctx.wrap_socket(raw) as s:
        s.sendall(b"GET /game/api/v1/serializedplayerdata HTTP/1.1\r\nHost: localhost\r\n\r\n")
        s.recv(64)
EOF
        then moved_ok=1; break; fi
    done
    kill "$mvpid" 2>/dev/null || true
    wait "$mvpid" 2>/dev/null || true
    rm -rf "$scratch"
    [ "$moved_ok" = 1 ] && echo "   python/ starts the server from another folder" \
        || { echo "   python/ does not start the server from another folder:" >&2
             tail -10 "$work/moved.log" >&2 || true; fail=1; }
    ;;
esac
for f in dinput8.dll Play-TriadWars.bat python/python.exe python/python313.zip \
         LocalServer/server.py LocalServer/handlers.py \
         LocalServer/state.py LocalServer/unlock_rules.py LocalServer/tools/unlock.py \
         LocalServer/data/outfits.json \
         LocalServer/data/weapons.json LocalServer/data/enforcer_upgrades.json \
         LocalServer/session.py LocalServer/sessionpeer.py Multiplayer-Session.bat \
         SETUP.txt; do
    [ -f "$OUT/$f" ] || { echo "   MISSING: $f" >&2; fail=1; }
done
# A launcher that uses %ROOT% has to set it first: Player-Model-Changer.bat shipped once
# without the line, and a .bat with an unset variable fails silently in the folder it is
# run from (the reason it was easy to miss).
for bat in "$OUT"/*.bat; do
    if grep -qi "%ROOT%" "$bat" && ! grep -qi 'set "ROOT=' "$bat"; then
        echo "   $(basename "$bat") uses %ROOT% without setting it" >&2
        fail=1
    fi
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
all=$(find "$OUT" -type f | wc -l | tr -d ' ')
echo "   $all files; python/ is the bundled interpreter, LocalServer/ the server, the rest the launchers"

# ---- the two zips -----------------------------------------------------------------
# The one to hand out has the files at its root, so "Extract All" pointed at the game folder
# is the install. The other keeps them in a folder, for dragging by hand.
if [ "${TWP_NO_ZIP:-0}" != 0 ]; then
    say "skipping the zips (TWP_NO_ZIP is set)"
else
    say "writing the zips"
    parent=$(dirname "$OUT")
    name=$(basename "$OUT")
    # zip resolves a relative output path against the directory it changes into, so the
    # zips are named absolutely here; a relative $OUT would otherwise write them inside
    # the folder being zipped.
    parent_abs=$(cd "$parent" && pwd)
    rm -f "$parent_abs/TriadWars-Menu-and-Server.zip" "$parent_abs/TriadWars-DragAndDrop.zip" \
          "$parent_abs/TriadWars-Drag-and-Drop.zip"
    # -9 for the one to hand out: the bundled python/ is already compressed, so it only saves
    # about 80 KB, and it costs a couple of seconds - worth it for the file people download.
    ( cd "$OUT" && zip -qr -X -9 "$parent_abs/TriadWars-Drag-and-Drop.zip" . ) \
        || die "could not write TriadWars-Drag-and-Drop.zip"
    ( cd "$OUT" && zip -qr -X "$parent_abs/TriadWars-Menu-and-Server.zip" . ) \
        || die "could not write TriadWars-Menu-and-Server.zip"
    ( cd "$parent" && zip -qr -X "$parent_abs/TriadWars-DragAndDrop.zip" "$name" ) \
        || die "could not write TriadWars-DragAndDrop.zip"
    # root zip: no wrapper folder, every launcher at the top level
    unzip -l "$parent_abs/TriadWars-Menu-and-Server.zip" | grep -q " Play-TriadWars.bat$" \
        || { echo "   the root zip does not have the launchers at its root" >&2; fail=1; }
    unzip -l "$parent_abs/TriadWars-Menu-and-Server.zip" | grep -q " python/python.exe$" \
        || { echo "   the root zip has no python/python.exe" >&2; fail=1; }
    # folder zip: one wrapper folder, so a drag does not scatter files
    unzip -l "$parent_abs/TriadWars-DragAndDrop.zip" | grep -q " $name/Play-TriadWars.bat$" \
        || { echo "   the folder zip is not wrapped in $name/" >&2; fail=1; }
    # the one to hand out: files at its root, the same layout as the other root zip, and the
    # exe's launcher where the game looks for it
    unzip -l "$parent_abs/TriadWars-Drag-and-Drop.zip" | grep -q " Play-TriadWars.bat$" \
        || { echo "   TriadWars-Drag-and-Drop.zip does not have the launchers at its root" >&2; fail=1; }
    unzip -l "$parent_abs/TriadWars-Drag-and-Drop.zip" | grep -q " dinput8.dll$" \
        || { echo "   TriadWars-Drag-and-Drop.zip has no dinput8.dll" >&2; fail=1; }
    unzip -l "$parent_abs/TriadWars-Drag-and-Drop.zip" | grep -q " python/python.exe$" \
        || { echo "   TriadWars-Drag-and-Drop.zip has no python/python.exe" >&2; fail=1; }
    # The copy people download lives in downloads/, in the repository, because release/ is
    # build output and a zip there is not in the checkout anyone looks at. Writing it here
    # keeps the two from drifting apart.
    repo=$(cd "$here/.." && pwd)
    if [ -d "$repo/downloads" ] || mkdir -p "$repo/downloads" 2>/dev/null; then
        cp "$parent_abs/TriadWars-Drag-and-Drop.zip" "$repo/downloads/TriadWars-Drag-and-Drop.zip" \
            && echo "   copy for download:  downloads/TriadWars-Drag-and-Drop.zip"
    fi
    if cmp -s "$parent_abs/TriadWars-Menu-and-Server.zip" "$parent_abs/TriadWars-DragAndDrop.zip"; then
        echo "   the two zips are identical - one of them is not laid out as it should be" >&2
        fail=1
    fi
    ls -lh "$parent_abs"/*.zip
fi
[ "$fail" = 0 ] || die "the folder was built but the checks above failed"
say "ok - $OUT"
echo "   zip to hand out:    $(dirname "$OUT")/TriadWars-Drag-and-Drop.zip  (extract into the game folder)"
echo "   folder to drag:     $(dirname "$OUT")/TriadWars-DragAndDrop.zip"
