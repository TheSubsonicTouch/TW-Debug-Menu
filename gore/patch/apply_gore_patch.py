#!/usr/bin/env python3
"""Put the GORE section into a TW_FreeCamera checkout.

    python3 apply_gore_patch.py /path/to/TW_FreeCamera [--gore DIR] [--dry-run]

What it does, in order:

  copy  the gore sources (core, menu rows, hooks, overlay, signatures) into
        FreeCam/menu/, so the checkout carries the whole feature;
  edit  FreeCam/menu/patched/menu_core.h    - Menu::findItem, the per-frame
        sync needs it (skipped when the attach patch already added it);
  edit  FreeCam/menu/patched/menu_core.cpp  - #include "gore_menu.h" and
        tw::gore::AddGoreRows(menu) after the last row;
  edit  FreeCam/menu/patched/win_menu.cpp   - the includes, SyncGoreRows at
        the top of renderFrame (and the early-out that must not starve the
        overlay), DrawOverlay before ImGui::Render();
  edit  FreeCam/menu/build_menu.sh          - the gore files in the copy
        list and in the compile list.

Every edit is context-checked and single-purpose, and the script is a no-op
the second time it is run. After it, ./build_menu.sh produces a
gore-enabled dinput8.dll.
"""
import argparse
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_GORE = os.path.normpath(os.path.join(HERE, ".."))

GORE_SOURCES = [
    "gore_core.h", "gore_core.cpp",
    "gore_menu.h", "gore_menu.cpp",
    "gore_hooks.h", "gore_hooks.cpp",
    "gore_overlay.h", "gore_overlay.cpp",
    "gore_signatures.h",
]


def load(path):
    with open(path, "rb") as f:
        return f.read()


def save(path, data, dry):
    if dry:
        return
    with open(path, "wb") as f:
        f.write(data)


def replace_once(data, old, new, what, dry):
    """Replace `old` exactly once. The file's own line ending wins: a CRLF
    checkout gets CRLF text back, an LF checkout stays LF."""
    if new in data:
        return data, False          # already applied
    i = data.find(old)
    if i < 0:
        i = data.find(old.replace(b"\n", b"\r\n"))
        if i < 0:
            sys.exit(f"error: anchor for {what} not found - wrong checkout or "
                     f"already modified by hand")
    if data.find(old, i + 1) >= 0 and data.find(old) == i:
        # only flag a genuine double match of the plain anchor
        if data.count(old) > 1:
            sys.exit(f"error: anchor for {what} matches twice; clean the file first")
    crlf = data.count(b"\r\n") * 2 > data.count(b"\n")
    nv = new.replace(b"\n", b"\r\n") if crlf else new
    print(f"  edit  {what}")
    return data[:i] + nv + data[i + len(old):], True


def insert_after(data, anchor, addition, what, dry):
    return replace_once(data, anchor, anchor + addition, what, dry)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("checkout", help="path to a TW_FreeCamera checkout")
    ap.add_argument("--gore", default=DEFAULT_GORE, help="path to the gore/ directory")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    menu_dir = os.path.join(args.checkout, "FreeCam", "menu")
    patched = os.path.join(menu_dir, "patched")
    for probe in (os.path.join(patched, "menu_core.cpp"),
                  os.path.join(patched, "win_menu.cpp"),
                  os.path.join(menu_dir, "build_menu.sh")):
        if not os.path.isfile(probe):
            sys.exit(f"error: {args.checkout} does not look like a TW_FreeCamera "
                     f"checkout ({probe} missing)")

    gore_dir = args.gore
    for f in GORE_SOURCES:
        if not os.path.isfile(os.path.join(gore_dir, f)):
            sys.exit(f"error: {gore_dir}/{f} missing")

    print(f"== gore patch -> {menu_dir}")

    # 1. copy the sources in
    for f in GORE_SOURCES:
        src = os.path.join(gore_dir, f)
        dst = os.path.join(menu_dir, f)
        if os.path.isfile(dst) and load(dst) == load(src):
            print(f"  copy  {f} (up to date)")
        else:
            print(f"  copy  {f}")
            if not args.dry_run:
                shutil.copyfile(src, dst)

    # 2. menu_core.h: findItem (the sync looks rows up by label)
    p = os.path.join(patched, "menu_core.h")
    data = load(p)
    if b"MenuItem* findItem" in data:
        print("  edit  menu_core.h findItem (already present)")
    else:
        anchor = b"    const std::vector<MenuItem>& items() const { return items_; }\n"
        addition = (
            b"\n"
            b"    // The row with this label, or nullptr. The gore rows' per-frame\n"
            b"    // sync needs it (same reason as the attach row's).\n"
            b"    MenuItem* findItem(const std::string& label) {\n"
            b"        for (MenuItem& it : items_)\n"
            b"            if (it.label == label) return &it;\n"
            b"        return nullptr;\n"
            b"    }\n"
        )
        data, _ = insert_after(data, anchor, addition, "menu_core.h findItem", args.dry_run)
        save(p, data, args.dry_run)

    # 3. menu_core.cpp: the include and the rows
    p = os.path.join(patched, "menu_core.cpp")
    data = load(p)
    if b'"gore_menu.h"' not in data:
        data, _ = replace_once(
            data,
            b'#include "menu_core.h"',
            b'#include "menu_core.h"\n#include "gore_menu.h"',
            "menu_core.cpp include", args.dry_run)
        save(p, data, args.dry_run)
    else:
        print("  edit  menu_core.cpp include (already present)")

    data = load(p)
    if b"AddGoreRows" not in data:
        anchor = b"    menu.addItem(unlock);"
        addition = (
            b"\n"
            b"\n"
            b"    // Gore: the port of Zippy's Gore Mod: Enhanced - the pack and its\n"
            b"    // switches (dismemberment, blood decals, screen blood, intensity).\n"
            b"    tw::gore::AddGoreRows(menu);"
        )
        data, _ = insert_after(data, anchor, addition, "menu_core.cpp AddGoreRows", args.dry_run)
        save(p, data, args.dry_run)
    else:
        print("  edit  menu_core.cpp AddGoreRows (already present)")

    # 4. win_menu.cpp: includes, per-frame sync, overlay draw
    p = os.path.join(patched, "win_menu.cpp")
    data = load(p)
    if b'"gore_menu.h"' not in data:
        data, _ = replace_once(
            data,
            b'#include "win_menu.h"',
            b'#include "win_menu.h"\n#include "gore_menu.h"\n#include "gore_overlay.h"',
            "win_menu.cpp includes", args.dry_run)
        save(p, data, args.dry_run)
    else:
        print("  edit  win_menu.cpp includes (already present)")

    data = load(p)
    if b"SyncGoreRows" not in data:
        old = (b"    const bool hudOn = tw::game::FreeCamHudLines(probe, 1) > 0;\n"
               b"    if (!menuOn && !hudOn) return;")
        new = (b"    const bool hudOn = tw::game::FreeCamHudLines(probe, 1) > 0;\n"
               b"    // The gore overlay draws even with the menu closed, so it counts as\n"
               b"    // something to render too.\n"
               b"    if (!menuOn && !hudOn && !tw::gore::OverlayActive()) return;\n"
               b"    tw::gore::SyncGoreRows(g_menu);")
        data, _ = replace_once(data, old, new, "win_menu.cpp sync", args.dry_run)
        save(p, data, args.dry_run)
    else:
        print("  edit  win_menu.cpp sync (already present)")

    data = load(p)
    if b"DrawOverlay" not in data:
        old = (b"    renderHotkeyHud();\n"
               b"\n"
               b"    ImGui::Render();")
        new = (b"    renderHotkeyHud();\n"
               b"\n"
               b"    tw::gore::DrawOverlay();\n"
               b"\n"
               b"    ImGui::Render();")
        data, _ = replace_once(data, old, new, "win_menu.cpp overlay", args.dry_run)
        save(p, data, args.dry_run)
    else:
        print("  edit  win_menu.cpp overlay (already present)")

    # 5. build_menu.sh: copy list and compile list
    p = os.path.join(menu_dir, "build_menu.sh")
    data = load(p)
    if b"gore_core.cpp" not in data:
        anchor = b'cp freecam_game.h freecam_game.cpp input_block.h input_block.cpp "$OUT/src/"\n'
        addition = (b"cp gore_core.h gore_core.cpp gore_menu.h gore_menu.cpp \\\n"
                    b"   gore_hooks.h gore_hooks.cpp gore_overlay.h gore_overlay.cpp \\\n"
                    b"   gore_signatures.h \"$OUT/src/\"\n")
        data, _ = insert_after(data, anchor, addition, "build_menu.sh copy list", args.dry_run)

        anchor2 = b"src/freecam_game.cpp src/input_block.cpp src/imgui.cpp src/imgui_draw.cpp \\"
        addition2 = (b"\n         src/gore_core.cpp src/gore_menu.cpp src/gore_hooks.cpp "
                     b"src/gore_overlay.cpp \\")
        data, _ = insert_after(data, anchor2, addition2, "build_menu.sh compile list",
                               args.dry_run)
        save(p, data, args.dry_run)
    else:
        print("  edit  build_menu.sh (already present)")

    print("== done" + (" (dry run)" if args.dry_run else
                       "; now run FreeCam/menu/build_menu.sh to build the DLL"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
