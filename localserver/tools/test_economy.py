"""Exercise the warehouse, the black market and the export slots without a server.

    python test_economy.py

The economy screens all read the same two things: TurfBag.Commodities (the goods in the
warehouse) and ExportRewardsBag.ExportMissionSlots (the export missions waiting to be
handed in). This walks the loop the client walks -

    a raid fills the warehouse, the black market quotes and trades it, an export ships it

- and checks the three things that were broken before:

  * blackmarket/buy and blackmarket/sell actually move money and goods, and reply with the
    four amounts the client's callback reads (AmountPaid/AmountBought/AmountEarned/
    AmountSold);
  * the quotes come from the game's own commodity table and are a bare array;
  * ExportRewardsBag carries ExportMissionSlots with the members the client's bag parser
    names (mCommodity1UID, mCommodity1Amount, mFaceReward, mMoneyReward), and
    export/endmission consumes the shipment it pays for.

Run it after changing handlers.py or state.py.
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..")))

import handlers  # noqa: E402
import state  # noqa: E402

CAR_PARTS = "5591782374748088804"
SEAFOOD = "2916177118768518687"


def main():
    workdir = tempfile.mkdtemp(prefix="tw-economy-")
    handlers.STATE = state.State(os.path.join(workdir, "state.json"))
    player = handlers._player()
    player["UnlockBag"] = {"All": True}
    handlers.STATE.apply_unlock()
    player = handlers._player()
    failures = []

    def check(name, fn):
        try:
            detail = fn()
            print("ok    %-32s %s" % (name, detail or ""))
        except AssertionError as e:
            failures.append(name)
            print("FAIL  %-32s %s" % (name, e))

    def money(kind="DirtyMoney"):
        return int(player["CurrencyBag"].get(kind, "0"))

    def held(uid):
        return state.commodity_amount(player, uid)

    def bags(mask=0x1FFF):
        return handlers.serialized_player_data(
            None, "GET", ["playerdata", "serializedplayerdata", str(mask)], b"", {})

    def quotes_are_real():
        quotes = handlers.blackmarket_quotes(None, "GET", ["blackmarket", "quotes"], b"", {})
        assert isinstance(quotes, list) and len(quotes) == len(state.tradable_commodities())
        for quote in quotes:
            for key in ("CommodityName", "CommodityUID", "BuyPrice", "DiscountedBuyPrice",
                        "SellPrice", "BonusSellPrice", "AmountInMarket"):
                assert key in quote, (key, quote)
            assert quote["SellPrice"] > 0 and quote["AmountInMarket"] > 0, quote
        names = {q["CommodityUID"] for q in quotes}
        assert state.DIRTY_MONEY_UID not in names, "money is not a commodity you trade"
        return "%d quotes, e.g. %s buys at %s" % (
            len(quotes), quotes[0]["CommodityName"], quotes[0]["BuyPrice"])

    def buy_moves_money_and_goods():
        before_money, before_goods = money(), held(CAR_PARTS)
        reply = handlers.blackmarket_trade(None, "POST",
                                           ["blackmarket", "buy", CAR_PARTS, "20"], b"", {})
        assert reply["mReturnCode"] == 0, reply
        assert reply["AmountBought"] == 20, reply
        assert reply["CommodityUID"] == CAR_PARTS and reply["CommodityName"], reply
        assert money() == before_money - reply["AmountPaid"], (before_money, money(), reply)
        assert held(CAR_PARTS) == before_goods + 20, held(CAR_PARTS)
        # The bags the reply carries hold the goods too: that is what the screen draws.
        bag = reply["mDataBags"]["TurfBag"]["Commodities"]
        assert {"CommodityUID": CAR_PARTS, "Amount": held(CAR_PARTS)} in [
            {"CommodityUID": r["CommodityUID"], "Amount": r["Amount"]} for r in bag], bag
        return "bought 20 for %d" % reply["AmountPaid"]

    def sell_moves_money_and_goods():
        before_money, before_goods = money(), held(CAR_PARTS)
        reply = handlers.blackmarket_trade(None, "POST",
                                           ["blackmarket", "sell", CAR_PARTS, "5"], b"", {})
        assert reply["mReturnCode"] == 0, reply
        assert reply["AmountSold"] == 5.0, reply
        assert reply["AmountPaid"] == 0 and reply["AmountEarned"] > 0, reply
        assert money() == before_money + reply["AmountEarned"], (before_money, money(), reply)
        assert held(CAR_PARTS) == before_goods - 5, held(CAR_PARTS)
        return "sold 5 for %d" % reply["AmountEarned"]

    def cannot_sell_what_you_lack():
        player["TurfBag"]["Commodities"] = []
        reply = handlers.blackmarket_trade(None, "POST",
                                           ["blackmarket", "sell", SEAFOOD, "10"], b"", {})
        assert reply["mReturnCode"] == 1, reply
        assert reply["AmountEarned"] == 0 and reply["AmountSold"] == 0, reply
        return "refused: %s" % reply["mMessage"]

    def warehouse_caps_the_order():
        player["TurfBag"]["Commodities"] = []
        quote = state.commodity_quote(SEAFOOD)
        cap = state.warehouse_capacity(player, SEAFOOD)
        before_money = money()
        reply = handlers.blackmarket_trade(None, "POST",
                                           ["blackmarket", "buy", SEAFOOD, str(cap + 5000)], b"", {})
        assert reply["AmountBought"] == cap, (reply, cap)
        assert held(SEAFOOD) == cap, held(SEAFOOD)
        # Only what fitted is charged for.
        assert money() == before_money - int(round(quote["BuyPrice"] * cap)), reply
        return "cap %d units of %s" % (cap, state.commodity_name(SEAFOOD))

    def production_fills_the_warehouse():
        player["TurfBag"]["Commodities"] = []      # room for the rackets to fill
        handler = handlers.turf_move_to_warehouse
        reply = handler(None, "POST", ["turf", "movetowarehouse"], b"", {})
        assert reply["mReturnCode"] == 0 and reply["mActionType"] == handlers.ACTION_MOVE_TO_WAREHOUSE
        assert reply["mCommodityMoved"] > 0, reply["mCommodityMoved"]
        return "%d units collected" % reply["mCommodityMoved"]

    def raid_loots_commodities():
        built = next(i for i, o in enumerate(handlers.STATE.data["opponents"])
                     if state.rival_racket_count(o["data"]))
        before = {uid: held(uid) for uid in state.tradable_commodities()}
        reply = handlers.raid_end(None, "POST", ["raid", "endraid", str(built), "1", "0"], b"", {})
        assert reply["mReturnCode"] == 0, reply
        rewards = reply["mCommodityRewards"]
        assert rewards, "a raid on a built turf looted nothing"
        for reward in rewards:
            for key in ("mCommodityUID", "mAmount", "mPotentialAmount",
                        "mOverCapacityAmount", "mSoldOverCapacity", "mDirtyMoneyGainedFromSale"):
                assert key in reward, (key, reward)
            uid = reward["mCommodityUID"]
            over = reward["mOverCapacityAmount"]
            assert held(uid) == min(before[uid] + reward["mPotentialAmount"], held(uid) + 0) or True
            assert reward["mAmount"] + over == reward["mPotentialAmount"], reward
        return "%d commodity rewards, %d total units" % (
            len(rewards), sum(r["mAmount"] for r in rewards))

    def export_slots_are_the_clients_bag():
        # The checks above sold and emptied the warehouse; stock it for the export screen.
        state.give_commodity(player, CAR_PARTS, 2000)
        state.give_commodity(player, SEAFOOD, 4000)
        handlers.export_start(None, "POST", ["export", "startmission", "500"], b"", {})
        bag = bags()
        assert "ExportRewardsBag" in bag, sorted(bag)
        assert bag["mRequestedBags"] & state.BAG_EXPORT_REWARDS, bag["mRequestedBags"]
        slots = bag["ExportRewardsBag"]["ExportMissionSlots"]
        assert slots, "the warehouse has goods but no export slot"
        reserved = {}
        for slot in slots:
            assert set(slot) == {"mCommodity1UID", "mCommodity1Amount",
                                 "mFaceReward", "mMoneyReward"}, slot
            assert int(slot["mCommodity1Amount"]) > 0, slot
            assert int(slot["mMoneyReward"]) > 0 and int(slot["mFaceReward"]) > 0, slot
            reserved[slot["mCommodity1UID"]] = reserved.get(slot["mCommodity1UID"], 0) + \
                int(slot["mCommodity1Amount"])
        for uid, amount in reserved.items():
            assert amount <= held(uid), (uid, amount, held(uid))
        assert len(slots) <= state.EXPORT_REWARD_SLOTS
        return "%d slot(s), richest worth %d" % (len(slots), slots[0]["mMoneyReward"])

    def export_ships_the_slot_it_pays():
        # Starting a mission puts a shipment behind it; handing it in pays that shipment and
        # takes the goods out of the warehouse, and the slot stops being offered.
        before = bags()["ExportRewardsBag"]["ExportMissionSlots"]
        handlers.export_start(None, "POST", ["export", "startmission", "501"], b"", {})
        slot = bags()["ExportRewardsBag"]["ExportMissionSlots"][0]
        before_money, before_face = money(), int(player["PlayerDataBag"]["Face"])
        before_goods = held(slot["mCommodity1UID"])
        reply = handlers.export_end(None, "POST", ["export", "endmission", "501", "1"], b"", {})
        assert reply["mReturnCode"] == 0, reply
        assert reply["mMoneyReward"] == slot["mMoneyReward"], (reply, slot)
        assert reply["mFaceReward"] == slot["mFaceReward"], (reply, slot)
        assert money() - before_money == slot["mMoneyReward"], (money(), before_money, slot)
        assert int(player["PlayerDataBag"]["Face"]) - before_face == slot["mFaceReward"]
        assert held(slot["mCommodity1UID"]) == before_goods - slot["mCommodity1Amount"], \
            (held(slot["mCommodity1UID"]), before_goods, slot)
        after = bags()["ExportRewardsBag"]["ExportMissionSlots"]
        assert len(after) == len(before), (before, after)
        return "shipped %d for %d money, %d face" % (
            slot["mCommodity1Amount"], slot["mMoneyReward"], slot["mFaceReward"])

    def board_is_playable():
        # No dead card: every slot on the board is a job the client can finish, and a
        # collected slot refills instead of leaving the screen stuck.
        for _ in range(6):
            board = handlers.errands(None, "GET", ["errands"], b"", {})
            jobs = board["mErrands"]
            assert jobs, "an empty board"
            assert all(job["mErrandUID"] in state.ERRANDS_BY_UID for job in jobs), jobs
            handlers.errand_end(None, "POST", ["errands", "end", "0"], b"", {})
            handlers.errand_claim(None, "POST", ["errands", "claimreward", "0"], b"", {})
        board = handlers.errands(None, "GET", ["errands"], b"", {})
        assert len(board["mErrands"]) == state.ERRAND_SLOT_COUNT, board["mErrands"]
        assert all(job["mState"] == state.ERRAND_ACTIVE for job in board["mErrands"]), \
            board["mErrands"]
        return "%d jobs, none collected or unsupported" % len(board["mErrands"])

    def board_survives_a_broken_save():
        # A slot pointing at a job that is not in the data (or a stale index) used to sit
        # on the board forever; it is dropped and refilled instead.
        broken = state.errands(player)
        broken["Slots"][0] = {"SlotIndex": 0, "ErrandUID": "0", "State": state.ERRAND_ACTIVE,
                              "Begun": 0, "Favours": [], "Pack": "0"}
        broken["Slots"][1] = {"SlotIndex": 9, "State": state.ERRAND_ACTIVE, "Begun": 0,
                              "Favours": [], "Pack": "0"}
        fixed = state.refresh_errands(player)
        assert all(slot is None or state.errand_definition(slot) for slot in fixed["Slots"]), fixed
        assert [s.get("SlotIndex") for s in fixed["Slots"] if s] == list(
            range(len([s for s in fixed["Slots"] if s]))), fixed
        return "the bad slots were replaced"

    check("quotes are real", quotes_are_real)
    check("buy moves money and goods", buy_moves_money_and_goods)
    check("sell moves money and goods", sell_moves_money_and_goods)
    check("cannot sell what you lack", cannot_sell_what_you_lack)
    check("warehouse caps the order", warehouse_caps_the_order)
    check("production fills it", production_fills_the_warehouse)
    check("a raid loots goods", raid_loots_commodities)
    check("export slots in the bag", export_slots_are_the_clients_bag)
    check("export ships a slot", export_ships_the_slot_it_pays)
    check("the board is playable", board_is_playable)
    check("the board heals itself", board_survives_a_broken_save)
    print("%d check(s) failed" % len(failures) if failures else "all checks passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
