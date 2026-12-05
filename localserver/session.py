"""Shared-world sessions: the other players in a LAN session, as the map's rivals.

A session is set up in the debug menu (see camera/patch/session_menu.h). The menu writes
LocalServer/session.json next to the game:

    { "session": "123456", "role": "host", "me": "<my id>",
      "rivals": [ { "id": "<member id>", "name": "Rex", "face": 4200, "level": 12,
                    "look": "", "turf": [ { "block": 0, "racket": "<uid>", "level": 2 } ] } ] }

This module reads that file and turns each rival into a rival the game already understands:
the same shape as the seven AI opponents in state.default_state(), with real values in it -
the member's name, Face, enforcer level and the rackets they built on their turf.

Why the file and not a socket here: the menu is inside the game, and it is the side that
knows the roster, the scores and what each player has built. The server's only job is to
serve that roster, so the map on this machine shows a friend's gang where one of its own AI
rivals used to be, and a raid on it plays exactly like a raid on an AI rival - it is the same
code path, with different numbers.

The AI rivals are not deleted, they are moved behind the real ones, so leaving a session puts
the world back exactly as it was. Nothing here writes into state; the conversion is done per
request from the file, which also means the map picks up a member who joined a second ago.
"""
import json
import os

import state

# The file the menu writes, next to the server (the game folder).
SESSION_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "session.json")

# Where a member's rival ids start, so they cannot collide with an AI rival's (2001..2007),
# the player's own (1001) or an account id.
RIVAL_ID_BASE = 900000


def path_for(server_dir=None):
    """session.json in `server_dir`, or next to this file (which is how it ships)."""
    if server_dir:
        return os.path.join(server_dir, "session.json")
    return SESSION_FILE


def load(path=None):
    """The session file as a dict, or None when there is no session.

    A half-written file (the menu writes it from another thread) is read as no session and
    retried on the next request, never raised: a session that is starting up must not break
    a page the client is drawing.
    """
    path = path or SESSION_FILE
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return None
    if not isinstance(data, dict):
        return None
    role = data.get("role")
    if role not in ("host", "join"):
        return None
    rivals = data.get("rivals")
    if not isinstance(rivals, list):
        return None
    data["rivals"] = [r for r in rivals if isinstance(r, dict) and r.get("name")]
    # The few other fields the menu also writes (role, me, host, password) are passed through
    # as they are: nothing here depends on them, and a caller that reads the file directly
    # (sessionpeer show) should see what is actually in it.
    return data


def clear(path=None):
    try:
        os.remove(path or SESSION_FILE)
    except OSError:
        pass


def _xp_for_level(value):
    """The XP that puts a member at the level it published.

    The profile stores XP, not a level - `handlers._profile` derives the level from it with
    the game's own table (state.XP_LEVELS) - so publishing the level straight into the XP
    field would show a level-12 player as level 1. Each level's floor is the XP the client
    would have for it, so the number the raid screen shows is the one the member's own
    machine shows.
    """
    try:
        level = int(value)
    except (TypeError, ValueError):
        return 0
    levels = state.XP_LEVELS
    if level <= 1:
        return 0
    if level > len(levels):
        level = len(levels)
    return levels[level - 1]


def _face(value):
    try:
        return max(0, int(value))
    except (TypeError, ValueError):
        return 0


def _rackets(turf, level, index):
    """A member's built turf, as the client's TurfBag racket entries.

    A member who has published no turf gets the same five-lot shape the AI rivals are built
    with, seeded off their id, so a fresh player's gang still has something to raid instead
    of an empty map marker.
    """
    built = []
    for site in turf if isinstance(turf, list) else []:
        if not isinstance(site, dict):
            continue
        uid = str(site.get("racket") or "")
        if not uid or len(uid) > 24 or uid not in state.RACKET_TYPES:
            continue
        try:
            block = int(site.get("block", 0))
            racket_level = int(site.get("level", 1))
        except (TypeError, ValueError):
            continue
        if not 0 <= block < len(state.RIVAL_TURF_LOTS):
            continue
        built.append(state.racket_instance(uid, max(1, racket_level), block))
    if built:
        return built
    # no published turf: build one out from the game's own racket types
    scratch = {"TurfBag": state.new_turf(state.TURF_LOCATIONS[index % len(state.TURF_LOCATIONS)],
                                         index)}
    state.fill_rival_turf(scratch, index)
    return (scratch.get("TurfBag") or {}).get("Rackets") or []


def stable_id(*parts):
    """A player's rival id, from the same rule the menu uses (session_core.cpp's RivalId).

    FNV-1a over the UTF-8 bytes, in 64 bits, the digest's high bits narrowed to five digits
    above RIVAL_ID_BASE. The host needs it to make an id out of something that is not one
    (a nickname); the menu needs it so the id it writes in its own session.json is the id
    the host serves that player under. The two are checked against each other by
    camera/patch/test_session.cpp and tools/test_session.py.
    """
    seed = str(parts[0]) if parts else ""
    hash_value = 1469598103934665603
    for byte in seed.encode("utf-8"):
        hash_value ^= byte
        hash_value = (hash_value * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return RIVAL_ID_BASE + (hash_value >> 33) % 90000


def rival_id(member, index):
    """The member's PlayerDataID: the id the member's own machine gave it, or one made here.

    It has to be stable - the client sends the id back when it raids that gang - and unique,
    because two members of a session must not look like one gang. The menu already writes
    the member id as the number the rival is keyed by (the host's session.json, the member's
    own), so that number is used as it is: hashing it again would give the host a different
    id from the one the member's own machine knows it by. A member whose id is not one yet
    (a hand-written file, an older one) gets the same rule applied to its name.
    """
    member_id = str(member.get("id") or "")
    if member_id.isdigit() and RIVAL_ID_BASE <= int(member_id) < RIVAL_ID_BASE + 90000:
        return int(member_id)
    return stable_id(member_id or member.get("name") or index)


def rival_player(member, index):
    """One member, as the player-data shape a rival is served in.

    Its PlayerDataID is the member's id, which is what the client sends back when it raids
    it and what its raid results name it by; the id is remapped onto RIVAL_ID_BASE where it
    is not numeric, so a member called "Rex" is still a valid id in the game's eyes.
    """
    name = str(member.get("name") or "Rival")[:24]
    numeric = rival_id(member, index)
    location = state.TURF_LOCATIONS[index % len(state.TURF_LOCATIONS)]
    player = state.new_player(numeric, name, index, location, index)
    pdb = player["PlayerDataBag"]
    pdb["Face"] = str(_face(member.get("face")))
    pdb["EnforcerXP"] = str(_xp_for_level(member.get("level")))
    pdb["AccountID"] = str(numeric)
    pdb["AvatarUrl"] = ""
    # The score the member's own machine shows is its Face; carrying it here is what makes
    # the group leaderboard (the raid screen's stats) agree on both sides.
    player["TurfBag"]["Rackets"] = _rackets(member.get("turf"), pdb["EnforcerXP"], index)
    player["TurfBag"]["Turf"]["RacketsBuilt"] = str(len(player["TurfBag"]["Rackets"]))
    return player


def session_opponents(path=None):
    """The session's rivals, in the shape `State.opponents` serves.

    Empty when there is no session. Each entry is what `State.opponents` serves, so the map
    needs no change to show it: the same mOpponents/mOpponentDataBags pair, with a real
    player's gang in the bag.
    """
    data = load(path)
    if not data:
        return []
    out = []
    for index, member in enumerate(data["rivals"]):
        player = rival_player(member, index)
        out.append({
            "type": 0,
            "cooldown_until": 0,
            "session_member": str(member.get("id") or member.get("name")),
            "data": player,
        })
    return out


def with_session(state_data, path=None):
    """`state_data["opponents"]` with the session's rivals in front of the AI ones.

    Used by the handlers and State.opponents so that every path - the world map, a raid's
    start, its results screen and the profile lookup by id - sees the same ordering, which
    is what makes the raid index the client sends back land on the right gang.
    """
    rivals = session_opponents(path)
    if not rivals:
        return state_data
    merged = dict(state_data)
    merged["opponents"] = rivals + list(state_data.get("opponents") or [])
    return merged

