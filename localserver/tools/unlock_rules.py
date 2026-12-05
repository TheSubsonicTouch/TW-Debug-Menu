"""Build data/unlock_rules.json - the few game constants the menu's unlock cannot derive.

    python unlock_rules.py [gamedb.json] [out.json]     (default: ../devdata/gamedb.json)

The menu edits state.json itself (FreeCam/menu/freecam_unlock*.cpp) and reads everything
it writes from this server's own data files, which ship with it. Two things are not in any
of them, because they come from the game database the server does not ship:

  * the XP the game's ladder needs for its last level (UFG::XPDefinitions), which the old
    menu had compiled in as a table and which is what makes the press stop failing on a
    fresh install;
  * the upgrades that have no favour card (UFG::EnforcerUpgrade minus the 137 cards in
    data/favour_upgrades.json): six are unnamed leftovers, two are real Health Regen caps
    that the unlock is the only way to get.

The racket level cap is UFG::MetagameInfoWrapper's ten-entry upgrade ladder, which the
server already applies as handlers.MAX_LEVEL; it is repeated here so the menu does not have
to read two files for it.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
DEFAULT_SRC = os.path.join(ROOT, "devdata", "gamedb.json")
DEFAULT_OUT = os.path.join(ROOT, "data", "unlock_rules.json")


def main(src=DEFAULT_SRC, out=DEFAULT_OUT):
    with open(src, encoding="utf-8") as f:
        db = json.load(f)
    with open(os.path.join(ROOT, "data", "favour_upgrades.json"), encoding="utf-8") as f:
        cards = json.load(f)
    with_cards = {info["upgrade"] for info in cards.values()}

    upgrades = {u["$uid"]: u for u in db["UFG::EnforcerUpgrade"]}
    cardless = {}
    for uid, upgrade in sorted(upgrades.items(), key=lambda kv: kv[1].get("mDisplayName", "")):
        name = upgrade.get("mDisplayName", "")
        if name and uid not in with_cards:
            cardless[name] = upgrade.get("mDescription", "")

    xp = db["UFG::XPDefinitions"][0]["mAuthoredXPLevels"]
    metagame = db["UFG::MetagameInfoWrapper"][0]
    rules = {
        "note": ("What the menu's Unlock all content entry needs to know about the game that "
                 "it cannot read from the profile. Everything else it writes is derived from "
                 "LocalServer/data/*.json, which the server ships. Extracted from "
                 "devdata/gamedb.json (UFG::XPDefinitions and UFG::EnforcerUpgrade); "
                 "tools/unlock_rules.py regenerates this file."),
        "maxXP": int(xp[-1]),
        "cardlessUpgrades": cardless,
        # mRacketUpgradeCosts is indexed by the level being upgraded FROM, so ten entries
        # are ten levels (1..10) - the same cap handlers.MAX_LEVEL applies.
        "maxRacketLevel": max(1, len(metagame.get("mRacketUpgradeCosts") or [])),
    }
    with open(out, "w", encoding="utf-8") as f:
        json.dump(rules, f, indent=1, sort_keys=True)
        f.write("\n")
    print("%s: max XP %d, %d cardless upgrades (%s), rackets to %d"
          % (out, rules["maxXP"], len(cardless), ", ".join(cardless),
             rules["maxRacketLevel"]))


if __name__ == "__main__":
    main(*sys.argv[1:])
