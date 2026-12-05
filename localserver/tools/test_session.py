"""The shared-world session: a friend's gang where an AI rival used to be.

    python tools/test_session.py

The debug menu writes LocalServer/session.json when a session is open (camera/patch/
session_menu.h); this checks the server's half of that contract:

  * with no file, the world is exactly the seven AI rivals it always was;
  * with a file, the session's members come first, with their own name, Face, level and
    turf, and the AI rivals are still there behind them;
  * a raid on a member's site pays out against *that* gang, not an AI one, and the site's
    cooldown lands on the member's entry;
  * the profile lookup by id finds a member by the id the raid screen sends back;
  * a half-written file (the menu is mid-write) reads as "no session" and never raises;
  * removing the file puts the seven AI rivals back.
"""
import json
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, ROOT)

import handlers  # noqa: E402
import session  # noqa: E402
import state  # noqa: E402


def write_session(path, rivals, role="host", session_id="123456"):
    with open(path, "w", encoding="utf-8") as f:
        json.dump({"session": session_id, "role": role, "me": "1001", "rivals": rivals}, f)


def main():
    workdir = tempfile.mkdtemp(prefix="tw-session-")
    handlers.STATE = state.State(os.path.join(workdir, "state.json"))
    handlers._player()
    # session.py reads one path; point it at this run's folder for the whole test.
    session.SESSION_FILE = os.path.join(workdir, "session.json")
    path = session.SESSION_FILE
    failures = []

    def check(name, fn):
        try:
            detail = fn()
            print("ok    %-34s %s" % (name, detail or ""))
        except AssertionError as e:
            failures.append(name)
            print("FAIL  %-34s %s" % (name, e))

    def no_file_is_the_old_world():
        assert not os.path.exists(path)
        info, bags = handlers.STATE.opponents()
        assert len(info) == 7, len(info)
        assert [i["mPlayerDataID"] for i in info] == ["2001", "2002", "2003", "2004",
                                                      "2005", "2006", "2007"]
        assert len(bags) == 7
        return "7 AI rivals, unchanged"

    def one_member_in_front():
        write_session(path, [{
            "id": "kai-uuid", "name": "Kai", "face": 4200, "level": 12, "look": "",
            "turf": [{"block": 0, "racket": "518436766349603219", "level": 3},
                     {"block": 1, "racket": "657586769918417613", "level": 2}],
        }])
        info, bags = handlers.STATE.opponents()
        assert len(info) == 8, len(info)
        first = bags[0]                    # a rival's entry is its bag object (see handlers)
        pdb = first["PlayerDataBag"]
        assert pdb["Name"] == "Kai", pdb["Name"]
        assert pdb["Face"] == "4200", pdb["Face"]
        # The profile stores XP; the level the member published is what the raid screen
        # shows, so the XP has to be that level's floor in the game's own table.
        assert pdb["EnforcerXP"] == str(state.XP_LEVELS[11]), pdb["EnforcerXP"]
        assert session._xp_for_level(12) == state.XP_LEVELS[11]
        assert session._xp_for_level(1) == 0 and session._xp_for_level(0) == 0
        assert session._xp_for_level(999) == state.XP_LEVELS[-1]
        # the turf is the member's own, exactly as published: two built sites, their levels
        rackets = first["TurfBag"]["Rackets"]
        assert len(rackets) == 2, rackets
        assert [r["RacketLevel"] for r in rackets] == [3, 2], rackets
        assert [r["BlockIndex"] for r in rackets] == [0, 1], rackets
        # and it was not "unlocked" into five lots the way an AI rival is
        assert first["TurfBag"]["Turf"]["RacketsBuilt"] == "2", first["TurfBag"]["Turf"]
        # the AI rivals are still behind it, and their ids did not move
        second = bags[1]["PlayerDataBag"]
        assert second["Name"] == state.AI_NAMES[0], second["Name"]
        assert second["PlayerDataID"] == "2001", second["PlayerDataID"]
        return "Kai first, 7 AI rivals behind"

    def ids_do_not_collide():
        info, _ = handlers.STATE.opponents()
        ids = [i["mPlayerDataID"] for i in info]
        assert len(ids) == len(set(ids)), ids
        assert ids[0] != "1001" and ids[0] not in ("2001", "2002"), ids[0]
        return "member id %s, all unique" % ids[0]

    def raid_hits_the_member():
        reply = handlers.raid_end(None, "POST", ["raid", "endraid", "0", "1", "0"], b"", {})
        assert reply["mReturnCode"] == 0, reply
        info, _ = handlers.STATE.opponents()
        # the cooldown landed on the member's site, not on an AI rival's
        assert info[0]["mRemainingSeconds"] > 0, info[0]
        assert all(i["mRemainingSeconds"] == 0 for i in info[1:]), \
            [i["mRemainingSeconds"] for i in info[1:]]
        return "member on cooldown %ds, AI rivals open" % info[0]["mRemainingSeconds"]

    def bags_for_the_member():
        bags = handlers.serialized_player_data(
            None, "GET", ["playerdata", "serializedplayerdata", "8191", "opponent", "0"],
                                   b"", {})
        assert bags["PlayerDataBag"]["Name"] == "Kai", bags.get("PlayerDataBag", {}).get("Name")
        return "the raid's bag lookup finds Kai"

    def profile_lookup_by_id():
        info, _ = handlers.STATE.opponents()
        member_id = info[0]["mPlayerDataID"]
        reply = handlers.profile(None, "GET", ["profile", "playerdata", member_id], b"", {})
        assert reply.get("mPlayerName") == "Kai", reply.get("mPlayerName")
        assert reply.get("mIsAI") is True, reply.get("mIsAI")
        return "profile/%s is Kai" % member_id

    def two_members_both_there():
        write_session(path, [
            {"id": "kai", "name": "Kai", "face": 4200, "level": 12, "turf": []},
            {"id": "rex", "name": "Rex", "face": 900, "level": 3, "turf": []},
        ])
        info, bags = handlers.STATE.opponents()
        assert len(info) == 9, len(info)
        names = [b["PlayerDataBag"]["Name"] for b in bags[:2]]
        assert names == ["Kai", "Rex"], names
        # a member who published no turf still has a gang to raid
        assert len(bags[1]["TurfBag"]["Rackets"]) == 5, \
            len(bags[1]["TurfBag"]["Rackets"])
        return "two members first, a fresh one built out"

    def broken_file_is_no_session():
        with open(path, "w", encoding="utf-8") as f:
            f.write('{"session": "123456", "rivals": [')      # mid-write
        assert session.load(path) is None
        info, _ = handlers.STATE.opponents()
        assert len(info) == 7, len(info)
        return "half-written file reads as no session"

    def wrong_shape_is_no_session():
        with open(path, "w", encoding="utf-8") as f:
            f.write('{"session": "1", "role": "host", "rivals": "not a list"}')
        assert session.load(path) is None
        with open(path, "w", encoding="utf-8") as f:
            f.write('{"session": "1", "role": "wat", "rivals": []}')
        assert session.load(path) is None
        return "a bad role or rivals type reads as no session"

    def leaving_restores_the_world():
        session.clear(path)
        assert not os.path.exists(path)
        info, _ = handlers.STATE.opponents()
        assert len(info) == 7, len(info)
        assert info[0]["mPlayerDataID"] == "2001", info[0]
        return "the 7 AI rivals are back"

    def rival_ids_match_the_menu():
        # stable_id is the rule the menu also implements (session_core.cpp's RivalId); the
        # C++ side checks these same numbers. A member that already carries an id keeps it -
        # hashing it again would give the host a different id from the member's own machine.
        assert session.stable_id("1001") == 958979, session.stable_id("1001")
        assert session.stable_id("970509") == 947114, session.stable_id("970509")
        assert session.stable_id("Rex the Kid") == 954322, session.stable_id("Rex the Kid")
        assert session.rival_id({"id": "947114"}, 0) == 947114, "a given id is kept"
        assert session.rival_id({"name": "Rex the Kid"}, 0) == 954322, "a name is hashed"
        return "the menu's numbers, and an id already given"

    check("rival ids match the menu", rival_ids_match_the_menu)
    check("a member comes first", one_member_in_front)
    check("member ids do not collide", ids_do_not_collide)
    check("a raid lands on the member", raid_hits_the_member)
    check("the member's bags are served", bags_for_the_member)
    check("the profile lookup finds them", profile_lookup_by_id)
    check("two members, a fresh turf", two_members_both_there)
    check("a half-written file", broken_file_is_no_session)
    check("a wrong shape", wrong_shape_is_no_session)
    check("leaving restores the world", leaving_restores_the_world)

    shutil.rmtree(workdir, ignore_errors=True)
    print()
    if failures:
        print("%d check(s) failed: %s" % (len(failures), ", ".join(failures)))
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
