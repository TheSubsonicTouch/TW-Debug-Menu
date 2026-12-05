"""Build the Gold Store's catalogue into data/store_items.json (see tools/store_items.py).

    python gold_store.py [gamedb.json] [store_items.json]

The Gold Store is the one store this server used to leave out: every `mPurchaseOperation`
in it is `BeginExternalPurchase`, i.e. the real shop took real money through Steam and
answered with a purchase token. There is no Steam offline, so the shop screen drew nothing
at all (16 catalogues, 17 stores).

What the items *are* is in the game data: ten `UFG::StoreCleanMoneyBundle` objects, each
with the gold it is worth (`mCleanMoney`) - 250 through 10,500, the ladders of the
original shop. The unlock's job is to make the game's content reachable, and gold is what
that store sells, not something it needs bought: the price is therefore the gold in the
bundle, so a profile spends what it has earned rather than being asked for a card.

Seven of the ten also name a `mBundleItem`: a UFG::Bundle of extra items (the "Underground
Bundle" adds an outfit, a car and a weapon) that is not exported here, so the server can
only honour the gold. They are still listed, because that is the ladder the shop showed;
what is sold is the gold. The one pack worth no gold at all ("Vanity Bundle", pure
cosmetics) is left out.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_SRC = os.path.join(HERE, "..", "devdata", "gamedb.json")
DEFAULT_OUT = os.path.join(HERE, "..", "data", "store_items.json")

GOLD_STORE = "14359634902600342516"


def main(src=DEFAULT_SRC, out=DEFAULT_OUT):
    with open(src, encoding="utf-8") as f:
        db = json.load(f)
    with open(out, encoding="utf-8") as f:
        stores = json.load(f)

    bundles = [o for o in db["UFG::StoreCleanMoneyBundle"] if (o.get("mCleanMoney") or 0) > 0]
    bundles.sort(key=lambda o: (o["mCleanMoney"], o["$uid"]))
    stores[GOLD_STORE] = {
        "name": "Gold Store",
        "type": "UFG::StoreCleanMoneyBundle",
        "items": [o["$uid"] for o in bundles],
        # what each pack is worth, for the price (see handlers._store_price)
        "gold": {o["$uid"]: int(o["mCleanMoney"]) for o in bundles},
    }

    # Written as read, with the one store added: the file is generated (tools/store_items.py),
    # and re-sorting 16 catalogues would make the diff of one store unreadable.
    with open(out, "w", encoding="utf-8") as f:
        json.dump(stores, f, indent=1)
        f.write("\n")
    print("Gold Store: %d bundles, %d..%d gold"
          % (len(bundles), bundles[0]["mCleanMoney"], bundles[-1]["mCleanMoney"]))


if __name__ == "__main__":
    main(*sys.argv[1:])
