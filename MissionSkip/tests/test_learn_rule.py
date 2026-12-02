#!/usr/bin/env python3
"""Tests for the learned-mission-completion rule.

Builds a synthetic TC01& image with the confirmed flag-region layout, then
'teaches' it the diff between a pre-completion and a post-completion run of
the same mission and applies it back. No real save data is used here.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import mission_skip as ms

PAYLOAD_FRAME_PAYLOAD = 0x100          # frame offset, payload-relative
H_A, H_B, H_DONE, H_NEW = 0x11111111, 0x22222222, 0xdea11000, 0x99abcdef
NONCE = 0x0123456789ABCDEF

def build_payload(counter, vehicle_ptr, group1, group2, final_anchor, final_hashes):
    pt = bytearray(PAYLOAD_FRAME_PAYLOAD)
    struct.pack_into("<I", pt, 0x64, counter)         # MissionsCompleted (records region)
    struct.pack_into("<Q", pt, 0x80, vehicle_ptr)      # e.g. vehicle pointer (records region)
    tail = bytearray(ms._FRAME_HEAD)
    filler = b"\x00\x00\x00\x00\x01\x00\x00\x00"        # 00 00 00 00 01 00 00 00
    for hashes in (group1, group2):
        tail += struct.pack("<I", len(hashes))
        tail += b"".join(struct.pack("<I", h) for h in hashes)
        tail += struct.pack("<I", 1)
        tail += filler
    tail += struct.pack("<I", 1)                       # FINAL marker
    tail += struct.pack("<I", final_anchor)
    tail += struct.pack("<I", len(final_hashes))
    for h in final_hashes:
        tail += struct.pack("<II", h, 1)
    return bytes(pt + tail)

def build_image(mission, payload, counter=1):
    # fixup table: slot pointing at the FINAL section start, and at EOF;
    # both shift when the tail grows, like the real samples
    frame_img = PAYLOAD_FRAME_PAYLOAD + ms.PAYLOAD_BASE
    # compute positions of the final section start and payload end
    pt_len = len(payload)
    final_start = pt_len - (4 * (len(final_hashes_final) * 2 + 3))
    # easier: locate by re-parsing with the module itself
    image = b"TC01&\x26\x00\x07" + struct.pack("<Q", NONCE) + mission.encode("ascii").ljust(32, b"\x00") + b"\x00" * 4 + payload + b"\x00" * 4
    # fill the fixup table with the correct absolute payload pointers
    parsed = ms.parse_flag_region(image)
    final_off = parsed["final"]["anchor_off"] - ms.PAYLOAD_BASE - 4
    entries = [(0, PAYLOAD_FRAME_PAYLOAD), (2, PAYLOAD_FRAME_PAYLOAD + 8), (3, PAYLOAD_FRAME_PAYLOAD + 0x10)]
    entries += [(0, 0)] * 8
    entries[-1] = (1, pt_len)
    entries[-2] = (6, final_off)
    for index, (first, second) in enumerate(entries):
        struct.pack_into("<II", image := bytearray(image), ms.PAYLOAD_BASE + index * 8, first, second)
    return bytes(image)

def final_hashes_of(image):
    return ms.parse_flag_region(image)["final"]["pairs"]

def check(label, condition):
    status = "PASS" if condition else "FAIL"
    print("  [%s] %s" % (status, label))
    return bool(condition)

failures = 0
def report(label, condition):
    global failures
    if not check(label, condition):
        failures += 1

def main():
    global failures
    before_payload = build_payload(5, 0, [H_DONE], [H_A, H_B], 0, [H_A, H_B])
    global final_hashes_final
    final_hashes_final = [H_A, H_B]
    before = build_image("Test Mission One", before_payload)
    final_hashes_final = [H_A, H_B, H_NEW]
    after_payload = build_payload(6, 0xcafef00d, [H_DONE, H_NEW], [H_A, H_B, H_NEW], 0, [H_A, H_B, H_NEW])
    after = build_image("Test Mission Two", after_payload)

    print("parsing the synthetic flag region")
    pb = ms.parse_flag_region(before)
    pa = ms.parse_flag_region(after)
    report("before: 2 sections + final, counts 1/2/2",
           [s["count"] for s in pb["sections"]] == [1, 2] and pb["final"]["count"] == 2)
    report("after: counts 2/3/3",
           [s["count"] for s in pa["sections"]] == [2, 3] and pa["final"]["count"] == 3)
    report("frame is identical", pa["frame"] == pb["frame"] == PAYLOAD_FRAME_PAYLOAD + ms.PAYLOAD_BASE)

    print("learning the completion rule")
    rule = ms.learn_rule(before, after)
    report("mission names captured", rule["before_mission"] == "Test Mission One" and rule["after_mission"] == "Test Mission Two")
    report("frame recorded", rule["frame"] == pb["frame"])
    report("added hashes detected", "0x%08x" % H_NEW in rule["hashes_added"])
    report("record diffs found", len(rule["records"]) >= 2)

    print("applying it back")
    applied = ms.apply_rule(before, rule, "all")
    report("image becomes byte-identical to the taught after-image", applied == after)
    applied_pack = ms.tc01_pack_image(applied)
    info = ms.tc01_probe(applied_pack, strict=True)
    report("re-encoded blob verifies (CRC ok)", info["crc_ok"])
    report("mission advanced to the next one", info["mission"] == "Test Mission Two")
    applied_tut = ms.apply_rule(before, rule, "tutorials")
    tut_info = ms.tc01_probe(ms.tc01_pack_image(applied_tut), strict=True)
    report("tutorials-only mode does NOT bump the mission header",
           tut_info["mission"] == "Test Mission One" and tut_info["crc_ok"])
    report("tutorials-only still applies the flags",
           ms.parse_flag_region(applied_tut)["final"]["pairs"] == [H_A, H_B, H_NEW])

    print("refusal gates")
    try:
        other = ms.apply_rule(before, dict(rule, before_mission="Some Other Mission"), "all")
        report("rule for another mission refuses", False)
    except ms.SkipNotReady:
        report("rule for another mission refuses", True)
    tampered = bytearray(before)
    tampered[0x34 + 0x64] ^= 0xff          # the MissionsCompleted counter record
    try:
        ms.apply_rule(bytes(tampered), rule, "all")
        report("tampered record bytes refuse the whole apply", False)
    except ms.SkipNotReady:
        report("tampered record bytes refuse the whole apply", True)
    try:
        ms.apply_rule(before, {"format": 99}, "all")
        report("unknown rule format refuses", False)
    except ms.SkipNotReady:
        report("unknown rule format refuses", True)

    print("full skip_blobs round trip with the rule")
    value = ms._bytes_to_bytelist(ms.tc01_pack_image(before))
    state = {"gamestate": value, "gameplaystate": ""}
    out = ms.skip_blobs({"gamestate": value}, state, "all", rule=rule)
    new_value = out["gamestate"][0]
    _enc, new_image = ms._decode_container(new_value)
    report("skip produces a verifiable blob",
           ms.tc01_probe(ms._bytelist_to_bytes(new_value), strict=True)["crc_ok"])
    report("skip advanced the mission", ms.image_mission(new_image) == "Test Mission Two")
    report("skip persisted the rule in the profile",
           state.get(ms.MISSIONSKIP_KEY, {}).get("rule", {}).get("format") == 1
           and state[ms.MISSIONSKIP_KEY]["done"] is True)
    re_applied = ms.apply_to_blob(value, state, "all", "gamestate")
    _enc2, re_image = ms._decode_container(re_applied)
    report("autosave re-apply patches the stale blob again",
           ms.image_mission(re_image) == "Test Mission Two")
    final_value = ms.apply_to_blob(new_value, state, "all", "gamestate")
    report("autosave re-apply is a no-op on an already-patched blob", final_value == new_value)

    print("oneshot rules (e.g. a turf-raid grant)")
    oneshot_rule = dict(rule, oneshot=True, after_mission=rule["before_mission"])
    value = ms._bytes_to_bytelist(ms.tc01_pack_image(before))
    state = {"gamestate": value, "gameplaystate": ""}
    out = ms.skip_blobs({"gamestate": value}, state, "all", rule=oneshot_rule)
    new_value, notes = out["gamestate"]
    report("oneshot applies the grant", new_value != value)
    report("oneshot notes say not persisted", any("oneshot" in n for n in notes))
    report("oneshot does NOT persist anything in the profile", ms.MISSIONSKIP_KEY not in state)
    applied_info = ms.tc01_probe(ms._bytelist_to_bytes(new_value), strict=True)
    report("oneshot output verifies (CRC ok)", applied_info["crc_ok"])
    out2 = ms.skip_blobs({"gamestate": new_value}, state, "all", rule=oneshot_rule)
    new_value2, notes2 = out2["gamestate"]
    report("oneshot re-apply is a safe no-op", new_value2 == new_value
           and any("already applied" in n for n in notes2))
    report("oneshot re-apply still persists nothing", ms.MISSIONSKIP_KEY not in state)

    print("learn from a real (read-only) pair of saves, if present")
    real_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "..", "work", "real")
    path_a = os.path.join(real_dir, "state.json")
    path_b = os.path.join(real_dir, "state (1).json")
    if os.path.exists(path_a) and os.path.exists(path_b):
        def image_of(path):
            blob = ms.load_state(path)["gamestate"]
            return ms._decode_container(blob)[1]
        try:
            real_rule = ms.learn_rule(image_of(path_a), image_of(path_b))
            applied = ms.apply_rule(image_of(path_a), real_rule, "all")
            info = ms.tc01_probe(ms.tc01_pack_image(applied), strict=True)
            report("apply on the real pair verifies (CRC ok)", info["crc_ok"])
            report("apply advanced to save B's mission", info["mission"] == "Intro - Choose Turf")
        except ms.SkipNotReady as exc:
            report("real pair learn/apply (%s)" % exc, False)
    else:
        print("  (real save pair not found - skipping)")

    print()
    if failures:
        print("FAIL: %d check(s) failed" % failures)
        return 1
    print("test_learn_rule: all checks passed")
    return 0

if __name__ == "__main__":
    sys.exit(main())
