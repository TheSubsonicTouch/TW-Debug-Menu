"""Turn Unlock all content on or off without the debug menu.

    python unlock.py status        what the profile has now
    python unlock.py on            the same write the menu's press makes
    python unlock.py off           back to the story ladder (deletes UnlockBag)

Close the game and the server first (or pass --force): the server keeps state.json in
memory and writes it back, so an edit made underneath it is lost on the next request.

`on` writes exactly what camera/patch/unlock_all_content.cpp writes - UnlockBag.All, an
empty ErrandsBag.Day and a joined TrialsBag - and nothing else; the server fills the rest
the first time it reads the profile (state.ensure_playable). `off` deletes UnlockBag, which
is what the READMEs mean by "delete UnlockBag". Doing it here rather than by hand matters
because state.json is indented: the bag spans a dozen lines, and cutting them out by eye
is how a profile stops being readable JSON.
"""
import argparse
import json
import os
import socket
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..")))

import state  # noqa: E402


def server_running(port=443):
    s = socket.socket()
    s.settimeout(0.5)
    try:
        s.connect(("127.0.0.1", port))
        return True
    except OSError:
        return False
    finally:
        s.close()


def load(path):
    if not os.path.isfile(path):
        sys.exit("no profile at %s - start the game once first" % path)
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def save(path, data):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=1)
    os.replace(tmp, path)


def turn_on(player):
    """The menu's write: the flag, an empty job board, a joined event. Nothing else."""
    player.setdefault("UnlockBag", {})["All"] = True
    player["ErrandsBag"] = state.new_errand_bag()
    now = int(time.time())
    state.trials(player).update({"Start": now, "End": now + state.CHALLENGE_ROTATION_SECONDS,
                                 "Progress": 0, "Rewarded": [], "OptedIn": True, "Name": ""})


def turn_off(player):
    player.pop("UnlockBag", None)


def describe(player):
    bag = player.get("UnlockBag") or {}
    if not state.unlocked(player):
        return "locked: the story ladder"
    return "unlocked" + (" (and filled by the server)" if bag.get("Filled") is True else "")


def main():
    ap = argparse.ArgumentParser(description="Turn Unlock all content on or off.")
    ap.add_argument("command", choices=("status", "on", "off"), nargs="?", default="status")
    ap.add_argument("--state", default=os.path.join(HERE, "..", "state.json"))
    ap.add_argument("--force", action="store_true", help="edit even if the server is running")
    args = ap.parse_args()
    path = os.path.abspath(args.state)
    data = load(path)
    player = data["player"]

    if args.command == "status":
        print(describe(player))
        print("profile: %s" % path)
        return 0

    if not args.force and server_running():
        sys.exit("the local server is running on port 443; close the game and the server "
                 "window first (or pass --force to edit anyway, at the risk of losing it)")

    if args.command == "on":
        turn_on(player)
        # The rivals follow the player's flag, exactly as they do on a server load.
        everything = state.unlocked(player)
        for index, opponent in enumerate(data.get("opponents") or []):
            state.ensure_rival_playable(opponent, index, everything)
    else:
        turn_off(player)
        for index, opponent in enumerate(data.get("opponents") or []):
            state.ensure_rival_playable(opponent, index, False)
    save(path, data)
    print(describe(player))
    print("restart the game (and Play-TriadWars.bat) to pick it up")
    return 0


if __name__ == "__main__":
    sys.exit(main())
