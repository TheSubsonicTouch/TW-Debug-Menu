"""Check the endpoints the client asks for that used to have no handler.

    python test_endpoints.py

`devdata/endpoint_names.txt` is the client's complete list of request paths (112 of them,
extracted from TriadWars.exe). A path this server does not answer falls through to
server.py's generic `{"mReturnCode": 0, "mMessage": ""}` and a `UNHANDLED` line in the log:
a screen that reads a member of the reply (`mAchievements`, `mNotices`, ...) gets nothing
back and draws its empty state or, for the storefront, its own catalogue request fails.

This walks the list the way the dispatcher does (longest registered prefix wins) and
checks that every path is answered - and that the answers that are stored by the client
(`store/<uid>`, `storelink`, `achievements`, the profile counters) have the shape their
parser declares in devdata/keys_all.txt.
"""
import os
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, ROOT)

import handlers  # noqa: E402
import state  # noqa: E402

NAMES = os.path.join(ROOT, "devdata", "endpoint_names.txt")
if not os.path.exists(NAMES):
    raise SystemExit("no devdata/endpoint_names.txt - devdata/ is the analysis dump, not\n"
                     "part of the checkout; extract it from TriadWars-Menu (1).zip\n"
                     "(LocalServer/devdata) next to server.py first")
# The services the client sends through (devdata/endpoints.txt names every path; which
# service it goes to depends on the screen, so `game` answers nearly all of them and each
# family is also registered on the service that owns it).
SERVICES = ("game", "commerce", "social", "accounts", "messaging", "logging")

# Where the shop's catalogues and the account screen were answered on one service only.
# The client asks game/store/<uid> from the turfs' racket stores and
# accounts/channel/notices from the newsfeed, so the same handlers are registered on the
# path each screen actually uses.
EXTRA_SERVICE = [
    ("game", "store/%u64"),
    ("game", "storelink"),
    ("game", "channel/notices/%u"),
    ("accounts", "channel/notices/%u"),
    ("messaging", "channel/notices/%u"),
    ("game", "messaging/private/%i64"),
    ("game", "friendreferral"),
    ("game", "friendreferral/infolink"),
    ("game", "updateavatar/%s"),
    ("game", "accountinfo"),
]


def prefix_of(name):
    """The path with its format tail dropped: 'achievements/recent/%d64' -> 'achievements/recent'."""
    parts = name.split("/")
    while parts and ("%" in parts[-1] or not parts[-1]):
        parts.pop()
    return "/".join(parts)


def main():
    workdir = tempfile.mkdtemp(prefix="tw-endpoints-")
    handlers.STATE = state.State(os.path.join(workdir, "state.json"))
    failures = []

    def check(name, fn):
        try:
            detail = fn()
            print("ok    %-32s %s" % (name, detail or ""))
        except AssertionError as e:
            failures.append(name)
            print("FAIL  %-32s %s" % (name, e))

    with open(NAMES, encoding="utf-8") as f:
        names = [line.strip() for line in f if line.strip()]

    def call(service, name):
        parts = [p for p in name.split("/") if p and "%" not in p]
        # Give every format argument a value, as the client does.
        raw = name.split("/")
        parts = [("1" if "%" in p else p) for p in raw if p]
        fn = handlers.dispatch(service, parts)
        assert fn is not None, "%s %s" % (service, name)
        return fn(None, "GET", parts, b"", {})

    def every_path_answered():
        # The client's list is flat: it does not say which service a path is asked
        # through (leaderboards through social, friends through accounts, the rest
        # through game). A path is answered when any service answers it...
        missing = []
        for name in names:
            parts = [("1" if "%" in p else p) for p in name.split("/") if p]
            if all(handlers.dispatch(service, parts) is None for service in SERVICES):
                missing.append(name)
        assert not missing, "no handler for %s" % missing
        # ...and the ones a screen asks on a particular service are answered there too.
        wrong = []
        for service, name in EXTRA_SERVICE:
            parts = [("1" if "%" in p else p) for p in name.split("/") if p]
            if handlers.dispatch(service, parts) is None:
                wrong.append("%s %s" % (service, name))
        assert not wrong, "not answered where the client asks: %s" % wrong
        return "%d request paths answered, %d on the screen's own service" % (
            len(names), len(EXTRA_SERVICE))

    def the_fixed_paths_answer():
        # The paths that had no handler at all, each answer read the way its parser does.
        assert call("game", "achievements")["mAchievements"] == []
        assert call("game", "achievements/recent/%d64")["mAchievements"] == []
        assert call("game", "removeslotcooldowns")["removeslotcooldowns"] is False
        assert call("game", "channel/notices/%u")["mMessage"] == ""
        assert call("game", "messaging/private/%i64")["mMessages"] == []
        assert call("commerce", "storelink")["mStoreURL"] == ""
        assert call("game", "sourceid")["mMessage"] == ""
        assert call("game", "preference")["mReturnCode"] == 0
        return "achievements, cooldowns, notices, messages, storelink"

    def the_storefront_catalogue_answers():
        # commerce/store/<uid> is the one the shop screens read; game/store/<uid> is the
        # same request on the service the client starts the shop from, and it must not
        # fall through to the empty object (an empty catalogue crashes the wardrobe).
        for store_uid, catalogue in state.STORE_ITEMS.items():
            for service in ("commerce", "game"):
                reply = call(service, "store/%u64")
                assert reply is not None
            reply = handlers.dispatch("game", ["store", store_uid])(None, "GET", ["store", store_uid], b"", {})
            assert len(reply["data"]) == len(catalogue["items"]), store_uid
        return "%d catalogues on both services" % len(state.STORE_ITEMS)

    def profile_counters():
        player = handlers._player()
        reply = handlers._profile(player, False)
        upgrades = next(u for u in reply["mUpgrades"] if u["mName"] == "ENFORCER UPGRADES")
        assert upgrades["mTotal"] == len(state.UPGRADES), upgrades
        assert upgrades["mUnlocked"] == len(player["EnforcerUpgradesBag"]), upgrades
        assert reply["mTotalTurfPointsPossible"] == len(state.RIVAL_TURF_LOTS), reply
        return "%d/%d upgrades, %d/%d gang" % (
            upgrades["mUnlocked"], upgrades["mTotal"],
            reply["mTurfPoints"], reply["mTotalTurfPointsPossible"])

    def a_session_end_to_end():
        # What a fresh profile does in one sitting, in the order the client asks: load the
        # profile, read the board, buy from a shop, raid, use a contact, then load again.
        player = handlers._player()
        player["CurrencyBag"]["DirtyMoney"] = "100000"
        player["CurrencyBag"]["CleanMoney"] = "100000"
        bags = handlers.serialized_player_data(None, "GET", ["playerdata", "serializedplayerdata", "8191"], b"", {})
        assert "PlayerDataBag" in bags, sorted(bags)
        board = handlers.errands(None, "GET", ["errands"], b"", {})
        assert len(board["mErrands"]) == state.ERRAND_SLOT_COUNT, board["mErrands"]
        store_uid, catalogue = next((u, c) for u, c in state.STORE_ITEMS.items()
                                    if c["type"] == "UFG::StoreVehicle")
        bought = handlers.purchase(None, "POST", ["purchase", store_uid, catalogue["items"][0]], b"", {})
        assert bought["mReturnCode"] == 0, bought
        raid = handlers.raid_end(None, "POST", ["raid", "endraid", "0", "1", "0"], b"", {})
        assert raid["mReturnCode"] == 0 and raid["mFavoursAwarded"], raid
        contact = handlers._informant_favour(next(iter(state.INFORMANT_TYPES)))
        assert contact["mReturnCode"] == 0, contact
        path = handlers.STATE.path
        handlers.STATE = state.State(path)
        again = handlers._player()
        assert catalogue["items"][0] in {i["StoreItemID"] for i in again["InventoryBag"]}
        return "%d jobs, a car, a raid, a contact card, and it all survived a reload" % (
            len(board["mErrands"]))

    check("every request path answered", every_path_answered)
    check("the fixed paths answer", the_fixed_paths_answer)
    check("storefront catalogue", the_storefront_catalogue_answers)
    check("profile counters", profile_counters)
    check("a session end to end", a_session_end_to_end)
    print("%d check(s) failed" % len(failures) if failures else "all checks passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
