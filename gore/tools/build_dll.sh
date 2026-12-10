#!/bin/sh
# Build the gore-enabled debug menu DLL in one command.
#
#   ZIG=/path/to/zig gore/tools/build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox
#
# What it does:
#   1. applies gore/patch/apply_gore_patch.py to the TW_FreeCamera checkout
#      (copies the gore sources in, adds the GORE rows to the menu, wires the
#      per-frame sync and the overlay into win_menu.cpp, extends build_menu.sh);
#   2. runs the checkout's FreeCam/menu/build_menu.sh against TestingSkybox,
#      which cross-compiles everything - the menu, the free camera and the
#      gore pack - into dist/dinput8.dll with zig;
#   3. audits the result: x64 PE, DirectInput8Create exported, and every gore
#      string present in the binary.
#
# Needs zig (https://ziglang.org, or `pip install ziglang` and a wrapper
# script around `python -m ziglang`) and a python3 with `pefile` for the
# audit (set PYTHON=/path/to/python if it is not the default python3).
# Tests run separately: python3 gore/tools/run_tests.py
set -e
cd "$(dirname "$0")/../.."

GORE_DIR=$(cd gore && pwd)
FC=${1:?usage: build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox}
SB=${2:?usage: build_dll.sh /path/to/TW_FreeCamera /path/to/TestingSkybox}
ZIG=${ZIG:-zig}

echo "== 1/3 patching the menu checkout"
${PYTHON:-python3} "$GORE_DIR/patch/apply_gore_patch.py" "$FC" --gore "$GORE_DIR"

echo "== 2/3 building"
(cd "$FC/FreeCam/menu" && ZIG="$ZIG" sh build_menu.sh "$SB")

DLL="$FC/FreeCam/menu/dist/dinput8.dll"
if [ ! -f "$DLL" ]; then
    echo "error: $DLL was not produced" >&2
    exit 1
fi

echo "== 3/3 auditing $DLL"
${PYTHON:-python3} - "$DLL" <<'EOF'
import sys
try:
    import pefile
except ImportError:
    sys.exit("audit needs pefile (pip install pefile)")
path = sys.argv[1]
pe = pefile.PE(path, fast_load=True)
if pe.FILE_HEADER.Machine != 0x8664:
    sys.exit(f"audit failed: machine {hex(pe.FILE_HEADER.Machine)}, want x64")
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"]])
exports = [e.name.decode() for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name]
if "DirectInput8Create" not in exports:
    sys.exit(f"audit failed: exports {exports}")
data = open(path, "rb").read()
for s in (b"Gore Pack", b"Dismemberment", b"Blood decals", b"Screen blood",
          b"Gore intensity", b"HealthComponent::ApplyHealthDamage",
          b"EvtEntityDied", b"SpawnDecals", b"original code restored"):
    if s not in data:
        sys.exit(f"audit failed: {s!r} missing from the DLL")
print(f"audit ok: x64, exports {exports}, {len(data)} bytes, gore present")
EOF

echo "== done: $DLL"
