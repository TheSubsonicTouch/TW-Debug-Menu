"""Exercise the "unlock everything" flag without starting the server.

    python test_unlock.py

The menu's Unlock all content entry writes UnlockBag.All into state.json; the server
reads it through state.unlocked() and is supposed to open the whole game: every job,
every favour card, an event that stays live, and a rival roster that never greys out.
This checks both halves of that - what a locked profile still gets, and what the flag
adds - against a throw-away profile, the real handlers and the real data files.
"""
import os
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..")))

import handlers  # noqa: E402
import state  # noqa: E402


def main():
    workdir = tempfile.mkdtemp(prefix="tw-unlock-")
    handlers.STATE = state.State(os.path.join(workdir, "state.json"))
    player = handlers._player()
    failures = []

    def check(name, fn):
        try:
            detail = fn()
            print("ok    %-30s %s" % (name, detail or ""))
        except AssertionError as e:
            failures.append(name)
            print("FAIL  %-30s %s" % (name, e))

    def unlock(on=True):
        """Flip the flag the way the menu's Unlock all content entry does."""
        if on:
            player["UnlockBag"] = {"All": True}
        else:
            player.pop("UnlockBag", None)
        # The menu also empties ErrandsBag.Day so the board refills on the next read.
        player["ErrandsBag"]["Day"] = ""

    def board():
        return handlers.errands(None, "GET", ["errands"], b"", {})

    def remaining():
        return [o["mRemainingSeconds"] for o in handlers.STATE.opponents()[0]]

    def raid(index, success=1):
        return handlers.raid_end(None, "POST",
                                 ["raid", "endraid", str(index), str(success), "0"], b"", {})

    # ---- what a profile without the flag gets (the old behaviour, unchanged) ----
    def locked_board_is_the_story_ladder():
        reply = board()
        uids = [slot["mErrandUID"] for slot in reply["mErrands"]]
        assert len(uids) == state.ERRAND_SLOT_COUNT, uids
        assert uids[0] == "6002850353329125207", uids        # "Raid A Rival" starts the chain
        for uid in uids:
            assert uid not in state.ERRAND_UNSUPPORTED, state.ERRANDS_BY_UID[uid]["name"]
        # The rest of the board is the game's switched-off filler, never a levelled job.
        level = state.xp_level(player)
        for uid in uids[1:]:
            errand = state.ERRANDS_BY_UID[uid]
            assert not errand["enabled"], errand["name"]
            assert state.errand_requirement(errand, "xpLevel") <= level, errand["name"]
        return "%s, then %d filler jobs" % (state.ERRANDS_BY_UID[uids[0]]["name"], len(uids) - 1)

    def locked_favours_are_level_gated():
        errand = {"favour": {"min": "Common", "max": "Epic", "tags": []}}
        pool = state.favour_pool(errand, 1)
        assert len(pool) < len(state.FAVOUR_UPGRADES), len(pool)
        assert all(state.FAVOUR_UPGRADES[uid]["xpLevel"] <= 1 for uid in pool), pool[:5]
        assert all(not state.FAVOUR_UPGRADES[uid]["ftpe"] for uid in pool), pool[:5]
        return "%d of %d cards at level 1" % (len(pool), len(state.FAVOUR_UPGRADES))

    def locked_event_opts_out_on_rotation():
        bag = state.trials(player)
        bag.update({"Start": int(time.time()) - 8 * 86400, "End": int(time.time()) - 1,
                    "OptedIn": state.TRIAL_OPT_IN, "Index": 0, "Progress": 5})
        running, _ = state.current_challenge(player)
        assert running["OptedIn"] == state.TRIAL_OPT_OUT, running["OptedIn"]
        assert running["End"] > time.time()
        return "a new rotation clears the opt-in"

    def locked_raid_starts_a_cooldown():
        raid(1)
        left = remaining()
        assert left[1] > 0, left
        assert left[:1] + left[2:] == [0] * 6, left
        return "site 2 waits %ds" % left[1]

    # ---- the same profile with the flag the menu writes ----
    def unlocked_board_is_the_whole_catalogue():
        unlock(True)
        reply = board()
        uids = {slot["mErrandUID"] for slot in reply["mErrands"]}
        bag = state.errands(player)
        pool = state.errand_pool(player, bag)
        everything = {e["uid"] for e in state.ERRANDS}
        assert {e["uid"] for e in pool} == everything, len(pool)
        assert uids <= everything, uids
        disabled = sum(1 for e in state.ERRANDS if not e["enabled"])
        export = len(state.ERRAND_UNSUPPORTED)
        assert disabled and export, (disabled, export)
        return "%d jobs on offer (%d switched off, %d export-gated)" % (
            len(pool), disabled, export)

    def unlocked_board_cards_differ():
        # A few jobs exist twice in the game's data (one record per racket), so the wide
        # catalogue can put the same card up twice. The board keeps one per name.
        unlock(True)
        player["ErrandsBag"] = state.new_errand_bag()
        state.refresh_errands(player)
        boards = 0
        for _ in range(30):
            bag = state.errands(player)
            names = [state.errand_definition(s)["name"] for s in bag["Slots"] if s]
            assert len(names) == len(set(names)), names
            for index in range(state.ERRAND_SLOT_COUNT):
                state.change_errand(player, index)
            boards += 1
        return "%d boards, no repeated card" % boards

    def unlocked_favours_are_the_whole_catalogue():
        errand = {"favour": {"min": "Common", "max": "Epic", "tags": []}}
        pool = state.favour_pool(errand, 1, state.unlocked(player))
        assert set(pool) == set(state.FAVOUR_UPGRADES), (len(pool), len(state.FAVOUR_UPGRADES))
        high = [uid for uid in pool if state.FAVOUR_UPGRADES[uid]["xpLevel"] > 1]
        assert high, "nothing above level 1"
        return "%d cards at level 1, %d of them above it" % (len(pool), len(high))

    def unlocked_job_reward_ignores_the_level_gate():
        errand = next(e for e in state.ERRANDS
                      if (e.get("reward") or "").startswith("REWARD_FAVOUR"))
        picks = set()
        for index in range(20):
            slot = state.new_errand_slot(player, errand, None, index)
            picks.update(slot["Favours"])
        levels = [state.FAVOUR_UPGRADES[uid]["xpLevel"] for uid in picks]
        assert any(level > 1 for level in levels), levels
        return "%d different cards paid, up to level %d" % (len(picks), max(levels))

    def unlocked_event_stays_live():
        bag = state.trials(player)
        bag.update({"Start": int(time.time()) - 8 * 86400, "End": int(time.time()) - 1,
                    "OptedIn": state.TRIAL_OPT_IN, "Index": 0, "Progress": 5})
        running, challenge = state.current_challenge(player)
        assert running["OptedIn"] == state.TRIAL_OPT_IN, running["OptedIn"]
        assert running["End"] > time.time()
        assert challenge and challenge.get("name"), challenge
        reply = handlers.trial_instance(None, "GET", ["trialinstance"], b"", {})
        assert reply["mPlayerProgress"]["mOptedIn"] is True, reply["mPlayerProgress"]
        assert reply["mPlayerProgress"]["mTrial"] == challenge["name"]
        assert reply["mPlayerProgress"]["mTrialEndSeconds"] > time.time()
        return "%s, opted in, ends in %dd" % (
            challenge["name"], (running["End"] - time.time()) // 86400)

    def unlocked_raid_leaves_every_turf_open():
        before = remaining()
        assert before == [0] * 7, before
        raid(3)
        after = remaining()
        assert after == [0] * 7, after
        assert handlers.STATE.data["opponents"][3]["cooldown_until"] == 0
        return "site 4 still open after a won raid"

    def unlocked_shop_reaches_the_last_two_cards():
        # Own every card but the two the game marks FTPE-only: the next pack has to be
        # one of those two, which only happens when ftpe stops filtering.
        player["FavoursBag"] = [
            state.favour_instance(10000 + i, uid)
            for i, (uid, info) in enumerate(sorted(state.FAVOUR_UPGRADES.items()))
            if not info["ftpe"]]
        player["EnforcerUpgradesBag"] = [
            {"Item1": info["upgrade"], "Item2": None}
            for _, info in sorted(state.FAVOUR_UPGRADES.items()) if not info["ftpe"]]
        picks = handlers._award_favours(player, 2)
        assert len(picks) == 2, picks
        assert all(state.FAVOUR_UPGRADES[uid]["ftpe"] for uid in picks), \
            [state.FAVOUR_UPGRADES[uid]["name"] for uid in picks]
        return "the two FTPE cards: %s" % ", ".join(
            state.FAVOUR_UPGRADES[uid]["name"] for uid in picks)

    def locked_shop_still_skips_them():
        unlock(False)
        picks = handlers._award_favours(player, 2)
        assert picks and not any(state.FAVOUR_UPGRADES[uid]["ftpe"] for uid in picks), picks
        return "repeats a normal card instead"

    def flag_survives_a_restart():
        unlock(True)
        path = handlers.STATE.path
        handlers.STATE.save()
        reloaded = state.State(path)
        assert state.unlocked(reloaded.data["player"]), reloaded.data["player"].get("UnlockBag")
        handlers.STATE = reloaded
        nonlocal player
        player = handlers._player()
        assert state.unlocked(player)
        return "UnlockBag.All round-trips through state.json"

    # ---- what the unlock puts *in* the profile, not just what it opens ----
    # The press used to fill the bags from the game's extracted gamedb.json, which the
    # server does not ship - so on a fresh install the unlock opened the screens and left
    # the content empty. The profile is now filled from the server's own catalogues
    # (state.ensure_playable), once, on load or on the first request after the flag.
    def unlocked_profile_is_filled():
        unlock(True)
        player.update(state.new_player(1001, "Player", 1, state.TURF_LOCATIONS[0], 0, 1))
        assert handlers.STATE.apply_unlock()
        assert len(player["EnforcerUpgradesBag"]) == len(state.UPGRADES), \
            len(player["EnforcerUpgradesBag"])
        assert len(player["FavoursBag"]) == len(state.FAVOUR_UPGRADES), len(player["FavoursBag"])
        owned = {i["StoreItemID"] for i in player["InventoryBag"]}
        missing = (set(state.WEAPONS) | state.store_item_uids()) - owned
        assert not missing, sorted(missing)[:3]
        assert len(player["CustomizationBag"]["ClothingStoreItemUIDs"]) > 700
        return "%d upgrades, %d cards, %d items, %d wardrobe pieces" % (
            len(player["EnforcerUpgradesBag"]), len(player["FavoursBag"]), len(owned),
            len(player["CustomizationBag"]["ClothingStoreItemUIDs"]))

    def unlocked_levels_and_money():
        assert state.xp_level(player) == len(state.XP_LEVELS), state.xp_level(player)
        gold = int(player["CurrencyBag"]["Gold"])
        assert gold >= 1000000 and int(player["CurrencyBag"]["DirtyMoney"]) >= 1000000, \
            player["CurrencyBag"]
        turf = player["TurfBag"]
        levels = [turf["Turf"][k]["RacketLevel"] for k in ("Safehouse", "Warehouse", "Temple")]
        levels += [r["RacketLevel"] for r in turf["Rackets"]]
        assert levels and min(levels) >= state.UNLOCK_LEVEL, levels
        assert not any("_ready_at" in r for r in turf["Rackets"]), "a build is still running"
        assert len(turf["Rackets"]) == len(state.RIVAL_TURF_LOTS), len(turf["Rackets"])
        return "level %d, %s gold, %d rackets at level %d" % (
            state.xp_level(player), player["CurrencyBag"]["Gold"], len(turf["Rackets"]),
            state.UNLOCK_LEVEL)

    def unlocked_board_and_event_started():
        # The press also refilled the board and started the challenge; those were file
        # edits in the old menu, so the server does them when it fills the profile.
        board = handlers.errands(None, "GET", ["errands"], b"", {})
        assert len(board["mErrands"]) == state.ERRAND_SLOT_COUNT, board
        event = handlers.trial_instance(None, "GET", ["trialinstance"], b"", {})
        progress = event["mPlayerProgress"]
        assert progress["mOptedIn"] is True, progress
        assert progress["mTrialEndSeconds"] > time.time(), progress
        assert progress["mTrialEndSeconds"] - time.time() > 6 * 86400, progress
        return "%d cards up, %s joined" % (len(board["mErrands"]), progress["mTrial"])

    def every_upgrade_has_a_name():
        # 145 upgrades, 137 with a favour card; the 8 the shop cannot reach include the
        # two real Health Regen caps, and the unlock grants the upgrades, not the cards.
        orphans = [uid for uid, u in state.UPGRADES.items() if not u["card"]]
        named = [state.UPGRADES[uid]["name"] for uid in orphans if state.UPGRADES[uid]["name"]]
        assert named, "no upgrade without a card?"
        assert set(state.UPGRADES) >= {i["upgrade"] for i in state.FAVOUR_UPGRADES.values()}
        return "%d cardless upgrades granted too (%s)" % (len(orphans), ", ".join(named))

    def a_fresh_contact_hands_over_a_card():
        # 25 of the 32 contacts carry the game's rarity rule instead of a fixed card; the
        # rule alone left them with nothing to give (their favour tags match no upgrade).
        player["FavoursBag"] = []
        found = 0
        for uid, informant in state.INFORMANT_TYPES.items():
            reply = handlers._informant_favour(uid)
            if reply["mReturnCode"] == 0:
                found += 1
                assert reply["FavourDefinitionUID"] != "0", informant["mDisplayName"]
        assert found == len(state.INFORMANT_TYPES), found
        return "all %d contacts hand over a card" % found

    def a_contact_card_is_inside_its_band():
        order = state.RARITY_ORDER.index
        for uid, informant in state.INFORMANT_TYPES.items():
            if (informant.get("mFirstFavourType") or {}).get("$handle"):
                continue
            pool = state.informant_favour_pool(informant, 1)
            bands = [(order(r["minRarity"]), order(r["maxRarity"]))
                     for r in informant.get("mTypes") or []]
            for card in pool:
                rarity = order(state.FAVOUR_UPGRADES[card]["rarity"])
                assert any(lo <= rarity <= hi for lo, hi in bands), \
                    (informant["mDisplayName"], rarity, bands)
        return "every rule-only contact stays inside its rarity band"

    def a_restart_keeps_what_was_spent():
        # The fill happens once: a profile that has spent the money keeps the new balance.
        unlock(True)
        handlers.STATE.save()
        handlers.STATE = state.State(handlers.STATE.path)
        nonlocal player
        player = handlers._player()
        player["CurrencyBag"]["Gold"] = "7"
        handlers.STATE.save()
        handlers.STATE = state.State(handlers.STATE.path)
        player = handlers._player()
        assert player["CurrencyBag"]["Gold"] == "7", player["CurrencyBag"]
        return "gold stays where it was left"

    def a_locked_profile_is_untouched():
        # A profile with no flag is never filled, and loading it again does not start.
        handlers.STATE = state.State(handlers.STATE.path)
        nonlocal player
        player = handlers._player()
        player.pop("UnlockBag", None)
        for opponent in handlers.STATE.data["opponents"]:
            opponent["data"].pop("UnlockBag", None)
        handlers.STATE.save()
        handlers.STATE = state.State(handlers.STATE.path)
        player = handlers._player()
        again = state.State(handlers.STATE.path)            # a second load: still nothing
        assert "UnlockBag" not in again.data["player"], again.data["player"].get("UnlockBag")
        assert not state.filled(again.data["player"])
        assert len(again.data["player"]["EnforcerUpgradesBag"]) == \
            len(player["EnforcerUpgradesBag"]), "a load changed the bag"
        return "no flag, no fill"

    def the_changer_writes_the_same_flag():
        # tools/unlock.py, for a player who would rather not hand-edit state.json: `on`
        # writes what the menu press writes (the flag, an empty board, a joined event) and
        # `off` deletes the bag. Neither fills anything - that is the server's job - so a
        # profile it unlocks still goes through the same ensure_playable as the press.
        import unlock
        path = os.path.join(workdir, "changer.json")
        fresh = state.State(path)
        unlock.turn_on(fresh.data["player"])
        bag = fresh.data["player"].get("UnlockBag") or {}
        assert bag.get("All") is True, bag
        assert not state.filled(fresh.data["player"]), "unlock.py filled the profile itself"
        assert fresh.data["player"]["ErrandsBag"]["Day"] == "", "board not redrawn"
        assert state.trials(fresh.data["player"]).get("OptedIn") is True, "event not joined"
        unlock.turn_off(fresh.data["player"])
        assert "UnlockBag" not in fresh.data["player"]
        assert not state.unlocked(fresh.data["player"])
        return "on writes the flag, off deletes it"

    check("locked board is the ladder", locked_board_is_the_story_ladder)
    check("locked favours level-gated", locked_favours_are_level_gated)
    check("locked event opts out", locked_event_opts_out_on_rotation)
    check("locked raid cools down", locked_raid_starts_a_cooldown)
    check("unlocked board is everything", unlocked_board_is_the_whole_catalogue)
    check("unlocked cards all differ", unlocked_board_cards_differ)
    check("unlocked favours are all 137", unlocked_favours_are_the_whole_catalogue)
    check("unlocked job reward", unlocked_job_reward_ignores_the_level_gate)
    check("unlocked event stays live", unlocked_event_stays_live)
    check("unlocked turf stays open", unlocked_raid_leaves_every_turf_open)
    check("unlocked shop reaches them", unlocked_shop_reaches_the_last_two_cards)
    check("locked shop skips them", locked_shop_still_skips_them)
    check("flag survives a restart", flag_survives_a_restart)
    # Last, because these reset the profile: everything above wants it in a known state.
    check("unlocked profile filled", unlocked_profile_is_filled)
    check("unlocked levels and money", unlocked_levels_and_money)
    check("unlocked board and event", unlocked_board_and_event_started)
    check("cardless upgrades granted", every_upgrade_has_a_name)
    check("unlocked contact cards", a_fresh_contact_hands_over_a_card)
    check("contact cards in band", a_contact_card_is_inside_its_band)
    check("restart keeps spending", a_restart_keeps_what_was_spent)
    check("locked profile untouched", a_locked_profile_is_untouched)
    check("unlock.py turns it on/off", the_changer_writes_the_same_flag)
    print("%d check(s) failed" % len(failures) if failures else "all checks passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
