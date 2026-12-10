#!/usr/bin/env python3
"""Audit gore/gore_signatures.h against a real TriadWars.exe.

The C++ hooks trust gore_signatures.h. This test trusts nothing: for every
entry in the header it re-runs the whole acceptance chain against the actual
executable - string present, LEA reference present, containing function from
.pdata, prologue bytes equal, stolen region cleanly decodable and position
independent, cross needle referenced from inside the function. If somebody
hand-edits the header, or the exe is a different build, this fails.

usage:
  python3 test_signatures.py [/path/to/TriadWars.exe]

Without a path it looks in the usual places (TW_EXE env var first).
"""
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
    """Returns list of dicts: name, needle, cross, rva, prologue(bytes), steal."""
    text = open(path).read()
    arrays = {}
    for m in re.finditer(
        r"const std::uint8_t (kPrologue_\w+)\[\] = \{([^}]*)\};", text
    ):
        name = m.group(1)
        vals = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", m.group(2))]
        arrays[name] = bytes(vals)
    sigs = []
    for m in re.finditer(
        r'\{\s*"([^"]+)",\s*"([^"]+)",\s*(nullptr|"[^"]*"),\s*'
        r"0x([0-9A-Fa-f]+),\s*(\d+),\s*(kPrologue_\w+),\s*(\d+)\s*\}",
        text,
    ):
        cross = m.group(3)
        sigs.append({
            "name": m.group(1),
            "needle": m.group(2),
            "cross": None if cross == "nullptr" else cross.strip('"'),
            "rva": int(m.group(4), 16),
            "prologueLen": int(m.group(5)),
            "array": m.group(6),
            "steal": int(m.group(7)),
            "prologue": arrays[m.group(6)],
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
        import bisect
        i = bisect.bisect_right(self.fstarts, va) - 1
        if i >= 0 and self.funcs[i][0] <= va < self.funcs[i][1]:
            return self.funcs[i]
        return None

    def find_string(self, s):
        needle = s.encode() + b"\0"
        hits = []
        i = 0
        while True:
            i = self.data.find(needle, i)
            if i < 0:
                break
            for n, v, vs, p, ps, c in self.secs:
                if p <= i < p + ps:
                    hits.append(v + i - p)
                    break
            i += 1
        return hits

    def lea_refs_to(self, target_va):
        refs = []
        for n, v, vs, p, ps, c in self.secs:
            if not (c & 0x20000000):
                continue
            blob = self.data[p:p + ps]
            j = 1
            while j + 6 <= len(blob):
                if blob[j] == 0x8D and (blob[j - 1] & 0xF0) == 0x40 and \
                        (blob[j + 1] & 0xC7) == 0x05:
                    disp = struct.unpack_from("<i", blob, j + 2)[0]
                    if v + j + 6 + disp == target_va:
                        refs.append(v + j - 1)
                j += 1
        return refs

    def contains_lea(self, func, needle_va):
        lo, hi = func
        for r in self.lea_refs_to(needle_va):
            if lo <= r < hi:
                return True
        return False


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
        check(len(prologue) == sig["prologueLen"],
              f"{name}: header prologue length {len(prologue)} != {sig['prologueLen']}")
        check(sig["steal"] >= 14, f"{name}: steal {sig['steal']} < 14-byte jump")
        check(sig["steal"] <= len(prologue),
              f"{name}: steal {sig['steal']} beyond prologue {len(prologue)}")

        # 1. string present
        hits = exe.find_string(sig["needle"])
        check(bool(hits), f"{name}: needle string {sig['needle']!r} present")

        # 2. RVA hint: bytes there equal the prologue
        off = exe.va2off(exe.base + sig["rva"])
        check(off is not None, f"{name}: RVA 0x{sig['rva']:X} in a section")
        if off is not None:
            check(exe.data[off:off + sig["prologueLen"]] == prologue,
                  f"{name}: prologue matches at RVA 0x{sig['rva']:X}")

        # 3. the string-scanned path lands on the same function
        found_starts = set()
        for hv in hits:
            for r in exe.lea_refs_to(hv):
                f = exe.func_of(r)
                if f and f[1] - f[0] >= 0x80:
                    foff = exe.va2off(f[0])
                    if exe.data[foff:foff + sig["prologueLen"]] == prologue:
                        found_starts.add(f[0])
        check(exe.base + sig["rva"] in found_starts,
              f"{name}: string scan finds RVA 0x{sig['rva']:X} "
              f"(candidates: {sorted(hex(x - exe.base) for x in found_starts)})")

        # 4. cross needle referenced from inside the function
        if sig["cross"]:
            chits = exe.find_string(sig["cross"])
            check(bool(chits), f"{name}: cross needle {sig['cross']!r} present")
            f = exe.func_of(exe.base + sig["rva"])
            ok = bool(f) and any(exe.contains_lea(f, cv) for cv in chits)
            check(ok, f"{name}: cross needle referenced from the function")

        # 5. stolen region decodes cleanly and is position independent
        foff = exe.va2off(exe.base + sig["rva"])
        stolen = exe.data[foff:foff + sig["steal"]]
        decoded = list(exe.md.disasm(stolen, sig["rva"]))
        check(sum(d.size for d in decoded) == sig["steal"],
              f"{name}: stolen {sig['steal']} bytes decode on instruction boundaries")
        reloc = True
        for i, b in enumerate(stolen):
            if b in (0xE8, 0xE9, 0xEB):
                reloc = False
            if b == 0x0F and i + 1 < len(stolen) and (stolen[i + 1] & 0xF0) == 0x80:
                reloc = False
        check(reloc, f"{name}: stolen bytes are position independent")

    print(f"{checks} check(s), {failures} failure(s)")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
