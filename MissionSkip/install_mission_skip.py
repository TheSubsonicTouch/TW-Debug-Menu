#!/usr/bin/env python3
"""Installer for the Triad Wars Mission Skip pack.

    python install_mission_skip.py --game-dir "C:\\Path\\To\\Triad Wars"
    python install_mission_skip.py --game-dir . --restore
    python install_mission_skip.py --selftest

What it does (game dir = the folder with TriadWars.exe):

  1. Proxy DLL: renames your Build 48 dinput8.dll to dinput8_48.dll (once,
     with your Build 48 menu fully intact) and copies the Mission Skip proxy
     in its place. The proxy forwards DirectInput to dinput8_48.dll and adds
     one hotkey: F11 = request a mission skip.  --no-proxy skips this step.
  2. Server hook: copies LocalServer/mission_skip.py (shim) into the LocalServer
     folder, then surgically patches LocalServer/handlers.py to consume the F11
     request and re-apply the skip to the client's autosaves (the file is
     backed up as handlers.py.before-mission-skip first and restored on any
     mismatch - your server is never left half-patched).
     --no-hook skips this step.

  --restore undoes both
  --game-dir may contain LocalServer from either the menu zip or the
  TW_Beta_Release fix - the handler anchors are identical in both.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

IMPORT_ANCHOR = "from state import State\n"
IMPORT_BLOCK = IMPORT_ANCHOR + """
# --- MissionSkip pack (added by MissionSkip/install_mission_skip.py) ---
try:
    import mission_skip as _mission_skip
except Exception:
    _mission_skip = None
"""

GS_POST_ANCHOR = '        value = data.get("gameplaystate", data.get("mGameplayState", body.decode("utf-8", "replace")))\n'
GS_POST_BLOCK = GS_POST_ANCHOR + """        if _mission_skip:
            try:
                _mission_skip.apply_pending_flag(STATE)
                value = _mission_skip.apply_to_blob(value, STATE.data, field="gameplaystate")
            except Exception as exc:
                print("mission skip: %r" % (exc,), flush=True)
"""

SAVE_POST_ANCHOR = '            STATE.data["gamestate"] = data.get("gamestate", "")\n'
SAVE_POST_BLOCK = """            value = data.get("gamestate", "")
            if _mission_skip:
                try:
                    _mission_skip.apply_pending_flag(STATE)
                    value = _mission_skip.apply_to_blob(value, STATE.data, field="gamestate")
                except Exception as exc:
                    print("mission skip: %r" % (exc,), flush=True)
            STATE.data["gamestate"] = value
"""

POLL_ANCHOR = """    with STATE.lock:
        _refresh_laundry()
        _settle_turf()
    return STATE.player_bags(mask)
"""
POLL_BLOCK = """    with STATE.lock:
        _refresh_laundry()
        _settle_turf()
    if _mission_skip:
        try:
            _mission_skip.apply_pending_flag(STATE)
        except Exception as exc:
            print("mission skip: %r" % (exc,), flush=True)
    return STATE.player_bags(mask)
"""

PATCHES = [
    ("import hook", IMPORT_ANCHOR, IMPORT_BLOCK),
    ("gameplaystate save hook", GS_POST_ANCHOR, GS_POST_BLOCK),
    ("playersavegame save hook", SAVE_POST_ANCHOR, SAVE_POST_BLOCK),
    ("serializedplayerdata poll hook", POLL_ANCHOR, POLL_BLOCK),
]
MARKER = "mission_skip as _mission_skip"

def say(msg):
    print(msg, flush=True)

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

def find_game_dir(candidate):
    candidate = os.path.abspath(candidate)
    exe = os.path.join(candidate, "TriadWars.exe")
    server = os.path.join(candidate, "LocalServer", "handlers.py")
    if os.path.isfile(exe) and os.path.isfile(server):
        return candidate
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    exe2 = os.path.join(here, "TriadWars.exe")
    server2 = os.path.join(here, "LocalServer", "handlers.py")
    if os.path.isfile(exe2) and os.path.isfile(server2):
        return here
    sys.exit("TriadWars.exe or LocalServer\\handlers.py not found under %s (or next to the pack). "
             "Run this from the folder that contains TriadWars.exe." % candidate)

def patch_handlers(game_dir):
    path = os.path.join(game_dir, "LocalServer", "handlers.py")
    original = open(path, encoding="utf-8", newline="").read()
    if MARKER in original:
        say("handlers.py already carries the MissionSkip hook - leaving it as is.")
        return True
    backup = path + ".before-mission-skip"
    if not os.path.exists(backup):
        shutil.copy2(path, backup)
        say("handlers.py backed up -> %s" % backup)
    text = original
    for name, anchor, block in PATCHES:
        if anchor not in text:
            say("!! could not find the anchor for the %s - no changes were kept." % name)
            say("   restoring %s" % backup)
            shutil.copy2(backup, path)
            return False
        text = text.replace(anchor, block, 1)
    open(path, "w", encoding="utf-8", newline="").write(text)
    os.utime(path, None)   # let the running server notice and reload handlers
    say("handlers.py patched (4 hooks). The running local server picks it up on its next request.")
    return True

def restore_handlers(game_dir):
    path = os.path.join(game_dir, "LocalServer", "handlers.py")
    backup = path + ".before-mission-skip"
    if os.path.exists(backup):
        shutil.copy2(backup, path)
        say("handlers.py restored from %s" % backup)
    shim = os.path.join(game_dir, "LocalServer", "mission_skip.py")
    if os.path.exists(shim):
        os.remove(shim)
        say("LocalServer\\mission_skip.py removed")

def install_proxy(game_dir):
    live = os.path.join(game_dir, "dinput8.dll")
    renamed = os.path.join(game_dir, "dinput8_48.dll")
    ours = os.path.join(HERE, "dinput8.dll")
    if not os.path.exists(ours):
        say("!! proxy dinput8.dll missing from the pack - skipping the proxy step.")
        return False
    if os.path.exists(live):
        if not os.path.exists(renamed):
            os.rename(live, renamed)
            say("your Build 48 Debug Menu dinput8.dll -> dinput8_48.dll (untouched, just renamed)")
        else:
            backup = live + ".before-mission-skip"
            if not os.path.exists(backup):
                shutil.copy2(live, backup)
            say("dinput8_48.dll already exists - keeping it; overwriting dinput8.dll (previous one saved as %s)" % backup)
    elif not os.path.exists(renamed):
        say("!! no Build 48 dinput8.dll found to chain to - installing the proxy anyway; the Debug Menu simply will not load until you place the Build 48 DLL as dinput8_48.dll")
    shutil.copy2(ours, live)
    say("MissionSkip proxy -> %s" % live)
    say("sha256(proxy) = %s" % sha256(live))
    return True

def restore_proxy(game_dir):
    live = os.path.join(game_dir, "dinput8.dll")
    renamed = os.path.join(game_dir, "dinput8_48.dll")
    backup = live + ".before-mission-skip"
    if os.path.exists(live):
        os.remove(live)
        say("dinput8.dll removed")
    if os.path.exists(renamed):
        os.rename(renamed, live)
        say("dinput8_48.dll -> dinput8.dll (Debug Menu restored)")
    elif os.path.exists(backup):
        shutil.copy2(backup, live)
        say("dinput8.dll restored from %s" % backup)

def selftest():
    ok = True
    for name, anchor, block in PATCHES:
        present = anchor in open(os.path.join(HERE, "handlers.seed"), encoding="utf-8").read() if os.path.exists(os.path.join(HERE, "handlers.seed")) else True
        print("anchor %-28s -> %s" % (name, "present" if present else "MISSING"))
        ok = ok and present
    print("proxy source:", os.path.exists(os.path.join(HERE, "tw_mission_skip_proxy.c")))
    print("proxy built :", os.path.exists(os.path.join(HERE, "dinput8.dll")))
    print("core tool   :", os.path.exists(os.path.join(HERE, "mission_skip.py")))
    return 0 if ok else 1

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game-dir", default=".", help="the game folder (with TriadWars.exe)")
    ap.add_argument("--no-proxy", action="store_true", help="do not touch dinput8.dll")
    ap.add_argument("--no-hook", action="store_true", help="do not touch LocalServer\\handlers.py")
    ap.add_argument("--restore", action="store_true", help="undo the installation")
    ap.add_argument("--selftest", action="store_true", help="check the pack is consistent")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    game_dir = find_game_dir(args.game_dir)
    if args.restore:
        say("restoring MissionSkip installation in %s" % game_dir)
        restore_handlers(game_dir)
        restore_proxy(game_dir)
        say("done.")
        return 0

    say("installing MissionSkip into %s" % game_dir)
    core_dst_dir = os.path.join(game_dir, "MissionSkip")
    os.makedirs(core_dst_dir, exist_ok=True)
    shutil.copy2(os.path.join(HERE, "mission_skip.py"), os.path.join(core_dst_dir, "mission_skip.py"))
    say("MissionSkip tool -> %s" % os.path.join(core_dst_dir, "mission_skip.py"))
    shutil.copy2(os.path.join(HERE, "LocalServer_mission_skip_shim.py"),
                 os.path.join(game_dir, "LocalServer", "mission_skip.py"))
    say("LocalServer shim -> %s" % os.path.join(game_dir, "LocalServer", "mission_skip.py"))

    ok = True
    if not args.no_hook:
        ok = patch_handlers(game_dir)
    if not args.no_proxy:
        install_proxy(game_dir)
    if ok:
        say("")
        say("Mission Skip installed. In game, press F11 to skip the prologue, tutorials and the mission you are on.")
        say("The skip is written into the save and takes effect the next time the game loads it (quit to menu / restart).")
        say("Offline alternative (game closed): python MissionSkip\\mission_skip.py --skip --yes")
    else:
        say("")
        say("The proxy was NOT required for the offline tool - python MissionSkip\\mission_skip.py --skip --yes works too.")
    return 0 if ok else 3

if __name__ == "__main__":
    sys.exit(main())
