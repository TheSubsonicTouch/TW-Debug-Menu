"""Build data/weapons.json - one ownable weapon per model the game ships.

    python weapons.py [gamedb.json] [out.json]        (default: ../devdata/gamedb.json)

`UFG::StoreWeapon` has 6,395 objects but only 130 distinct weapons: each model is
listed once per XP level it can drop at (the same "Deus-Ex Rifle" exists at level 8,
21, 32, 38, 49, ...). Giving a profile every object would put six thousand copies of
130 guns in the inventory bag, which the loadout screen then has to walk; giving it
one object per model is the same content.

Which object: the highest `mXPLevel` of that model, tie-broken by rarity, so an
unlocked profile holds the best version of each gun rather than a level-8 one. The
UID is a real `UFG::StoreWeapon` either way, and `mPropertySetName` is the model the
client spawns, so a weapon is playable whatever level it was authored at.

Weapons are not sold by any store - `UFG::Store` has no weapon type, and the client's
own rank table hands them out as loot (`mRankInfo`: "Automatic weapon loot drops and
pack loot"). The unlock therefore writes them into the inventory directly, which is
what the old menu did with all 6,395 objects.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_SRC = os.path.join(HERE, "..", "devdata", "gamedb.json")
DEFAULT_OUT = os.path.join(HERE, "..", "data", "weapons.json")

RARITY_ORDER = {"Common": 0, "Rare": 1, "VeryRare": 2, "Epic": 3}
# The client's own deck names (UFG::WeaponSlot); a loadout holds one of each.
SLOTS = ("Melee", "Firearm_1H", "Firearm_2H")


def main(src=DEFAULT_SRC, out=DEFAULT_OUT):
    with open(src, encoding="utf-8") as f:
        db = json.load(f)

    best = {}
    for weapon in db["UFG::StoreWeapon"]:
        model = (weapon.get("mDisplayName", ""), weapon.get("mSubType", ""),
                 weapon.get("mWeaponSlot", ""))
        rank = (int(weapon.get("mXPLevel") or 0),
                RARITY_ORDER.get(weapon.get("mRarity"), -1))
        if model not in best or rank > best[model][0]:
            best[model] = (rank, weapon)

    weapons = {}
    for (name, subtype, slot), (_, w) in sorted(best.items(),
                                               key=lambda kv: (kv[0][2], kv[0][0])):
        weapons[w["$uid"]] = {
            "name": name,
            "slot": slot,
            "type": subtype,
            "rarity": w.get("mRarity", ""),
            "xpLevel": int(w.get("mXPLevel") or 0),
            "propertySet": w.get("mPropertySetName", ""),
        }

    missing = [s for s in SLOTS if s not in {v["slot"] for v in weapons.values()}]
    if missing:
        raise SystemExit("no weapon model for slot(s) %s" % missing)

    with open(out, "w", encoding="utf-8") as f:
        json.dump(weapons, f, indent=1, sort_keys=True)
        f.write("\n")

    by_slot = {}
    for v in weapons.values():
        by_slot[v["slot"]] = by_slot.get(v["slot"], 0) + 1
    print("%d weapon models from %d objects: %s"
          % (len(weapons), len(db["UFG::StoreWeapon"]),
             ", ".join("%s %d" % kv for kv in sorted(by_slot.items()))))


if __name__ == "__main__":
    main(*sys.argv[1:])
