"""Apply "Weather" (the snow page) to a FreeCam source checkout.

    python camera/patch/apply_weather_patch.py <menu tree> [<hooks tree>] [--dry-run]

The menu tree is the checkout whose FreeCam/menu holds the menu (TW_FreeCamera, or a build
tree's copy of it); its menu_core.cpp and win_menu.cpp are patched there, and the page's own
sources are copied in beside them. The hooks tree, when given, is the checkout whose root
holds game_hooks.cpp/.h (TestingSkybox): the engine weather's one function goes there. Given
one tree, both must be in it.

Writes into <checkout>/FreeCam/menu (the debug menu build, the one that is shipped as
dinput8.dll):

    weather_core.h/.cpp   new      the presets, the flakes, the shader, and the page's model
    weather_menu.cpp      new      the page, its typing keys, and the snow over the frame

and patches four of the menu's own files in place:

    menu_core.cpp   the page's rows, built with the rest of the menu
    win_menu.cpp    the fall's clock, the drawing, and the page's typed keys
    game_hooks.cpp  the engine's weather writes, turning the sun down under a fall
    game_hooks.h    the two calls the page makes into it

The insertions are anchored on lines that are in the published sources, so a checkout that
already has them is recognised by its own text and skipped rather than patched twice.
Anything that does not apply cleanly is reported and left alone: this never writes a file
it could not put together, and --dry-run writes nothing at all. It prints the one line
build_menu.sh needs for the new sources (see camera/docs/INTEGRATION.md).
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# The page's one call into the engine weather, at the top of game_hooks.cpp where the other
# forward declarations live (see the comment at its use: the unlock patch rewrites a whole
# function there and keeps only the head above it).
# new file -> where it goes, relative to <checkout>/FreeCam/menu
COPY = {
    os.path.join(HERE, "weather_core.h"): "weather_core.h",
    os.path.join(HERE, "weather_core.cpp"): "weather_core.cpp",
    os.path.join(HERE, "weather_menu.cpp"): "weather_menu.cpp",
}

# (file, the anchor line, the lines to put after it, a name only the patched file has). The
# name is how a checkout that was patched before is recognised: the anchor is still there on
# a second run, so the anchor alone cannot tell them apart.
INSERTS = [
    # ---- the page's rows, with the rest of the menu -----------------------------------
    # After the menu's own "Weather" preset row, which is the same subject: the game's
    # weather stays where it is, and the page (the presets, the fall, the engine amount to
    # match) is the section under it. The anchor is that row's own line, in the published
    # source whatever else has been applied to it, so the page needs none of the others.
    ("menu_core.cpp",
     '    menu.addItem(makeSelector("Weather", hooks.weatherPresets, hooks.setWeather));',
     ["",
      "    // The Weather page: the presets, the snow itself, and the engine weather to match.",
      "    tw::AddWeatherRows(menu);"],
     "tw::AddWeatherRows"),
    ("menu_core.cpp",
     '#include "menu_core.h"',
     ['#include "weather_core.h"'],
     '#include "weather_core.h"'),

    # ---- the page's own header, before this file's anonymous namespace ----------------
    # The header has to be above `namespace {`, or the page's prototypes land inside it.
    ("win_menu.cpp",
     '#include "../menu_core.h"',
     ['#include "weather_core.h"'],
     '#include "weather_core.h"'),

    # ---- the fall's clock and the engine weather, first thing every presented frame ----
    # In hkPresent and not renderFrame, because renderFrame returns as soon as the menu is
    # shut and a snow set going keeps falling with the menu closed - the row that says so.
    ("win_menu.cpp",
     "HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {",
     ["    // The weather's own clock and its engine side, first thing every presented frame:",
      "    // the fall keeps falling with the menu closed, and the engine's amount is queued",
      "    // here for the game thread to write. ImGui's delta is the real time between",
      "    // frames, and TickWeather caps it, so a loading pause resumes the fall where it",
      "    // stopped instead of jumping it across the screen.",
      "    tw::TickWeather(ImGui::GetIO().DeltaTime);",
      "    pumpWeather();"],
     "tw::TickWeather(ImGui::GetIO().DeltaTime);"),

    # ---- the drawing: after NewFrame (the draw lists exist then), before the menu's
    # window goes into them, so the flakes are over the game and under the menu ----------
    ("win_menu.cpp",
     "    ImGui::NewFrame();",
     ["",
      "    // The weather page's snow, over the game's frame and behind the menu's window.",
      "    tw::DrawSnow();"],
     "tw::DrawSnow"),

    # ---- the page's typed numbers ----------------------------------------------------
    ("win_menu.cpp",
     "bool keyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }",
     ["",
      "// The Weather page's typed numbers: digits, a dot and Backspace, each edge-tested so a",
      "// held key types one character, and Enter or Escape to finish. Called from pollInput",
      "// while a number row is being typed into, before the menu's own key handling.",
      "void pollWeatherTyping() {",
      "    static bool digits[10] = {}, pad[10] = {}, dot = false, back = false,",
      "                take = false, drop = false;",
      "    if (!tw::WeatherTyping()) return;",
      "    for (int d = 0; d < 10; ++d) {",
      "        const bool down = (GetAsyncKeyState('0' + d) & 0x8000) != 0;",
      "        if (down && !digits[d]) tw::WeatherKey('0' + d);",
      "        digits[d] = down;",
      "        const bool pdown = (GetAsyncKeyState(VK_NUMPAD0 + d) & 0x8000) != 0;",
      "        if (pdown && !pad[d]) tw::WeatherKey('0' + d);",
      "        pad[d] = pdown;",
      "    }",
      "    const bool dotDown = (GetAsyncKeyState(VK_OEM_PERIOD) & 0x8000) != 0;",
      "    if (dotDown && !dot) tw::WeatherKey(VK_OEM_PERIOD);",
      "    dot = dotDown;",
      "    const bool backDown = (GetAsyncKeyState(VK_BACK) & 0x8000) != 0;",
      "    if (backDown && !back) tw::WeatherKey(VK_BACK);",
      "    back = backDown;",
      "    const bool takeDown = (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;",
      "    if (takeDown && !take) tw::WeatherKey(VK_RETURN);",
      "    take = takeDown;",
      "    const bool dropDown = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;",
      "    if (dropDown && !drop) tw::WeatherKey(VK_ESCAPE);",
      "    drop = dropDown;",
      "}",
      ""],
     "pollWeatherTyping"),
    ("win_menu.cpp",
     "    if (edge(keyDown(VK_INSERT), kInsert))",
     ["    // While a Weather number is being typed into, the digits and Backspace are the page's",
      "    // and the menu's own handling is skipped, so the selection does not move under the",
      "    // caret and Enter cannot be read twice.",
      "    pollWeatherTyping();",
      "    if (tw::WeatherTyping()) return;",
      ""],
     "pollWeatherTyping();"),

    # ---- the engine weather, on the game thread, through the menu's own job queue ------
    # A weather write is a write into the game's memory, and the menu's rule for those is
    # the queue: the page asks, the game thread writes (see the queue's own comment). The
    # pump sits in this file's own anonymous namespace, beside the queue it pushes to; it
    # opens no namespace of its own, which would shadow every `tw::` below it.
    ("win_menu.cpp",
     "    JobInvincible, JobHudHidden, JobTimeOfDay, JobLevel, JobShader,",
     ["    JobWeatherAmount,"],
     "JobInvincible, JobHudHidden, JobTimeOfDay, JobLevel, JobShader, JobWeatherAmount,"),
    ("win_menu.cpp",
     "    case JobWeather:      g_menu.setStatus(tw::game::SetWeather(j.text)); break;",
     ["    case JobWeatherAmount: g_menu.setStatus(tw::game::SetWeatherAmount(j.value)); break;"],
     "case JobWeatherAmount:"),
    ("win_menu.cpp",
     "void drainJobs() {",
     ["// The Weather page's engine side: the amount its presets ask for, on the game thread as",
      "// a job rather than written here. Called once a frame from the present hook, and only",
      "// queues anything when the page's weather actually changed.",
      "void pumpWeather() {",
      "    float amount = 0.0f;",
      "    if (!tw::WeatherTakeEngineAmount(amount)) return;",
      "    pushJob(Job{JobWeatherAmount, std::string(), amount, false});",
      "}",
      ""],
     "pumpWeather() {", "before"),

    # ---- the engine's weather, in the half that already writes it ---------------------
    # game_hooks.cpp's SetWeather writes the three floats; the page's amount is the same
    # write, from the same place, so it goes beside it rather than duplicating it. The block
    # is a function of its own, so it goes BEFORE SetWeather's header (after would be inside
    # it), and the header is matched from the start of a line: a mention of the call inside
    # another function is not the function.
    ("game_hooks.cpp",
     "std::string SetWeather(const std::string& preset) {",
     ["std::string SetWeatherAmount(float amount) {",
      "    void* obj = Fn<WeatherGet>(kWeatherGetterFn)();",
      "    if (!obj) return \"Weather failed: not ready\";",
      "",
      "    // the same three floats weather_set_amount (0x5766a0) writes, clamped to [0,2] by",
      "    // the game itself - see SetWeather below, which writes one number for a preset",
      "    if (amount < 0.0f) amount = 0.0f;",
      "    if (amount > 2.0f) amount = 2.0f;",
      "    auto* p = static_cast<uint8_t*>(obj);",
      "    *reinterpret_cast<float*>(p + 0x34) = amount;",
      "    *reinterpret_cast<float*>(p + 0x38) = amount;",
      "    *reinterpret_cast<float*>(p + 0x3c) = amount;",
      "    TW_Log(\"Weather: amount=%.2f obj=%p\", amount, obj);",
      "    return \"Weather: amount set\";",
      "}",
      ""],
     "SetWeatherAmount", "before"),
    ("game_hooks.h",
     "std::string SetWeather(const std::string& preset);",
     ["",
      "// Sets the weather amount directly (0..2), for a caller that has its own numbers - the",
      "// Weather page's presets. Same write as SetWeather's, one number instead of a name.",
      "std::string SetWeatherAmount(float amount);"],
     "SetWeatherAmount"),
]



def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    args = [a for a in argv[1:] if not a.startswith("--")]
    dry = "--dry-run" in argv
    checkout = os.path.abspath(args[0])
    hooks_tree = os.path.abspath(args[1]) if len(args) > 1 else None
    # The page's two sources go with the menu (TW_FreeCamera's FreeCam/menu), but the files
    # they are wired into - menu_core.cpp and win_menu.cpp - are TestingSkybox's, which a
    # full build tree puts in the same folder. Accept either tree, or one tree holding both.
    menu = os.path.join(checkout, "FreeCam", "menu")
    if not os.path.isdir(menu):
        menu = checkout
    if not os.path.isdir(menu):
        print("%s holds neither FreeCam/menu nor the menu's sources" % checkout)
        return 2

    # game_hooks lives in TestingSkybox's root, which a full build tree keeps beside the
    # menu's sources; look in the tree it was given, then in the menu's own.
    hooks_dir = None
    for base in ([hooks_tree] if hooks_tree else []) + [checkout, menu, os.path.join(checkout, "FreeCam")]:
        if os.path.isfile(os.path.join(base, "game_hooks.cpp")):
            hooks_dir = base
            break

    written, skipped, problems = [], [], []

    patched_dir = os.path.join(menu, "patched")
    into_patched = os.path.isdir(patched_dir)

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

    def patch_file(name, inserts, base, after_includes=False):
        path = os.path.join(base, name)
        if not os.path.isfile(path):
            problems.append("%s: not found in %s" % (name, base))
            return
        with open(path, "r", encoding="utf-8", newline="") as f:
            text = f.read()
        eol = "\r\n" if "\r\n" in text else "\n"
        changed = 0
        if after_includes and "WeatherAmountDecl" not in text:
            # the last line starting with #include, and the block goes after it
            lines = text.split(eol)
            last = -1
            for i, line in enumerate(lines):
                if line.startswith("#include"):
                    last = i
            if last < 0:
                problems.append("%s: no include block to put the weather call after" % name)
            else:
                block = [""] + TW_WEATHER_DECL.strip().split("\n")
                lines[last + 1:last + 1] = block
                text = eol.join(lines)
                changed += 1
        for entry in inserts:
            anchor, lines, marker = entry[0], entry[1], entry[2]
            where = entry[3] if len(entry) > 3 else "after"
            if marker in text:
                continue                     # this one is already in
            if anchor not in text:
                problems.append("%s: could not find the line to put %r after" % (name, marker))
                continue
            block = eol.join([""] + lines) + eol if lines else ""
            # the anchor has to be the start of a line, not a mention of it inside another
            # function; the first such occurrence is the one the block goes after
            at = -1
            search = 0
            while True:
                i = text.find(anchor, search)
                if i < 0:
                    break
                if i == 0 or text[i - 1] == "\n":
                    at = i
                    break
                search = i + 1
            if at < 0:
                problems.append("%s: the line to put %r after is only a mention of it"
                                % (name, marker))
                continue
            if where == "before":
                text = text[:at] + block.lstrip("\r\n") + text[at:]
            else:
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

    def for_file(name):
        return [e[1:] for e in INSERTS if e[0] == name]

    # menu_core.cpp and win_menu.cpp are the menu's patched sources - the ones build_menu.sh
    # copies out of FreeCam/menu/patched/ - so that is where the wiring goes when it is there,
    # and the folder itself in a tree that builds straight from it (a bare TestingSkybox copy).
    wiring = patched_dir if into_patched else menu
    patch_file("menu_core.cpp", for_file("menu_core.cpp"), wiring)
    patch_file("win_menu.cpp", for_file("win_menu.cpp"), wiring)
    if hooks_dir:
        # game_hooks.cpp's own extra prototypes go at its top, before anything the unlock
        # patch might replace: that patch rewrites one whole function and keeps the head
        # above it, and this page's call into the engine weather is not in that function.
        patch_file("game_hooks.cpp", for_file("game_hooks.cpp"), hooks_dir)
        patch_file("game_hooks.h", for_file("game_hooks.h"), hooks_dir)
    else:
        problems.append("game_hooks.cpp/.h: not found (the page's engine weather will not build; "
                        "build_dll.sh fetches them before this runs)")

    for w in written:
        print("  wrote  %s" % w)
    for s in skipped:
        print("  had    %s" % s)
    for p in problems:
        print("  PROBLEM %s" % p)

    if problems:
        print("\n%d problem(s); nothing was forced" % len(problems))
        return 1
    print("\nbuild_menu.sh: add src/weather_core.cpp and src/weather_menu.cpp to its source list")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
