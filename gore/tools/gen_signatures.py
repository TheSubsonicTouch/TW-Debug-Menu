#!/usr/bin/env python3
"""Generate gore_signatures.h from a real TriadWars.exe.

The gore hooks locate their three targets at runtime two ways: a fixed RVA hint for
the known build, and a string scan (find the function's own log string, find the
RIP-relative LEA that references it, take the containing function from .pdata). Both
paths are accepted only if the function's prologue bytes match what this script
extracts here, from the actual executable, at build time.

usage:
  python3 gen_signatures.py /path/to/TriadWars.exe -o gore_signatures.h
"""
import argparse
import os
import struct
import sys

try:
    import pefile
    import capstone
except ImportError:
    sys.exit("needs pefile and capstone (pip install pefile capstone)")

IMAGE_BASE = 0x140000000


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe")
    ap.add_argument("-o", "--out", default="gore_signatures.h")
    args = ap.parse_args()

    pe = pefile.PE(args.exe, fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    data = open(args.exe, "rb").read()
    secs = []
    for s in pe.sections:
        name = s.Name.rstrip(b"\0").decode()
        secs.append((name, base + s.VirtualAddress, s.Misc_VirtualSize,
                     s.PointerToRawData, s.SizeOfRawData, s.Characteristics))

    def va2off(va):
        for n, v, vs, p, ps, c in secs:
            if v <= va < v + max(vs, ps):
                o = va - v
                if o < ps:
                    return p + o
        return None

    # function bounds from .pdata
    funcs = []
    d = pe.OPTIONAL_HEADER.DATA_DIRECTORY[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXCEPTION"]]
    o = pe.get_offset_from_rva(d.VirtualAddress)
    for i in range(0, d.Size, 12):
        b, e, u = struct.unpack_from("<III", data, o + i)
        if b:
            funcs.append((base + b, base + e))
    funcs.sort()

    def func_of(va):
        import bisect
        starts = [f[0] for f in funcs]
        i = bisect.bisect_right(starts, va) - 1
        if i >= 0 and funcs[i][0] <= va < funcs[i][1]:
            return funcs[i]
        return None

    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True

    def cstr(va, maxlen=200):
        off = va2off(va)
        if off is None:
            return None
        e = data.find(b"\0", off, off + maxlen)
        if e < 0:
            return None
        s = data[off:e]
        if all(32 <= b < 127 for b in s):
            return s.decode("ascii")
        return None

    def find_string(s):
        needle = s.encode() + b"\0"
        hits = []
        i = 0
        while True:
            i = data.find(needle, i)
            if i < 0:
                break
            for n, v, vs, p, ps, c in secs:
                if p <= i < p + ps:
                    hits.append(v + i - p)
                    break
            i += 1
        return hits

    def find_lea_refs(target_va):
        """RIP-relative LEA instructions whose target is target_va."""
        refs = []
        for n, v, vs, p, ps, c in secs:
            if not (c & 0x20000000):  # IMAGE_SCN_MEM_EXECUTE
                continue
            blob = data[p:p + ps]
            i = 0
            while True:
                i = blob.find(b"\x8d", i)
                if i < 0:
                    break
                # opcode 8D with modrm rip-relative (mod=00 rm=101), optional REX before
                if i > 0 and (blob[i - 1] & 0xF0) == 0x40:
                    rex_at = i - 1
                    modrm = blob[i + 1] if i + 1 < len(blob) else 0
                    if (modrm & 0xC7) == 0x05 and i + 5 < len(blob):
                        disp = struct.unpack_from("<i", blob, i + 2)[0]
                        ins_end = v + i + 6
                        if ins_end + disp == target_va:
                            refs.append(v + rex_at)
                i += 1
        return refs

    def prologue_and_steal(func_va, want_steal_min=14):
        """Decode prologue instructions; pick a steal length >= 14 on an
        instruction boundary that is position-independent."""
        off = va2off(func_va)
        blob = data[off:off + 64]
        total = 0
        boundaries = []
        insns = []
        for ins in md.disasm(blob, func_va):
            insns.append((ins.address, ins.size, ins.bytes, ins.mnemonic, ins.op_str))
            total += ins.size
            boundaries.append(total)
            if total >= 40:
                break
        # steal: smallest boundary >= want_steal_min (14-byte absolute jump)
        steal = next((b for b in boundaries if b >= want_steal_min), None)
        if steal is None:
            raise SystemExit(f"{hex(func_va)}: prologue too short")
        stolen = data[va2off(func_va):va2off(func_va) + steal]
        # relocatability: no rel8/rel32 control transfer inside stolen bytes
        for i, byte in enumerate(stolen):
            if byte in (0xE8, 0xE9, 0xEB):
                raise SystemExit(f"{hex(func_va)}: stolen bytes contain relative jump at +{i}")
        # decode the stolen region standalone to prove boundaries are clean
        decoded = list(md.disasm(stolen, func_va))
        if sum(d.size for d in decoded) != steal:
            raise SystemExit(f"{hex(func_va)}: stolen bytes do not decode cleanly")
        return steal, stolen, insns

    # --- the three hooks -----------------------------------------------------
    hooks = [
        dict(name="ApplyHealthDamage",
             needle="HealthComponent::ApplyHealthDamage",
             cross=None,
             comment="HealthComponent::ApplyHealthDamage: every point of damage enters "
                     "here (4 call sites), severity 0/1/2 is computed from it, and the "
                     "lethal path calls SetHealth."),
        dict(name="SetHealth",
             needle="EvtEntityDied",
             cross="EVT_ENTITY_DEATH",
             comment="HealthComponent::SetHealth: clamps the new health, flips the dead "
                     "flag at +0x78 and posts UFG::EvtEntityDied - the exact moment "
                     "someone dies."),
        dict(name="SpawnDecals",
             needle="SpawnDecals",
             cross=None,
             comment="Render decal spawner: builds a decal descriptor from the hit "
                     "object's state and hands it to the decal manager. The game's own "
                     "blood/wound decals go through here."),
    ]

    out = []
    out.append("// gore_signatures.h - GENERATED by gore/tools/gen_signatures.py from a")
    out.append("// real TriadWars.exe. Do not edit by hand: re-run the generator.")
    out.append("//")
    out.append("// Every field below was read out of the executable the mod was built")
    out.append("// against. The runtime accepts a hook only when the bytes at the")
    out.append("// candidate function still match kPrologue, so a different game build")
    out.append("// disables the affected hook instead of patching the wrong place.")
    out.append("#pragma once")
    out.append("")
    out.append("#include <cstddef>")
    out.append("#include <cstdint>")
    out.append("")
    out.append("namespace tw {")
    out.append("namespace gore {")
    out.append("")
    out.append("struct Signature {")
    out.append("    const char* name;          // log label")
    out.append("    const char* needle;        // ASCII string unique to the function")
    out.append("    const char* crossNeedle;   // second string that must be referenced")
    out.append("                             // from inside the function (or nullptr)")
    out.append("    std::uint32_t rvaHint;     // known-build RVA (0 = none)")
    out.append("    std::uint32_t prologueLen; // bytes that must match")
    out.append("    const std::uint8_t* prologue;")
    out.append("    std::uint32_t stealLen;    // whole instructions redirected to the detour")
    out.append("};")
    out.append("")

    arrays = []
    sig_entries = []

    for h in hooks:
        # locate by needle: string -> LEA refs -> containing function -> prologue check
        str_hits = find_string(h["needle"])
        if not str_hits:
            raise SystemExit(f"{h['name']}: string {h['needle']!r} not found")
        func_va = None
        refs = []
        for sv in str_hits:
            refs += find_lea_refs(sv)
        # The needle is also referenced from a tiny name-registration thunk; the real
        # function is the largest hookable candidate that references it.
        best_size = 0
        for r in refs:
            f = func_of(r)
            if not f:
                continue
            if f[1] - f[0] < 0x80:
                continue  # name thunk, not the implementation
            try:
                prologue_and_steal(f[0])
            except SystemExit:
                continue
            if f[1] - f[0] > best_size:
                best_size = f[1] - f[0]
                func_va = f[0]
        if func_va is None:
            raise SystemExit(f"{h['name']}: no hookable function referencing {h['needle']!r}")

        # optional cross-needle: referenced by an LEA inside the function body
        if h["cross"]:
            cross_ok = False
            for cv in find_string(h["cross"]):
                for r in find_lea_refs(cv):
                    if func_va <= r < func_va + 0x1000:
                        cross_ok = True
                        break
                if cross_ok:
                    break
            if not cross_ok:
                raise SystemExit(f"{h['name']}: cross needle {h['cross']!r} not referenced "
                                 f"from {hex(func_va)}")

        steal, stolen, insns = prologue_and_steal(func_va)
        rva = func_va - base

        hexbytes = ", ".join(f"0x{b:02X}" for b in stolen)
        arr = f"kPrologue_{h['name']}"
        arrays.append(f"// {h['name']} @ RVA 0x{rva:X} - first {steal} bytes "
                      f"({len(insns)} instructions)")
        arrays.append(f"const std::uint8_t {arr}[] = {{ {hexbytes} }};")
        arrays.append("")

        sig_entries.append(
            f'    {{ "{h["name"]}", "{h["needle"]}", '
            f'{"nullptr" if not h["cross"] else chr(34) + h["cross"] + chr(34)}, '
            f"0x{rva:X}, {steal}, {arr}, {steal} }},"
        )
        print(f"{h['name']}: RVA 0x{rva:X} steal={steal} refs={len(refs)} "
              f"prologue={stolen.hex()}")

    out.extend(arrays)
    out.append("// See gore_hooks.cpp for what each hook does with the game.")
    out.append("const Signature kSignatures[] = {")
    out.extend(sig_entries)
    out.append("};")
    out.append("")
    out.append("constexpr std::size_t kSignatureCount =")
    out.append("    sizeof(kSignatures) / sizeof(kSignatures[0]);")
    out.append("")
    out.append("}  // namespace gore")
    out.append("}  // namespace tw")
    out.append("")

    with open(args.out, "w") as f:
        f.write("\n".join(out))
    print(f"wrote {args.out}")


if __name__ == "__main__":
    main()
