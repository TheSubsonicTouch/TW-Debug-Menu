"""Apply the "Attach to the player" feature to a FreeCam source checkout.

    python camera/patch/apply_menu_patch.py /path/to/TW_FreeCamera [--dry-run]

Writes into <checkout>/FreeCam/menu (the debug menu build, the one that is shipped as
dinput8.dll):

    freecam_bus.h/.c            new      the menu <-> camera hand-over
    freecam_attach_menu.h/.cpp  new      the row, its switch and its status line
    freecam_attach_menu_core.cpp new     AddAttachRow / SyncAttachRow, menu-model only
    freecam.h/.c                patched  fc_attach / fc_attached / fc_attach_pose
    freecam_game.h/.cpp         patched  the hotkey, the bus, the eye, the accessor
    menu_core.h                 patched  Menu::findItem
    menu_core.cpp               patched  the row, and one sync call a frame
    win_menu.cpp                patched  the sync call, and the status line on any row

and prints the two lines build_menu.sh needs (see camera/docs/INTEGRATION.md).

The patches are context diffs made against the published TW_FreeCamera sources, so a
checkout that already has them is reported and skipped rather than patched twice. Anything
that does not apply cleanly is reported, not forced: this never writes a file it could not
put together, and --dry-run writes nothing at all.
"""
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
SRC = os.path.join(ROOT, "src")
UPSTREAM = os.path.join(HERE, "upstream")

# new file -> where it goes, relative to <checkout>/FreeCam/menu
COPY = {
    os.path.join(SRC, "freecam_bus.h"): "freecam_bus.h",
    os.path.join(SRC, "freecam_bus.cpp"): "freecam_bus.cpp",   # compiled as C++ in the DLL
    os.path.join(HERE, "freecam_attach_menu.h"): "freecam_attach_menu.h",
    os.path.join(HERE, "freecam_attach_menu.cpp"): "freecam_attach_menu.cpp",
    os.path.join(HERE, "freecam_attach_menu_core.cpp"): "freecam_attach_menu_core.cpp",
    # the Session page: the panel and protocol, the sockets, the menu wiring
    os.path.join(HERE, "session_core.h"): "session_core.h",
    os.path.join(HERE, "session_core.cpp"): "session_core.cpp",
    os.path.join(HERE, "session_net.h"): "session_net.h",
    os.path.join(HERE, "session_net.cpp"): "session_net.cpp",
    os.path.join(HERE, "session_menu.h"): "session_menu.h",
    os.path.join(HERE, "session_menu.cpp"): "session_menu.cpp",
    os.path.join(SRC, "freecam.h"): "../src/freecam.h",
    os.path.join(SRC, "freecam.c"): "../src/freecam.c",
    os.path.join(SRC, "test_freecam.c"): "../src/test_freecam.c",
}

# patch file -> (what it changes, a line only the patched version has). The marker is how
# a checkout that was patched before is recognised: applying again would only be refused.
PATCH = {
    os.path.join(UPSTREAM, "0002-freecam_game.h-attach.patch"):
        ("freecam_game.h", "FreeCamSetAttached"),
    os.path.join(UPSTREAM, "0003-freecam_game.cpp-attach.patch"):
        ("freecam_game.cpp", "fc_bus_take_request"),
}

# Lines inserted into the menu's own sources, each as (file, the line to put it after,
# the lines to add after it). The targets are the "patched" sources: build_menu.sh copies
# those over the checkout's own copies before it compiles, so they are the ones that end
# up in the DLL. Every insert names its own feature on its first line, which is also what
# makes a second run a no-op.
EDITS = [
    # menu_core.h: a row lookup, so the switch can follow the camera every frame
    ("patched/menu_core.h",
     "    const std::vector<MenuItem>& items() const { return items_; }",
     ["",
      "    // The row with this label, or nullptr. Used by the attach row, whose switch is",
      "    // put back to what the camera says once a frame.",
      "    MenuItem* findItem(const std::string& label) {",
      "        for (MenuItem& it : items_)",
      "            if (it.label == label) return &it;",
      "        return nullptr;",
      "    }"]),
    # menu_core.cpp: the include that makes the call below work
    ("patched/menu_core.cpp",
     '#include "menu_core.h"',
     ["",
      '#include "freecam_attach_menu.h"']),
    # menu_core.cpp: the row, right after "Free Camera"
    ("patched/menu_core.cpp",
     "    menu.addItem(freecam);",
     ["",
      "    // Attach to the player: the camera rides on their eyes instead of flying.",
      "    tw::menu::AddAttachRow(menu);"]),
    # win_menu.cpp: the header that declares the sync call
    ("patched/win_menu.cpp",
     '#include "freecam_game.h"',
     ["#include \"freecam_attach_menu.h\""]),
    # win_menu.cpp: the switch follows the camera, once a frame before input is handled
    ("patched/win_menu.cpp",
     "void renderFrame() {",
     ["    // The attach row shows what the camera says, not the last click: a camera that let",
      "    // go on its own (F10, a car, free cam switched off) puts the row back to off here.",
      "    tw::menu::SyncAttachRow(g_menu);"]),
    # ---- the Session page ------------------------------------------------------------
    # menu_core.cpp: the page's rows, built with the rest of the menu
    ("patched/menu_core.cpp",
     "    menu.addItem(freecam);",
     ["",
      "    // The LAN session's page: host or join, and who is in it.",
      "    tw::session::AddSessionRows(menu);"]),
    # menu_core.cpp: it needs to know the page
    ("patched/menu_core.cpp",
     '#include "freecam_attach_menu.h"',
     ["#include \"session_menu.h\""]),
    # win_menu.cpp: the page's own keys before the menu's, while a field is being typed in
    ("patched/win_menu.cpp",
     "    if (edge(keyDown(VK_RETURN), kEnter)) g_menu.handleKey(tw::Key::Select);",
     ["    // While a Session field is being typed into, the digits and Backspace are the page's,",
      "    // not the menu's: the selection must not move under the caret.",
      "    if (edge(keyDown(VK_RETURN), kEnter)) {",
      "        if (!tw::session::SessionKey(VK_RETURN)) g_menu.handleKey(tw::Key::Select);",
      "    }"]),
    # win_menu.cpp: the same for the typed characters, which the menu never sees otherwise.
    # It is anchored on pollInput's own first statement, so it lands inside the function it
    # is called from and is found again by its own name on a second run.
    ("patched/win_menu.cpp",
     "bool keyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }",
     ["",
      "// The Session page's typed keys: digits, '.', ':' and Backspace, each edge-tested so a",
      "// held key types one character. Self-contained on purpose: it is called from",
      "// pollInput before the menu's own key handling, above where keyDown and edge live,",
      "// so it reads the keyboard the same way they do instead of calling them.",
      "bool twSessionKeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }",
      "",
      "bool twSessionEdge(bool now, bool& last) {",
      "    const bool pressed = now && !last;",
      "    last = now;",
      "    return pressed;",
      "}",
      "",
      "void pollSessionTyping() {",
      "    static bool kDigits[10] = {};",
      "    static bool kPad[10] = {};",
      "    static bool kPeriod = false, kColon = false, kBack = false;",
      "    if (!tw::session::SessionTyping()) return;",
      "    for (int d = 0; d < 10; ++d) {",
      "        if (twSessionEdge(twSessionKeyDown('0' + d), kDigits[d]))",
      "            tw::session::SessionKey('0' + d);",
      "        if (twSessionEdge(twSessionKeyDown(VK_NUMPAD0 + d), kPad[d]))",
      "            tw::session::SessionKey(VK_NUMPAD0 + d);",
      "    }",
      "    if (twSessionEdge(twSessionKeyDown(VK_OEM_PERIOD), kPeriod))",
      "        tw::session::SessionKey(VK_OEM_PERIOD);",
      "    if (twSessionEdge(twSessionKeyDown(VK_OEM_1), kColon))",
      "        tw::session::SessionKey(VK_OEM_1);",
      "    if (twSessionEdge(twSessionKeyDown(VK_BACK), kBack))",
      "        tw::session::SessionKey(VK_BACK);",
      "}",
      ""]),
    # win_menu.cpp: run that before the menu's own key handling, and refresh the page
    ("patched/win_menu.cpp",
     "                kEnter = false, kBack = false;",
     ["",
      "    {",
      "        // The Session page's typed keys, and its guard: while a field is being typed",
      "        // into, the digits and Backspace are the page's and the menu's own handling is",
      "        // skipped, so the selection does not move under the caret and Return cannot be",
      "        // read twice.",
      "        pollSessionTyping();",
      "        if (tw::session::SessionTyping()) return;",
      "    }"]),
    # win_menu.cpp: the page follows the roster every frame the menu is drawn
    ("patched/win_menu.cpp",
     "    tw::menu::SyncAttachRow(g_menu);",
     ["    // The Session page: the values, and session.json for the local server - which is",
      "    // what puts the other players' gangs on this machine's map.",
      "    tw::session::TickSessionMenu(g_menu);"]),
    # win_menu.cpp: the identity the other members see, from this profile
    ("patched/win_menu.cpp",
     '#include "freecam_attach_menu.h"',
     ["#include \"session_menu.h\""]),
]


def say(msg):
    print(msg)


def main(argv):
    if len(argv) < 2:
        say(__doc__)
        return 2
    checkout = os.path.abspath(argv[1])
    dry = "--dry-run" in argv
    menu = os.path.join(checkout, "FreeCam", "menu")
    if not os.path.isdir(menu):
        say("%s does not look like a TW_FreeCamera checkout (no FreeCam/menu)" % checkout)
        return 2
    if not shutil.which("patch"):
        say("the patch program is not installed (apt install patch); nothing was written")
        return 2

    problems = []

    # 1. new files
    for src, dest in sorted(COPY.items()):
        target = os.path.normpath(os.path.join(menu, dest))
        same = os.path.isfile(target) and open(target, "rb").read() == open(src, "rb").read()
        say("%s %s" % ("same " if same else "copy ", target))
        if not same and not dry:
            shutil.copyfile(src, target)

    # 2. the two patched camera files
    for path, (rel, marker) in sorted(PATCH.items()):
        target = os.path.normpath(os.path.join(menu, rel))
        if os.path.isfile(target) and marker in open(target, errors="replace").read():
            say("skip  %s (already patched)" % rel)
            continue
        probe = subprocess.run(["patch", "-p1", "--dry-run", "--forward", "-i", path],
                               cwd=checkout, capture_output=True, text=True)
        if probe.returncode != 0:
            out = (probe.stdout + probe.stderr).strip().splitlines()
            say("FAIL  %s: %s" % (rel, out[-1] if out else "does not apply"))
            problems.append(rel)
            continue
        say("patch %s" % rel)
        if not dry:
            subprocess.run(["patch", "-p1", "--forward", "-i", path], cwd=checkout,
                           capture_output=True, text=True)

    # 3. the lines in the menu's own sources.
    #
    # The menu's files are mixed: most lines are LF, a few came from an editor that wrote
    # CRLF. So the anchor is matched as a whole line with either ending, and the insertion
    # takes that line's ending. The first line of an insertion is its signature: if it is
    # already in the file, this run has nothing to do there.
    for rel, anchor, insert in EDITS:
        target = os.path.normpath(os.path.join(menu, rel))
        if not os.path.isfile(target):
            say("FAIL  %s is not there" % rel)
            problems.append(rel)
            continue
        text = open(target, newline="").read()
        # The signature is what the insertion adds that nothing else in the file has: the
        # first line naming a function or a call. Braces, blank lines and comments are no
        # use as a marker - "}" is on every page of the file.
        def is_signature(line):
            body = line.strip()
            return bool(body) and not body.startswith("//") and "(" in body and ")" in body
        signature = next((ln for ln in insert if is_signature(ln)), "")
        if not signature:
            signature = next((ln for ln in insert if ln.strip() and
                              not ln.strip().startswith("//")), "")
        if signature and signature in text:
            say("skip  %s (already there)" % rel)
            continue
        pattern = re.compile(r"^" + re.escape(anchor) + r"(?=\r?\n)", re.MULTILINE)
        hits = list(pattern.finditer(text))
        if len(hits) != 1:
            say("FAIL  %s: the line to put it after is in the file %d time(s), expected once"
                % (rel, len(hits)))
            problems.append(rel)
            continue
        match = hits[0]
        end_of_line = text.find("\n", match.end()) + 1
        newline = "\r\n" if text[match.end():end_of_line] == "\r\n" else "\n"
        say("edit  %s" % rel)
        if not dry:
            addition = "".join(ln + newline for ln in insert)
            with open(target, "w", newline="") as fh:
                fh.write(text[:end_of_line] + addition + text[end_of_line:])

    # 4. what build_menu.sh has to compile and link
    say("")
    say("build_menu.sh: add these lines to the compile list (they are new):")
    say("    src/freecam_bus.cpp src/freecam_attach_menu.cpp src/freecam_attach_menu_core.cpp")
    say("    src/session_core.cpp src/session_net.cpp src/session_menu.cpp")
    say("they are picked up by the existing -I. -Iwin -Isrc, so the link line does not change.")
    say("")
    say("then run camera/tools/build_dll.sh /path/to/TW_FreeCamera to build and check the DLL.")
    if problems:
        say("")
        say("%d file(s) could not be patched: %s" % (len(problems), ", ".join(problems)))
        return 1
    say("")
    say("done%s" % (" (dry run: nothing written)" if dry else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
