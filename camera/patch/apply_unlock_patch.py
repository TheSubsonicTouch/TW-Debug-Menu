"""Put the rewritten "Unlock all content" into a TestingSkybox checkout.

    python camera/patch/apply_unlock_patch.py /path/to/TestingSkybox [--dry-run]

The menu's UNLOCK page calls `tw::game::UnlockAllContent()`, declared in game_hooks.h and
defined in game_hooks.cpp. The shipped definition fills the profile from
LocalServer/devdata/gamedb.json - a 15 MB analysis dump the server does not ship - so on a
fresh install the press stops at "UnlockAll failed: gamedb.json not found".

camera/patch/unlock_all_content.cpp replaces that definition. It needs nothing but the
profile: the flag the server reads (UnlockBag.All), an empty job board and a joined event.
The content itself - 145 upgrades, 137 cards, 1,264 items, the wardrobe, the currency, the
levels - is filled by the server from the files it does ship (localserver/state.py
ensure_playable, localserver/unlock_rules.py), which is what the unlock press's test checks
end to end.

Two edits, both idempotent:

    game_hooks.cpp   the old `std::string UnlockAllContent() { ... }` body replaced by the
                     new file (which is also kept as camera/patch/unlock_all_content.cpp,
                     the thing the test compiles)
    game_hooks.h     `#include <ctime>` alongside its other includes, for time()

game_hooks.cpp is published on GitHub; fetch() downloads it for a checkout that does not
have one (build_dll.sh does this when it assembles a tree from the two repositories).
"""
import os
import sys
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
NEW_BODY = os.path.join(HERE, "unlock_all_content.cpp")
RAW = "https://raw.githubusercontent.com/TheSubsonicTouch/TestingSkybox/main/game_hooks.cpp"
# In the new definition's own header comment: its presence means this file already has it.
MARKER = "Unlock all content: what the menu's UNLOCK page writes into the profile."
SIGNATURE = "std::string UnlockAllContent() {"


def fetch(dest):
    try:
        with urllib.request.urlopen(RAW, timeout=30) as r:
            data = r.read()
    except (urllib.error.URLError, OSError) as e:
        return "could not download game_hooks.cpp: %s" % e
    with open(dest, "wb") as f:
        f.write(data)
    return None


def find_function(text):
    """(start, end) of the UnlockAllContent definition, braces matched."""
    start = text.find(SIGNATURE)
    if start < 0:
        return None
    depth = 0
    for i in range(text.index("{", start), len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return start, i + 1
    return None


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    box = os.path.abspath(argv[1])
    dry = "--dry-run" in argv
    hooks = os.path.join(box, "game_hooks.cpp")
    header = os.path.join(box, "game_hooks.h")
    for path in (hooks, header):
        if not os.path.isfile(path):
            print("%s is not a TestingSkybox checkout (%s is missing)" % (box, os.path.basename(path)))
            return 2

    with open(hooks, encoding="utf-8", newline="") as f:
        text = f.read()
    if MARKER in text:
        print("skip  game_hooks.cpp (already the new unlock)")
        return 0

    span = find_function(text)
    if span is None:
        print("FAIL  game_hooks.cpp: no %s to replace" % SIGNATURE)
        return 1

    with open(NEW_BODY, encoding="utf-8") as f:
        body = f.read()
    start, end = span
    updated = text[:start] + body.rstrip("\n") + text[end:]

    with open(header, encoding="utf-8", newline="") as f:
        head = f.read()
    if "#include <ctime>" not in head:
        anchor = next((line for line in ("#include <string>", "#include <cstdint>",
                                         "#pragma once") if line in head), None)
        if anchor is None:
            print("FAIL  game_hooks.h: no include to put <ctime> next to")
            return 1
        eol = "\r\n" if "\r\n" in head else "\n"
        head = head.replace(anchor, anchor + eol + "#include <ctime>", 1)

    if dry:
        print("would replace %d bytes of game_hooks.cpp with %d" % (end - start, len(body)))
        print("would add #include <ctime> to game_hooks.h")
        return 0

    with open(hooks + ".orig", "w", encoding="utf-8", newline="") as f:
        f.write(text)
    with open(hooks, "w", encoding="utf-8", newline="") as f:
        f.write(updated)
    with open(header, "w", encoding="utf-8", newline="") as f:
        f.write(head)
    print("edit  game_hooks.cpp (%d bytes -> %d)" % (end - start, len(body)))
    print("edit  game_hooks.h%s" % ("" if "#include <ctime>" in text else " (+ #include <ctime>)"))
    print("")
    print("the old definition is kept as game_hooks.cpp.orig")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
