#!/usr/bin/env python3
"""Round-trip tests for the TC01& container codec.

Builds a SYNTHETIC TC01& container and cross-checks mission_skip.py against a
small independent re-implementation written from the container spec (see the
codec header comment in mission_skip.py). Nothing here touches a real save,
and no real save sample is committed to the repo - the codec is confirmed
against real profiles offline with `mission_skip.py --verify`.

    python tests/test_tc01_codec.py
"""
import importlib.util
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PACK = os.path.dirname(HERE)

spec = importlib.util.spec_from_file_location("mission_skip", os.path.join(PACK, "mission_skip.py"))
ms = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ms)

# ---------------------------------------------------------------------------
# independent re-implementation (spec-level; do not call mission_skip internals)
# ---------------------------------------------------------------------------

KEY = bytes([
    0x37, 0x0c, 0x43, 0xb9, 0x91, 0xc9, 0x8c, 0x6c,
    0xe5, 0x6f, 0x9d, 0x69, 0xb4, 0xc7, 0x20, 0xd0,
    0x81, 0xae, 0x0d, 0x93, 0xe9, 0xb5, 0x65, 0x6e,
    0xb2, 0xf2, 0x11, 0x7c, 0x74, 0xe8, 0x36, 0xd8,
])


def crc32_mpeg2(data):
    crc = 0xffffffff
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) ^ 0x04c11db7) & 0xffffffff
            else:
                crc = (crc << 1) & 0xffffffff
    return crc


def crypt(data, nonce, decrypt):
    pc = bin(nonce).count("1")
    out = bytearray()
    S = 0
    for i, byte in enumerate(data):
        f = (KEY[(pc + i) & 0x1f] + KEY[S & 0x1f] + i) & 0xff
        p = byte ^ f
        out.append(p)
        S = (S + (p if decrypt else byte)) & 0xff
    return bytes(out)


def make_container(mission, nonce, payload, trailer=None):
    nonce_bytes = struct.pack("<Q", nonce)
    total = 0x34 + len(payload) + 4
    head = (b"TC01&" + b"\x00\x07\x00" + nonce_bytes
            + mission.encode("ascii").ljust(0x20, b"\x00")
            + struct.pack("<I", total))
    ct = crypt(payload, nonce, decrypt=False)
    if trailer is None:
        trailer = struct.pack("<I", crc32_mpeg2(payload))
    return head + ct + trailer


PAYLOAD = b"\x00" * 7 + b"\x60\x11\x00\x00\x02\x00\x00\x00" + b"synthetic mission payload!" * 12


def check(cond, label):
    print("  [%s] %s" % ("PASS" if cond else "FAIL", label))
    return 0 if cond else 1


def main():
    failures = 0

    print("sym() is CRC-32/MPEG-2 (check value against the catalogue)")
    failures += check(ms.sym("123456789") == 0x0376e6e7, "sym('123456789') == 0x0376e6e7")
    failures += check(ms.sym(PAYLOAD) == crc32_mpeg2(PAYLOAD), "sym(bytes) == independent CRC")

    mission = "Intro - Synthetic Mission"
    nonce = 0x01dd81f2d0c568d0
    blob = make_container(mission, nonce, PAYLOAD)

    print("\nbyte list round trip")
    bytelist = ",".join(str(b) for b in blob)
    enc, image = ms._decode_container(bytelist)
    failures += check(enc == "bytelist", "decode detects the byte-list encoding")
    failures += check(image[:5] == b"TC01&", "image keeps the TC01& magic")
    failures += check(image[0x10:0x30].split(b"\x00", 1)[0].decode() == mission, "mission name survives decode")
    failures += check(image[0x34:-4] == PAYLOAD, "payload comes out decrypted")
    recoded = ms._encode_container(enc, image)
    failures += check(recoded == bytelist, "decode -> re-encode is byte-identical")

    print("\nbase64 round trip (same container, base64 framing)")
    import base64
    b64 = base64.b64encode(blob).decode("ascii")
    enc2, image2 = ms._decode_container(b64)
    failures += check(enc2 == "base64", "base64 framing detected")
    failures += check(ms._encode_container(enc2, image2) == b64, "base64 re-encode byte-identical")

    print("\nstructural verification")
    info = ms.tc01_probe(blob)
    failures += check(info["crc_ok"], "CRC trailer matches (stored == computed)")
    failures += check(info["pc"] == bin(nonce).count("1"), "nonce popcount")

    bad_crc = bytearray(blob)
    bad_crc[-1] ^= 0x01
    try:
        ms.tc01_probe(bytes(bad_crc), strict=True)
        failures += check(False, "corrupt CRC detected")
    except ms.SkipNotReady:
        failures += check(True, "corrupt CRC detected")
    bad_len = bytearray(blob)
    struct.pack_into("<I", bad_len, 0x30, len(blob) + 1)
    try:
        ms.tc01_probe(bytes(bad_len))
        failures += check(False, "corrupt length field detected")
    except ms.SkipNotReady:
        failures += check(True, "corrupt length field detected")
    bad_magic = b"TC02&" + blob[5:]
    try:
        ms.tc01_probe(bad_magic)
        failures += check(False, "bad magic detected")
    except ms.SkipNotReady:
        failures += check(True, "bad magic detected")

    print("\nedit + re-encode still verifies")
    enc3, image3 = ms._decode_container(bytelist)
    edited = bytearray(image3)
    edited[0x40] ^= 0x01                         # flip one payload byte in place
    new_value = ms._encode_container(enc3, bytes(edited))
    new_raw = bytes(int(x) for x in new_value.split(","))
    info2 = ms.tc01_probe(new_raw)
    failures += check(info2["crc_ok"], "CRC recomputed and consistent after edit")
    enc4, image4 = ms._decode_container(new_value)
    failures += check(image4[0x40] == image3[0x40] ^ 0x01, "edit persisted through re-encode")
    failures += check(ms._encode_container(enc4, image4) == new_value, "second round trip byte-identical")

    print()
    if failures:
        print("test_tc01_codec: %d FAILURE(S)" % failures)
        return 1
    print("test_tc01_codec: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
