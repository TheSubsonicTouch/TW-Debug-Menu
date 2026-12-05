"""The rules behind "Unlock all content", as data rather than as code.

    python unlock_rules.py            # describe what the rules would write

The menu's Unlock all content entry fills a profile (state.json) so that a fresh install
can play the whole game: currency to spend, every upgrade and favour card, every weapon,
vehicle, wardrobe piece and outfit, the turf at its top level, and UnlockBag.All so the
server opens the whole job catalogue, the event and the rival roster.

That used to live in one C++ function with the game's UID lists hard-coded, reading
devdata/gamedb.json - a 15 MB file the server does not ship, which is why the press did
nothing on a fresh install. The rules here derive everything it writes from the files the
server *does* ship:

    data/store_items.json        every store catalogue (clothing, outfits, vehicles, packs,
                                 the Gold Store's bundles)
    data/favour_upgrades.json    the 137 upgrade cards
    data/enforcer_upgrades.json  all 145 upgrades, card or not
    data/weapons.json            one UFG::StoreWeapon per model (no shop sells weapons)
    data/unlock_rules.json       the two constants that are game data, not server data:
                                 the XP of the last level, and the upgrades with no card

The C++ side (freecam_unlock_rules.cpp) implements the same rules over the menu's JSON
tree; tests/test_unlock_rules.py checks the two against each other, and this module is what
they are checked against in Python.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def load(name, default=None):
    with open(os.path.join(HERE, "data", name), encoding="utf-8") as f:
        return json.load(f)


class Rules:
    """Everything the press writes, derived once from the server's own data files."""

    def __init__(self):
        self.stores = load("store_items.json")
        self.cards = load("favour_upgrades.json")
        self.upgrades = load("enforcer_upgrades.json")
        self.weapons = load("weapons.json")
        self.constants = load("unlock_rules.json")

        currency = self.stores
        self.clothing = sorted({uid for c in currency.values()
                                if c["type"] == "UFG::StoreClothing" for uid in c["items"]}
                               | {uid for c in currency.values()
                                  for pieces in (c.get("pieces") or {}).values()
                                  for uid in pieces})
        # What the player owns: everything a shop sells that is a possession (a health item
        # and a gold pack are not), plus the weapons no shop sells.
        self.owned = sorted({uid for c in currency.values()
                             if c["type"] not in ("UFG::VendorItem", "UFG::StoreCleanMoneyBundle")
                             for uid in c["items"]}
                            | {uid for c in currency.values()
                               for pieces in (c.get("pieces") or {}).values()
                               for uid in pieces}
                            | set(self.weapons))

    # -- what each part of the profile gets -----------------------------------------
    def wishlist(self):
        """The bags, as UID lists: what the press writes into the player's profile."""
        return {
            "EnforcerUpgradesBag": sorted(self.upgrades),        # 145, cards or not
            "FavoursBag": sorted(self.cards),                    # 137
            "InventoryBag": self.owned,                          # weapons + shop items
            "CustomizationBag": self.clothing,                   # the wardrobe list
        }

    def currency(self):
        return {"CleanMoney": "500000", "DirtyMoney": "5000000", "Gold": "1000000"}

    def levels(self):
        return {"EnforcerXP": self.constants["maxXP"],
                "racket": self.constants["maxRacketLevel"]}

    def summary(self):
        bags = self.wishlist()
        return ("%d upgrades, %d cards, %d items, %d wardrobe pieces, %d XP, rackets to %d"
                % (len(bags["EnforcerUpgradesBag"]), len(bags["FavoursBag"]),
                   len(bags["InventoryBag"]), len(bags["CustomizationBag"]),
                   self.levels()["EnforcerXP"], self.levels()["racket"]))


def main():
    rules = Rules()
    print(rules.summary())
    print("currencies:", rules.currency())
    orphans = [self_name for self_name, info in rules.upgrades.items() if not info["card"]]
    print("upgrades without a favour card: %d" % len(orphans))
    missing = set(rules.upgrades) - {info["upgrade"] for info in rules.cards.values()}
    assert not missing - set(orphans), "a card points at an upgrade the rules do not have"
    return 0


if __name__ == "__main__":
    sys.exit(main())
