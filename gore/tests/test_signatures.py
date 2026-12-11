#!/usr/bin/env python3
"""Audit gore/gore_signatures.h against a real TriadWars.exe.

The C++ hooks trust gore_signatures.h. This test trusts nothing: for every
HookSig in the header it re-runs the acceptance chain against the actual
executable - the RVA lands on a .pdata function start, the prologue bytes are
equal, the stolen region decodes cleanly on instruction boundaries and is
position independent (no relative calls/jumps inside the patched span). If
somebody hand-edits the header, or the exe is a different build, this fails.

usage:
  python3 test_signatures.py [/path/to/TriadWars.exe]

Without a path it looks in the usual places (TW_EXE env var first).
"""
import bisect
import os
import re
import struct
import sys

try:
    import pefile
    import capstone
except ImportError:
    sys.exit("needs pefile and capstone (pip install pefile capstone)")

HERE = os.path.dirname(os.path.abspath(__file__))
GORE = os.path.normpath(os.path.join(HERE, ".."))
REPO = os.path.normpath(os.path.join(GORE, ".."))

DEFAULT_SEARCH = [
    os.environ.get("TW_EXE", ""),
    os.path.join(REPO, "gore", "tests", "data", "TriadWars.exe"),
    os.path.join(REPO, "reverse", "exe", "TriadWars.exe"),
    os.path.join(REPO, "extracted", "TriadWars.exe"),
]


def find_exe(argv):
    if len(argv) > 1:
        return argv[1]
    for p in DEFAULT_SEARCH:
        if p and os.path.isfile(p):
            return p
    return None


def parse_header(path):
    """Returns list of dicts: name, rva, prologue(bytes), steal."""
    text = open(path).read()
    arrays = {}
    for m in re.finditer(
        r"inline const unsigned char (k\w+Prologue)\[(\d+)\] = \{([^}]*)\};", text
    ):
        name = m.group(1)
        declared = int(m.group(2))
        vals = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", m.group(3))]
        assert len(vals) == declared, f"{name}: {len(vals)} bytes, declared {declared}"
        arrays[name] = bytes(vals)
    sigs = []
    for m in re.finditer(
        r"const HookSig (kSig\w+)\{(0x[0-9A-Fa-f]+), (k\w+Prologue), (\d+),\s*"
        r'"([^"]+)"\};',
        text,
    ):
        sigs.append({
            "var": m.group(1),
            "rva": int(m.group(2), 16),
            "array": m.group(3),
            "steal": int(m.group(4)),
            "name": m.group(5),
            "prologue": arrays[m.group(3)],
        })
    if not sigs:
        sys.exit(f"{path}: no signatures parsed")
    return sigs


class Exe:
    def __init__(self, path):
        self.path = path
        self.pe = pefile.PE(path, fast_load=True)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.data = open(path, "rb").read()
        self.secs = []
        for s in self.pe.sections:
            self.secs.append((
                s.Name.rstrip(b"\0").decode(errors="replace"),
                self.base + s.VirtualAddress,
                s.Misc_VirtualSize,
                s.PointerToRawData,
                s.SizeOfRawData,
                s.Characteristics,
            ))
        funcs = []
        d = self.pe.OPTIONAL_HEADER.DATA_DIRECTORY[
            pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXCEPTION"]]
        o = self.pe.get_offset_from_rva(d.VirtualAddress)
        for i in range(0, d.Size, 12):
            b, e, u = struct.unpack_from("<III", self.data, o + i)
            if b:
                funcs.append((self.base + b, self.base + e))
        funcs.sort()
        self.funcs = funcs
        self.fstarts = [f[0] for f in funcs]
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)

    def va2off(self, va):
        for n, v, vs, p, ps, c in self.secs:
            if v <= va < v + max(vs, ps):
                o = va - v
                if o < ps:
                    return p + o
        return None

    def func_of(self, va):
        i = bisect.bisect_right(self.fstarts, va) - 1
        if i >= 0 and self.funcs[i][0] <= va < self.funcs[i][1]:
            return self.funcs[i]
        return None


def main():
    exe_path = find_exe(sys.argv)
    if not exe_path:
        print("TriadWars.exe not found; pass its path or set TW_EXE")
        return 2
    header = os.path.join(GORE, "gore_signatures.h")
    if not os.path.isfile(header):
        print(f"{header} missing")
        return 2

    sigs = parse_header(header)
    exe = Exe(exe_path)
    print(f"auditing {len(sigs)} signature(s) against {exe_path}")

    checks = failures = 0

    def check(cond, msg):
        nonlocal checks, failures
        checks += 1
        if not cond:
            failures += 1
            print(f"FAIL  {msg}")

    for sig in sigs:
        name = sig["name"]
        prologue = sig["prologue"]
        steal = sig["steal"]
        check(len(prologue) >= steal,
              f"{name}: prologue {len(prologue)} bytes shorter than steal {steal}")
        check(steal >= 14, f"{name}: steal {steal} < 14-byte jump")
        check(steal <= 24, f"{name}: steal {steal} > 24-byte trampoline window")

        # 1. RVA lands on a .pdata function start
        va = exe.base + sig["rva"]
        f = exe.func_of(va)
        check(f is not None and f[0] == va,
              f"{name}: RVA 0x{sig['rva']:X} is a pdata function start")

        # 2. bytes at RVA equal the header prologue
        off = exe.va2off(va)
        check(off is not None, f"{name}: RVA 0x{sig['rva']:X} in a section")
        if off is not None:
            check(exe.data[off:off + len(prologue)] == prologue,
                  f"{name}: prologue matches at RVA 0x{sig['rva']:X}")

            # 3. stolen region decodes on instruction boundaries
            stolen = exe.data[off:off + steal]
            decoded = list(exe.md.disasm(stolen, sig["rva"]))
            check(sum(d.size for d in decoded) == steal,
                  f"{name}: stolen {steal} bytes decode on instruction boundaries")

            # 4. stolen bytes are position independent (no rel branches)
            reloc = True
            for i, b in enumerate(stolen):
                if b in (0xE8, 0xE9, 0xEB):
                    reloc = False
                if b == 0x0F and i + 1 < len(stolen) and (stolen[i + 1] & 0xF0) == 0x80:
                    reloc = False
            check(reloc, f"{name}: stolen bytes are position independent")

            # 5. instruction after the patch span is a valid start: the byte
            #    at rva+steal must not be in the middle of the first stolen
            #    instruction chain (implied by 3) - plus a spot check that the
            #    whole prologue region decodes at least to steal+1 bytes.
            more = list(exe.md.disasm(exe.data[off:off + len(prologue)], sig["rva"]))
            check(sum(d.size for d in more) == len(prologue),
                  f"{name}: full prologue {len(prologue)} bytes decode cleanly")

    print(f"{checks} check(s), {failures} failure(s)")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
