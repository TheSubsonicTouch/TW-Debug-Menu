"""Build data/enforcer_upgrades.json - every enforcer upgrade, card or not.

    python upgrades.py [gamedb.json] [out.json]      (default: ../devdata/gamedb.json)

The game has 145 `UFG::EnforcerUpgrade` objects. 137 of them are reachable through a
favour card - that is what data/favour_upgrades.json holds - and 8 are not: six the
data left without even a display name ("dev leftovers"), plus "Health Regen Cap II"
and "Health Regen Cap V", which are real upgrades with real numbers and no card
anywhere in the object database.

The unlock grants the upgrades themselves (`EnforcerUpgradesBag`), not the cards, so
it can hand over all 145 and a profile then reaches the two otherwise impossible
Health Regen caps. The same file supplies the totals the profile screen prints next to
ENFORCER UPGRADES (mUnlocked / mTotal in `profile/playerdata`), which used to be
placeholders.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_SRC = os.path.join(HERE, "..", "devdata", "gamedb.json")
DEFAULT_OUT = os.path.join(HERE, "..", "data", "enforcer_upgrades.json")


def main(src=DEFAULT_SRC, out=DEFAULT_OUT):
    with open(src, encoding="utf-8") as f:
        db = json.load(f)
    with open(os.path.join(HERE, "..", "data", "favour_upgrades.json"), encoding="utf-8") as f:
        cards = json.load(f)
    with_cards = {info["upgrade"] for info in cards.values()}

    upgrades = {}
    for u in db["UFG::EnforcerUpgrade"]:
        upgrades[u["$uid"]] = {
            "name": u.get("mDisplayName", ""),
            "description": u.get("mDescription", ""),
            "rarity": u.get("mRarity", ""),
            "xpLevel": int(u.get("mXPLevelRequired") or 0),
            "icon": u.get("mUpgradeImage", ""),
            # A card exists for this upgrade (see data/favour_upgrades.json), so the
            # favour shop and the raid results can hand it out the usual way.
            "card": u["$uid"] in with_cards,
        }

    orphaned = sorted(uid for uid, v in upgrades.items() if not v["card"])
    named = [upgrades[uid] for uid in orphaned if upgrades[uid]["name"]]

    with open(out, "w", encoding="utf-8") as f:
        json.dump(upgrades, f, indent=1, sort_keys=True)
        f.write("\n")

    print("%d upgrades, %d with a favour card, %d without (%s)"
          % (len(upgrades), len(upgrades) - len(orphaned), len(orphaned),
             ", ".join(u["name"] or "<unnamed>" for u in named)))


if __name__ == "__main__":
    main(*sys.argv[1:])
