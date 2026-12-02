#!/usr/bin/env python3
"""Unlock All - Triad Wars (Build 48), companion to the Debug Menu.

Writes the full "everything unlocked" state into a Triad Wars profile
(LocalServer/state.json) and asks the local server to re-read it:

  * player.UnlockBag.All = true   -> the normal local server opens the whole
    job catalogue, the event/challenge, all 137 favour cards at any level,
    rival turfs stay off cooldown, the street pays and crime scenes pile up
    (this is the flag the Debug Menu's "Unlock all content" entry writes);
  * Enforcer/Rackets/Triad to their top level, Face raised above any rank;
  * every enforcer upgrade, EVERY vehicle and EVERY clothing piece from the
    game's own gamedb.json into the bags (weapon UIDs are not dumped - the
    6395 StoreWeapon rows are mostly internal variants, not store items);
  * all favours flagged fresh.

Usage:
  python unlock_all.py [--state PATH] [--gamedb PATH] [--dry-run] [--no-touch]

Defaults: state.json next to this script (works when installed into
LocalServer\\), else ../LocalServer/state.json. A backup (state.json.before-unlock-<utc>)
is kept next to the file whenever it actually writes.
"""
import argparse
import json
import os
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
MAX_XP = 17177050            # Enforcer level 50
FACE_FLOOR = 1000000         # above any rank the client can hold
GAMEDB_DIRS = [
    os.path.join(HERE, "devdata"),                  # installed into LocalServer\\
    os.path.join(HERE, os.pardir, "LocalServer", "devdata"),
]

def find_state(explicit):
    if explicit:
        return explicit
    for cand in (os.path.join(HERE, "state.json"),
                 os.path.join(HERE, os.pardir, "LocalServer", "state.json")):
        if os.path.exists(cand):
            return cand
    return None

def find_gamedb(explicit):
    if explicit:
        return explicit
    for cand in GAMEDB_DIRS:
        path = os.path.join(cand, "gamedb.json")
        if os.path.exists(path):
            return path
    return None

def load_uids(gamedb_path, key):
    with open(gamedb_path, encoding="utf-8") as f:
        gd = json.load(f)
    out = []
    for item in gd.get(key, []):
        uid = item.get("$uid") if isinstance(item, dict) else None
        if uid is not None:
            out.append(str(uid))
    return out

def max_inventory_id(items):
    best = 0
    for item in items:
        if isinstance(item, dict):
            try:
                best = max(best, int(str(item.get("InventoryItemID", "0"))))
            except ValueError:
                pass
    return best

def unlock(state_path, gamedb_path, dry_run=False):
    with open(state_path, encoding="utf-8") as f:
        state = json.load(f)
    player = state.get("player")
    if not isinstance(player, dict):
        return 2, ["state.json has no 'player' object; is this a TriadWars profile?"]

    # read-only preflight
    uids = {}
    if gamedb_path:
        for key, label in (("UFG::EnforcerUpgrade", "upgrades"),
                            ("UFG::StoreVehicle", "vehicles"),
                            ("UFG::StoreClothing", "clothing")):
            try:
                uids[label] = load_uids(gamedb_path, key)
            except Exception as exc:
                return 2, ["gamedb.json unreadable (%s)" % exc]
    else:
        uids = {"upgrades": None, "vehicles": None, "clothing": None}

    notes = []
    # 1. UnlockBag.All - the server-side flag (jobs, event, favours, rivals, ...)
    bag = player.get("UnlockBag")
    if not isinstance(bag, dict) or bag.get("All") is not True:
        player["UnlockBag"] = {"All": True}
        notes.append("UnlockBag.All = true (whole catalogue, event, rivals, favour pool)")
    else:
        notes.append("UnlockBag.All already true")

    # 2. Top level + Face
    pdb = player.setdefault("PlayerDataBag", {})
    changed = []
    if int(pdb.get("EnforcerXP", 0) or 0) != MAX_XP:
        pdb["EnforcerXP"] = MAX_XP; changed.append("EnforcerXP -> %d (level 50)" % MAX_XP)
    if int(pdb.get("TriadLevel", 0) or 0) != 50:
        pdb["TriadLevel"] = 50; changed.append("TriadLevel -> 50")
    try:
        face = int(str(pdb.get("Face", "0")).strip() or "0")
    except ValueError:
        face = 0
    if face < FACE_FLOOR:
        pdb["Face"] = str(FACE_FLOOR); changed.append("Face -> %d" % FACE_FLOOR)
    notes.append("levels/face: " + (", ".join(changed) if changed else "already maxed"))

    # 3. Enforcer upgrades (rebuilt from the game data - idempotent)
    if uids["upgrades"] is not None:
        wanted = [{"Item1": uid, "Item2": 0} for uid in uids["upgrades"]]
        had = player.get("EnforcerUpgradesBag") or []
        if had != wanted:
            player["EnforcerUpgradesBag"] = wanted
            notes.append("EnforcerUpgradesBag rebuilt: %d upgrades" % len(wanted))
        else:
            notes.append("EnforcerUpgradesBag already holds %d upgrades" % len(wanted))
    # 4. Vehicles into InventoryBag (add missing only)
    if uids["vehicles"] is not None:
        ib = player.setdefault("InventoryBag", [])
        existing = {str(i.get("StoreItemID")) for i in ib if isinstance(i, dict)}
        account_id = next((str(i.get("AccountID")) for i in ib
                           if isinstance(i, dict) and i.get("AccountID")), "1")
        next_id = max_inventory_id(ib) + 1
        added = 0
        for uid in uids["vehicles"]:
            if uid in existing:
                continue
            ib.append({"SecondsElapsed": 0, "TotalSeconds": 0, "StoreItemID": uid,
                       "InventoryItemID": str(next_id), "AccountID": account_id})
            next_id += 1
            added += 1
        notes.append("InventoryBag: %d vehicles added (%d total)" % (added, len(ib)))
    # 5. All clothing pieces into the customization bag (union, existing kept)
    if uids["clothing"] is not None:
        cb = player.setdefault("CustomizationBag", {})
        uids_list = cb.setdefault("ClothingStoreItemUIDs", [])
        seen = {str(u) for u in uids_list}
        added = 0
        for uid in uids["clothing"]:
            if uid not in seen:
                uids_list.append(uid); seen.add(uid); added += 1
        notes.append("ClothingStoreItemUIDs: %d added (%d total)" % (added, len(uids_list)))
    # 6. Favours fresh
    favours = player.get("FavoursBag") or []
    for f in favours:
        if isinstance(f, dict):
            f["SecondsElapsed"] = 0
            f["TotalSeconds"] = 0
            f["IsNew"] = 1
    if favours:
        notes.append("FavoursBag: %d favours flagged fresh" % len(favours))
    # 7. Rackets to level 10
    turf = (player.get("TurfBag") or {}).get("Turf") or {}
    bumped = 0
    for key in ("Safehouse", "Warehouse", "Temple"):
        b = turf.get(key)
        if isinstance(b, dict) and int(b.get("RacketLevel", 0) or 0) != 10:
            b["RacketLevel"] = 10; bumped += 1
    rackets = (player.get("TurfBag") or {}).get("Rackets") or []
    for r in rackets:
        if isinstance(r, dict) and int(r.get("RacketLevel", 0) or 0) != 10:
            r["RacketLevel"] = 10; bumped += 1
    notes.append("rackets: %d set to level 10" % bumped)

    if dry_run:
        notes.append("--dry-run: nothing written")
        return 0, notes

    stamp = time.strftime("%Y%m%d-%H%M%S") + "-%03d" % (int((time.time() % 1) * 1000))
    backup = state_path + ".before-unlock-" + stamp
    shutil.copy2(state_path, backup)
    tmp = state_path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(state, f, indent=1)
    os.replace(tmp, state_path)
    notes.append("backup: %s" % backup)
    return 0, notes

def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--state", default=None, help="path to LocalServer\\state.json")
    ap.add_argument("--gamedb", default=None, help="path to LocalServer\\devdata\\gamedb.json")
    ap.add_argument("--dry-run", action="store_true", help="print the plan; write nothing")
    ap.add_argument("--no-touch", action="store_true",
                    help="do not touch handlers.py afterwards (server will re-read on restart)")
    args = ap.parse_args()

    state_path = find_state(args.state)
    if not state_path:
        print("state.json not found (looked next to this script and in ../LocalServer)")
        return 2
    gamedb_path = find_gamedb(args.gamedb)
    if not gamedb_path:
        print("gamedb.json not found - item grants will be skipped (flag/levels still apply)")

    rc, notes = unlock(state_path, gamedb_path, dry_run=args.dry_run)
    for note in notes:
        print("  " + note)
    if rc == 0 and not args.dry_run and not args.no_touch:
        handlers = os.path.join(os.path.dirname(os.path.abspath(state_path)), "handlers.py")
        if os.path.exists(handlers):
            os.utime(handlers, None)
            print("  touched %s - the running server re-reads the profile on its next request" % handlers)
    print("  target: %s" % state_path)
    return rc

if __name__ == "__main__":
    sys.exit(main())
