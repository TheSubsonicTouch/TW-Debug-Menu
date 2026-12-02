#!/usr/bin/env python3
"""Installer for the Unlock All + Unstuck companion (Triad Wars, Build 48).

What it does, on the game folder (the folder with TriadWars.exe):

  1. REVERTS the MissionSkip hooks on the local server (if any):
     restores LocalServer/handlers.py from its .before-mission-skip backup,
     removes the LocalServer/mission_skip.py shim and any pending
     mission_skip.request* files. Your local server goes back to the normal,
     untouched configuration - nothing in the game folder depends on it
     afterwards. (Your taught mission-skip-rule.json, if you made one, is
     left in place; delete it by hand if you don't want it.)
  2. Installs the companion proxy dinput8.dll. It chains to your Debug Menu
     (renamed to dinput8_48.dll once) and adds F8 (optional Unlock All fallback) and
     F9 (Unstuck / force-continue Enter). The stock menu is never edited.
  3. Installs LocalServer/unlock_all.py, which F8 runs against the profile.

Uninstall:  python install_unlock_all.py --game-dir . --restore
(removes the proxy, puts the Debug Menu DLL back as dinput8.dll, removes
unlock_all.py; profile data such as UnlockBag.All is left in your save).
"""
import argparse
import os
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PROXY = os.path.join(HERE, "dinput8.dll")
ENGINE = os.path.join(HERE, "unlock_all.py")
OUR_PROXY_MAX = 1_000_000        # our proxies are ~0.2 MB; the Build 48 menu is ~3.3 MB

def log(msg):
    print(msg, flush=True)

def backup(path):
    dst = path + ".before-unlockall"
    shutil.copy2(path, dst)
    return dst

def revert_mission_skip(ls):
    """Undo the MissionSkip LocalServer hooks. Returns list of reverted things."""
    done = []
    bak = os.path.join(ls, "handlers.py.before-mission-skip")
    handlers = os.path.join(ls, "handlers.py")
    if os.path.exists(bak):
        shutil.copy2(bak, handlers)
        os.remove(bak)
        done.append("handlers.py restored from the pre-MissionSkip backup (normal server restored)")
    shim = os.path.join(ls, "mission_skip.py")
    if os.path.exists(shim):
        os.remove(shim)
        done.append("LocalServer/mission_skip.py shim removed")
    for name in os.listdir(ls):
        if name.startswith("mission_skip.request"):
            os.remove(os.path.join(ls, name))
            done.append("removed pending %s" % name)
    return done

def install_chain(game_dir):
    dll = os.path.join(game_dir, "dinput8.dll")
    chained = os.path.join(game_dir, "dinput8_48.dll")
    if os.path.exists(chained):
        if os.path.exists(dll):
            bak = backup(dll)
            log("  backed up existing dinput8.dll -> %s" % os.path.basename(bak))
        shutil.copy2(PROXY, dll)
        log("  proxy installed as dinput8.dll; Debug Menu chain stays intact (dinput8_48.dll)")
        return True
    if os.path.exists(dll):
        size = os.path.getsize(dll)
        if size < OUR_PROXY_MAX:
            bak = backup(dll)
            log("  current dinput8.dll is small (%d bytes) - looks like a companion proxy; backing it up to %s" % (size, os.path.basename(bak)))
            shutil.copy2(PROXY, dll)
            log("  WARNING: no dinput8_48.dll found, so the Debug Menu is NOT present; the game will run without it")
            return False
        os.rename(dll, chained)
        shutil.copy2(PROXY, dll)
        log("  renamed the Debug Menu  -> dinput8_48.dll (untouched, just renamed)")
        log("  installed the companion proxy as dinput8.dll")
        return True
    shutil.copy2(PROXY, dll)
    log("  installed the proxy as dinput8.dll")
    log("  note: no Debug Menu DLL found in the folder - the game runs with the SYSTEM DirectInput")
    return False

def restore_chain(game_dir):
    dll = os.path.join(game_dir, "dinput8.dll")
    chained = os.path.join(game_dir, "dinput8_48.dll")
    if os.path.exists(chained):
        if os.path.exists(dll):
            bak = backup(dll)
            log("  backed up proxy dinput8.dll -> %s" % os.path.basename(bak))
        os.replace(chained, dll)
        log("  Debug Menu restored as dinput8.dll")
        return
    if os.path.exists(dll):
        size = os.path.getsize(dll)
        if size < OUR_PROXY_MAX:
            os.remove(dll)
            log("  removed the companion proxy dinput8.dll (no Debug Menu to restore)")
            return
        log("  dinput8.dll is large (%d bytes) and there is no dinput8_48.dll - refusing to delete a DLL that is probably not ours" % size)
    else:
        log("  nothing to restore (dinput8.dll absent)")

def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game-dir", default=".", help="the game folder (default: current directory)")
    ap.add_argument("--restore", action="store_true", help="uninstall the companion (see README)")
    args = ap.parse_args()

    game_dir = os.path.abspath(args.game_dir)
    exe = os.path.join(game_dir, "TriadWars.exe")
    ls = os.path.join(game_dir, "LocalServer")
    if not os.path.isdir(game_dir):
        log("!! folder not found: %s" % game_dir)
        return 2
    if not args.restore and not os.path.exists(exe):
        log("!! TriadWars.exe not found in %s - is this the game folder? (pass --game-dir)" % game_dir)
        return 2
    if not os.path.isfile(PROXY):
        log("!! companion proxy dinput8.dll missing from the pack (%s) - rebuild it first" % PROXY)
        return 2

    if args.restore:
        log("Restoring the normal setup in %s" % game_dir)
        if os.path.isdir(ls):
            for msg in revert_mission_skip(ls):
                log("  %s" % msg)
        restore_chain(game_dir)
        engine = os.path.join(ls, "unlock_all.py")
        if os.path.exists(engine):
            os.remove(engine)
            log("  removed LocalServer/unlock_all.py")
        log("Done. Your profile keeps its data (UnlockBag.All stays unless you remove it by hand).")
        return 0

    log("Installing the Unstuck + optional Unlock All companion into %s" % game_dir)
    if not os.path.isdir(ls):
        log("!! LocalServer not found at %s - this does not look like the offline game folder" % ls)
        return 2

    log("Step 1/3 - revert the MissionSkip local-server hooks (normal server):")
    reverted = revert_mission_skip(ls)
    if reverted:
        for msg in reverted:
            log("  %s" % msg)
    else:
        log("  nothing to revert - the LocalServer is already the normal one")

    log("Step 2/3 - companion proxy (F8 Unlock All, F9 Unstuck):")
    install_chain(game_dir)

    log("Step 3/3 - unlock engine:")
    shutil.copy2(ENGINE, os.path.join(ls, "unlock_all.py"))
    log("  installed LocalServer/unlock_all.py")

    log("")
    log("All done. Launch the game (Play-TriadWars.bat):")
    log("  F8  - Optional Unlock All fallback (the existing menu entry still works): fills the profile (jobs, event, all favour cards, all vehicles/clothing/upgrades, max level, Face) and the running server picks it up on the next request")
    log("  F9  - Unstuck: sends one Enter - for boards/dialogs that want 'Press Enter / Continue' but refuse to take input")
    log("Logs go to TW_MenuLog.txt next to TriadWars.exe.")
    log("To undo: python install_unlock_all.py --game-dir . --restore")
    return 0

if __name__ == "__main__":
    sys.exit(main())
