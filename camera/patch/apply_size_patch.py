"""Apply "Player size" (big player / mini player) to a FreeCam source checkout.

    python camera/patch/apply_size_patch.py <menu tree> [--dry-run]

The menu tree is the checkout whose FreeCam/menu holds the menu (TW_FreeCamera, or a build
tree's copy of it). Its menu_core.cpp and win_menu.cpp are patched there, and the page's own
sources are copied in beside them.

Writes into <checkout>/FreeCam/menu:

    size_core.h/.cpp      new      the sizes, the numbers the rows take, the matrix arithmetic
    size_menu.cpp         new      the page's rows, its typed keys, and the node it writes

and patches two of the menu's own files in place:

    menu_core.cpp   the page's rows, built with the rest of the menu
    win_menu.cpp    the per-frame read/write, and the page's typed keys

Every insertion is anchored on a line that is in the published sources, and is skipped when
its marker is already in the file, so this is safe to run twice. Anything that does not apply
cleanly is reported and left alone: this never writes a file it could not put together, and
--dry-run writes nothing at all. It prints the lines build_menu.sh needs for the new sources.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# The page's own sources, and where they go, relative to <checkout>/FreeCam/menu.
COPY = {
    os.path.join(HERE, "size_core.h"): "size_core.h",
    os.path.join(HERE, "size_core.cpp"): "size_core.cpp",
    os.path.join(HERE, "size_menu.cpp"): "size_menu.cpp",
}

# (file, anchor, lines to put after it, a marker only the patched file has).
INSERTS = [
    # ---- the page's rows, with the rest of the menu ----------------------------------
    # After the menu's own Weather row: the page is a section of its own, and the anchor is a
    # line of the published source, so this needs none of the other patches.
    ("menu_core.cpp",
     '    menu.addItem(makeSelector("Weather", hooks.weatherPresets, hooks.setWeather));',
     ["    // Player size: big player, mini player, and the size in between.",
      "    tw::size::AddSizeRows(menu);"],
     "tw::size::AddSizeRows"),
    ("menu_core.cpp",
     '#include "menu_core.h"',
     ['#include "size_core.h"'],
     '#include "size_core.h"'),

    # ---- the page's own header, before this file's anonymous namespace ---------------
    ("win_menu.cpp",
     '#include "../menu_core.h"',
     ['#include "size_core.h"'],
     '#include "size_core.h"'),

    # ---- the read and the write, every presented frame, before the menu is drawn ------
    # In hkPresent rather than renderFrame, because renderFrame returns as soon as the menu is
    # shut and a size has to hold while the player is playing. After the overlay is up: the
    # game's memory is not touched before the menu has started.
    ("win_menu.cpp",
     "        pollInput();",
     ["        // The Player size page: read the player's node and write the size it wants. One",
      "        // read a frame, one write when the size changed or the game replaced the node.",
      "        tw::size::TickSize(g_menu.visible());"],
     "tw::size::TickSize("),

    # ---- the page's typed number ------------------------------------------------------
    ("win_menu.cpp",
     "bool keyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }",
     ["",
      "// The Player size page's typed number: digits, a dot, '%', Backspace, each edge-tested",
      "// so a held key types one character, and Enter or Escape to finish. Called from",
      "// pollInput while the Size row is being typed into, before the menu's own key handling.",
      "void pollSizeTyping() {",
      "    static bool digits[10] = {}, pad[10] = {}, dot = false, pct = false, back = false,",
      "                take = false, drop = false;",
      "    if (!tw::size::SizeTyping()) return;",
      "    for (int d = 0; d < 10; ++d) {",
      "        const bool down = (GetAsyncKeyState('0' + d) & 0x8000) != 0;",
      "        if (down && !digits[d]) tw::size::SizeKey('0' + d);",
      "        digits[d] = down;",
      "        const bool pdown = (GetAsyncKeyState(VK_NUMPAD0 + d) & 0x8000) != 0;",
      "        if (pdown && !pad[d]) tw::size::SizeKey('0' + d);",
      "        pad[d] = pdown;",
      "    }",
      "    const bool dotDown = (GetAsyncKeyState(VK_OEM_PERIOD) & 0x8000) != 0;",
      "    if (dotDown && !dot) tw::size::SizeKey(VK_OEM_PERIOD);",
      "    dot = dotDown;",
      "    const bool pctDown = (GetAsyncKeyState(VK_OEM_5) & 0x8000) != 0;",
      "    if (pctDown && !pct) tw::size::SizeKey(VK_OEM_5);",
      "    pct = pctDown;",
      "    const bool backDown = (GetAsyncKeyState(VK_BACK) & 0x8000) != 0;",
      "    if (backDown && !back) tw::size::SizeKey(VK_BACK);",
      "    back = backDown;",
      "    const bool takeDown = (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;",
      "    if (takeDown && !take) tw::size::SizeKey(VK_RETURN);",
      "    take = takeDown;",
      "    const bool dropDown = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;",
      "    if (dropDown && !drop) tw::size::SizeKey(VK_ESCAPE);",
      "    drop = dropDown;",
      "}"],
     "pollSizeTyping"),
    ("win_menu.cpp",
     "    if (edge(keyDown(VK_INSERT), kInsert))",
     ["    // While a Player size number is being typed into, the digits and Backspace are the",
      "    // page's and the menu's own handling is skipped, so the selection does not move under",
      "    // the caret and Enter cannot be read twice.",
      "    pollSizeTyping();",
      "    if (tw::size::SizeTyping()) return;",
      ""],
     "pollSizeTyping();"),
]


def say(msg):
    print(msg)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    args = [a for a in argv[1:] if not a.startswith("--")]
    dry = "--dry-run" in argv
    checkout = os.path.abspath(args[0])
    menu = os.path.join(checkout, "FreeCam", "menu")
    if not os.path.isdir(menu):
        say("%s does not look like a TW_FreeCamera checkout (no FreeCam/menu)" % checkout)
        return 2

    written, skipped, problems = [], [], []

    # the pages' sources go beside the menu's own; a tree that keeps its patched copies in
    # FreeCam/menu/patched gets them there too, because that is what build_menu.sh copies.
    patched_dir = os.path.join(menu, "patched")
    for src, rel in COPY.items():
        if not os.path.isfile(src):
            problems.append("missing source: %s" % src)
            continue
        dst = os.path.normpath(os.path.join(menu, rel))
        same = False
        if os.path.isfile(dst):
            with open(src, "rb") as a, open(dst, "rb") as b:
                same = a.read() == b.read()
        if same:
            skipped.append(rel)
            continue
        if not dry:
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(src, "rb") as a:
                data = a.read()
            with open(dst, "wb") as b:
                b.write(data)
        written.append(rel)

    def patch_file(name, base):
        path = os.path.join(base, name)
        if not os.path.isfile(path):
            problems.append("%s: not found in %s" % (name, base))
            return
        with open(path, "r", encoding="utf-8", newline="") as f:
            text = f.read()
        eol = "\r\n" if "\r\n" in text else "\n"
        changed = 0
        for anchor, lines, marker in [e[1:] for e in INSERTS if e[0] == name]:
            if marker in text:
                continue                     # this one is already in
            at = -1
            search = 0
            while True:
                i = text.find(anchor, search)
                if i < 0:
                    break
                if i == 0 or text[i - 1] == "\n":   # a whole line, not a mention inside one
                    at = i
                    break
                search = i + 1
            if at < 0:
                problems.append('%s: could not find the line to put %s after' % (name, marker))
                continue
            lead = [] if (lines and lines[0].startswith("    //")) and \
                         text[:at].endswith(eol * 2) else [""]
            block = eol.join(lead + lines) + eol
            end = text.index(eol, at) + len(eol)
            text = text[:end] + block + text[end:]
            changed += 1
        if changed and not dry:
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write(text)
        if changed:
            written.append("%s (%d)" % (name, changed))
        elif name not in skipped:
            skipped.append(name)

    # menu_core.cpp and win_menu.cpp are the menu's patched sources - the ones build_menu.sh
    # copies out of FreeCam/menu/patched/ - so that is where the wiring goes when it is there.
    wiring = patched_dir if os.path.isdir(patched_dir) else menu
    patch_file("menu_core.cpp", wiring)
    patch_file("win_menu.cpp", wiring)

    for w in written:
        say("  wrote  %s" % w)
    for s in skipped:
        say("  had    %s" % s)
    for p in problems:
        say("  PROBLEM %s" % p)

    if problems:
        say("\n%d problem(s); nothing was forced" % len(problems))
        return 1
    say("\nbuild_menu.sh: add src/size_core.cpp and src/size_menu.cpp to its source list")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
