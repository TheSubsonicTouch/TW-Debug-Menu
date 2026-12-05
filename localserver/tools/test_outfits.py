"""The outfit lookbook lists an outfit the shipped data files have, or says why not.

`playermodel.py list`, `menu` and `show` print the game's own outfits by name. Those names
used to come from devdata/gamedb.json - the 15 MB analysis dump - which the package does
not ship, so Change-Look.bat stopped with FileNotFoundError on a fresh install. They come
from data/outfits.json now (tools/outfits.py).

This checks the two files against each other, and that the lookbook's pieces are real
clothing: the ones that are not in the wardrobe catalogue are the four wardrobe-only
categories (skin, tattoos, ...) the game never sells as an item, and this prints the split
so a change to either generator shows up here rather than in game.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SERVER = os.path.normpath(os.path.join(HERE, ".."))
OUTFIT_STORE = "13160186718612611233"

failures = []


def check(label, ok, detail=""):
    print("%-58s %s%s" % (label, "ok" if ok else "FAIL", "  " + str(detail) if detail else ""))
    if not ok:
        failures.append(label)


def read(name):
    with open(os.path.join(SERVER, "data", name), encoding="utf-8") as f:
        return json.load(f)


def main():
    stores = read("store_items.json")
    outfits = read("outfits.json")["outfits"]
    lookbook = read("looks.json")["looks"]

    check("data/outfits.json is not empty", len(outfits) > 0, "%d names" % len(outfits))
    catalogue = stores.get(OUTFIT_STORE) or {}
    sold = [uid for uid in catalogue.get("items") or []]
    # 14859191009836463723 is in UFG::StoreOutfit with mDisplayName "" and no store entry:
    # one record the game never shows, so an empty name there is the data, not a bug.
    unnamed = [uid for uid, name in outfits.items() if not name]
    check("only the store-less record has no name", unnamed in ([], ["14859191009836463723"]),
          unnamed)
    check("every outfit sold has a name of its own",
          all(outfits.get(uid) for uid in sold), [u for u in sold if not outfits.get(u)])
    check("the outfit store is in store_items.json", bool(sold), "%d outfits" % len(sold))
    check("every outfit sold has a name", not [u for u in sold if u not in outfits],
          [u for u in sold if u not in outfits])
    missing = [u for u in sold if u not in catalogue.get("pieces", {})]
    check("every outfit sold has its pieces", not missing, missing)

    clothing = set()
    for store in stores.values():
        if store.get("type") == "UFG::StoreClothing":
            clothing.update(store.get("items") or [])
    check("the wardrobe catalogue is in store_items.json", len(clothing) > 700,
          "%d pieces" % len(clothing))

    pieces = {p["uid"] for look in lookbook for p in look["pieces"]}
    worn = pieces & clothing
    check("the lookbook's pieces are real clothing", len(worn) >= len(pieces) - 20,
          "%d of %d in the wardrobe" % (len(worn), len(pieces)))
    check("the lookbook has its 32 looks", len(lookbook) == 32, len(lookbook))

    # The names table is what the changer prints; make sure it is the shipped file and not
    # a stale one, by asking the changer itself (it falls back to devdata when present).
    sys.path.insert(0, os.path.join(SERVER, "tools"))
    import playermodel
    playermodel._NAMES = None
    names = playermodel.names()
    check("playermodel.names() finds the outfits", names.get("1830394833577068751") == "Agent 47",
          names.get("1830394833577068751"))
    check("playermodel.names() names every outfit", not [u for u in outfits if u not in names],
          [u for u in outfits if u not in names])

    if failures:
        print("\n%d check(s) failed" % len(failures))
        return 1
    print("\nall checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
