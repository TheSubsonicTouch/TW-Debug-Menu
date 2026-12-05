"""The display names of the game's outfits, for the lookbook to print.

    python outfits.py [devdata/gamedb.json]

Writes `data/outfits.json`:

    {"outfits": {"13160186718612611233": "...", "1830394833577068751": "Agent 47", ...}}

Why a file: the names live in the game's own database (`UFG::StoreOutfit.mDisplayName`),
which the server ships without - `devdata/` is the analysis dump, 15 MB, not part of the
package. `tools/playermodel.py` prints those names in `list`, `menu` and `show`, and it
used to read the dump for them, so on a fresh install (no devdata) `Change-Look.bat`
stopped with FileNotFoundError. The 29 names are game data, not analysis, so they are
generated here once and shipped with the rest of `data/`.

The outfit UIDs themselves are already in `data/store_items.json` (store
13160186718612611233, the outfit store); this file only adds the names.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DB_PATH = os.path.normpath(os.path.join(HERE, "..", "devdata", "gamedb.json"))
OUT_PATH = os.path.normpath(os.path.join(HERE, "..", "data", "outfits.json"))


def build(db):
    outfits = {}
    for record in db.get("UFG::StoreOutfit") or []:
        uid = record.get("$uid")
        if uid:
            outfits[str(uid)] = record.get("mDisplayName") or ""
    return {"outfits": dict(sorted(outfits.items(), key=lambda kv: kv[1].lower()))}


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else DB_PATH
    if not os.path.isfile(path):
        sys.exit("no game database at %s (pass the path to gamedb.json)" % path)
    with open(path, encoding="utf-8") as f:
        db = json.load(f)
    data = build(db)
    if not data["outfits"]:
        sys.exit("%s has no UFG::StoreOutfit" % path)
    with open(OUT_PATH, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=1, ensure_ascii=False)
        f.write("\n")
    print("%d outfits -> %s" % (len(data["outfits"]), os.path.relpath(OUT_PATH)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
