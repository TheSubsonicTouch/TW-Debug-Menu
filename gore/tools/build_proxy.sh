#!/bin/sh
# Build the gore-enabled dinput8 proxy DLL in one command.
#
#   gore/tools/build_proxy.sh
#
# Compiles gore_proxy.c + gore_tw.cpp + gore_hooks.cpp + gore_core.cpp into
# dist/dinput8.dll (x64, Windows): the dinput8 forwarder to dinput8_48.dll
# plus the full dismemberment runtime.  gore_menu.cpp / gore_overlay.cpp are
# intentionally NOT part of this build (no menu rows on the Build-48 pack;
# they belong to the test binaries).
#
# Needs zig (pip install ziglang) and python3 with pefile for the audit.
# Tests run separately: PYTHON=... python3 gore/tools/run_tests.py
set -e
cd "$(dirname "$0")/../.."

GORE_DIR=$(cd gore && pwd)
ZIGPY=${PYTHON:-python3}
OUT="$GORE_DIR/dist/dinput8.dll"
OBJDIR="$GORE_DIR/dist/obj"
mkdir -p "$GORE_DIR/dist" "$OBJDIR"

TARGET="-target x86_64-windows-gnu"

echo "== compiling"
"$ZIGPY" -m ziglang cc $TARGET -O2 \
    -I "$GORE_DIR" \
    -c "$GORE_DIR/gore_proxy.c" -o "$OBJDIR/gore_proxy.o"

"$ZIGPY" -m ziglang c++ $TARGET -O2 -std=c++17 \
    -I "$GORE_DIR" \
    -c "$GORE_DIR/gore_tw.cpp" -o "$OBJDIR/gore_tw.o"
"$ZIGPY" -m ziglang c++ $TARGET -O2 -std=c++17 \
    -I "$GORE_DIR" \
    -c "$GORE_DIR/gore_hooks.cpp" -o "$OBJDIR/gore_hooks.o"
"$ZIGPY" -m ziglang c++ $TARGET -O2 -std=c++17 \
    -I "$GORE_DIR" \
    -c "$GORE_DIR/gore_core.cpp" -o "$OBJDIR/gore_core.o"

echo "== linking $OUT"
"$ZIGPY" -m ziglang c++ $TARGET -shared -O2 \
    "$OBJDIR/gore_proxy.o" "$OBJDIR/gore_tw.o" \
    "$OBJDIR/gore_hooks.o" "$OBJDIR/gore_core.o" \
    "$GORE_DIR/dinput8.def" \
    -o "$OUT" \
    -lkernel32 -luser32

echo "== auditing $OUT"
"$ZIGPY" - "$OUT" <<'EOF'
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
exports = sorted(e.name.decode() for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name)
for want in ("DirectInput8Create", "DllCanUnloadNow", "DllGetClassObject"):
    if want not in exports:
        sys.exit(f"audit failed: export {want} missing; have {exports}")
data = open(path, "rb").read()
for s in (b"sdmod_gore_gib_", b"LoadBigFileIndex", b"gore: 7 detours installed",
          b"object-physical-prop-StreamedObject-SDMOD_GoreHead1",
          b"dinput8_48.dll"):
    if s not in data:
        sys.exit(f"audit failed: {s!r} missing from the DLL")
print(f"audit ok: x64, exports {exports}, {len(data)} bytes, gore present")
EOF

echo "== done: $OUT"
