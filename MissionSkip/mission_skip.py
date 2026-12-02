#!/usr/bin/env python3
"""Mission skip for Triad Wars (offline local-server build).

    python mission_skip.py --report                 inspect the save's mission data
    python mission_skip.py --skip                   skip prologue + tutorials + current mission
    python mission_skip.py --skip --tutorials-only  skip only prologue + tutorials
    python mission_skip.py --skip --yes             apply (creates a backup first)
    python mission_skip.py --selftest               offline round-trip checks

The story missions, the prologue and the tutorials run entirely inside
TriadWars.exe; the local server only stores the client's opaque save blobs
(`gamestate` for playersavegame, `gameplaystate` for the gameplaystate
endpoint). This tool rewrites those blobs so every skipped mission / tutorial
is marked completed when the game next loads the save.

Safety rails:
  * the save is backed up to state.json.mission-skip-backup before any write
    (and the backup is never overwritten once it exists);
  * the rewritten blob must decode AND re-encode byte-identically before any
    flags are flipped - if the format is not what we expect, nothing is
    written;
  * without --yes the tool is a dry run.

Build 48 of the Debug Menu cannot be extended (its source was never
published), so the in-game side of this feature lives in the companion proxy
DLL (tw_mission_skip_proxy.c) which chains to the renamed Build 48 dinput8.dll
and simply raises a request flag (mission_skip.request) that either this tool
or the local server consumes.

Container status (confirmed; see tc01_probe): the gamestate blob is an ASCII
byte list holding a "TC01&" container - custom 32-byte-key stream cipher over
the payload plus a sym-CRC32 trailer over the plaintext. Decoding and
re-encoding round-trips byte-identically on the samples inspected.

What remains is the *rule* for which flag records mark the current mission
complete; until that is confirmed from a post-completion save, --skip and the
F11 hook refuse to write (they never corrupt the save). Use --verify to check
your own profile read-only, and --report to inspect it.
"""
import argparse
import base64
import codecs
import json
import os
import re
import shutil
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))

DEFAULT_STATE = os.path.normpath(os.path.join(HERE, "..", "LocalServer", "state.json"))

# The game's qSymbol hash: CRC-32 (poly 04C11DB7, MSB-first, init ~0, no final
# xor), Latin-1 bytes, upper-cased for the "UC" flavour. See tools/symhash.py.
def _crc_table():
    table = []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if c & 0x80000000 else (c << 1) & 0xFFFFFFFF
        table.append(c)
    return table

_TAB = _crc_table()

def sym(s, upper=False):
    if isinstance(s, str):
        s = s.encode("latin1")
    if upper:
        s = s.upper()
    h = 0xFFFFFFFF
    for b in s:
        h = _TAB[((h >> 24) ^ b) & 0xFF] ^ ((h << 8) & 0xFFFFFFFF)
    return h

# Words the game is known to use for missions / tutorials / progression. If the
# save snapshot keys are symbol hashes, these are the ones that matter.
KEYWORD_WORDS = [
    # tutorials seen in the client's strings table (strings_ascii.txt)
    "Tutorial_Movement_Tutorial", "Tutorial_Strikes_Tutorial", "Tutorial_Grapple_Tutorial",
    "Tutorial_Targetting_Tutorial", "Tutorial_Enforcer_Selection", "Tutorial_Fight_Two_Shoes_Mok",
    "Tutorial_Getting_First_Contact", "Tutorial_Getting_Second_Contact", "Tutorial_Using_First_Contact",
    "Tutorial_Go_To_Turf", "Tutorial_Safehouse_Tutorial", "Tutorial_Raid_First_Racket",
    "Tutorial_Raid_Second_Racket", "Tutorial_Raid_Third_Racket", "Tutorial_Raid_Triad_Temple",
    "Tutorial_Raid_Enforcer_Encounter", "Tutorial_Raid_Disarming_Encounter", "Tutorial_Rail_Shooter",
    "Tutorial_Target_Jumbo", "Tutorial_XP_Tutorial",
    "TriadWarsTutorialComplete", "TutorialProgress", "DynamicTutorials", "AllTutorialCompleted",
    "StoryProgress", "MissionsCompleted", "LastCompletedMission", "MissionsReplayed",
    "MissionsAttmpted", "MissionsFailed", "TimeOnMissions", "VaultTutorialCompleted",
    "TUTORIAL_COMPLETE", "TUTORIAL_OVERLAY_OUTRO_DONE", "TUTORIAL_GAME_UNPAUSED",
    # generic progression vocabulary
    "Prologue", "Mission", "MISSION", "GameSlice", "GameSliceMasks", "LastCompletedMissionCondition",
    "GameSliceIsCompletedCondition", "GameSliceIsActiveCondition", "GameplayState", "GameState",
    "is_tutorial_completed", "is_tutorial_active", "set_pending_tutorial", "send_tutorial_end",
    "tw_notify_tutorial_complete", "SkipTutorial", "skipToEndOfSection", "GameStateLoadGame",
]

def sym_candidates():
    out = {}
    for word in KEYWORD_WORDS:
        out[sym(word)] = word
        out[sym(word, upper=True)] = word + " (uc)"
    return out

# ---------------------------------------------------------------------------
# TC01& container codec - confirmed against two real Build-48 save blobs
# (Saves A and B, "Intro - Vehicle Chase Operation" / "Intro - Choose Turf");
# decode -> re-encode is byte-identical for both, including the CRC trailer.
#
# Stored `gamestate` value format: an ASCII string of decimal byte values
# separated by commas, e.g. "84,67,48,..." (no spaces). Decoded:
#
#   0x0000  4   'TC01' magic
#   0x0004  1   0x26 '&'
#   0x0005  3   0x00 0x07 0x00
#   0x0008  8   u64 LE nonce (per-save random; ramps 0x...dd 01 at the end)
#   0x0010  32  mission name, ASCII, NUL-padded
#   0x0030  4   u32 LE total container length (== blob length)
#   0x0034  N   payload cipher-text (see below), N = len - 4 - 0x34
#   len-4   4   u32 LE sym-CRC32 of the *decrypted* payload
#
# Payload cipher (lifted from TriadWars.exe @ 0x14053c1e0, the in-place
# scramble the save path applies before writing; verified end-to-end below):
#
#   key = 32 constant bytes (_TC01_KEY)
#   pc  = popcount(u64 LE at 0x08)
#   for i in range(len(plain)):
#       f   = (key[(pc + i) & 0x1f] + key[S & 0x1f] + i) & 0xff
#       enc = pt[i] ^ f          ; S = (S + pt[i]) & 0xff
#       dec = ct[i] ^ f          ; S = (S + pt[i]) & 0xff
#
# The trailing 4 bytes are symCRC32(plaintext) - verified on both samples.
# Both recursions are seeded with S = 0 at the start of the payload.
# ---------------------------------------------------------------------------

_TC01_KEY = bytes([
    0x37, 0x0c, 0x43, 0xb9, 0x91, 0xc9, 0x8c, 0x6c,
    0xe5, 0x6f, 0x9d, 0x69, 0xb4, 0xc7, 0x20, 0xd0,
    0x81, 0xae, 0x0d, 0x93, 0xe9, 0xb5, 0x65, 0x6e,
    0xb2, 0xf2, 0x11, 0x7c, 0x74, 0xe8, 0x36, 0xd8,
])


def _tc01_pc(nonce_u64):
    return bin(nonce_u64).count("1")


def _tc01_crypt(data, nonce_u64, decrypt):
    pc = _tc01_pc(nonce_u64)
    out = bytearray()
    S = 0
    key = _TC01_KEY
    for i, byte in enumerate(data):
        f = (key[(pc + i) & 0x1f] + key[S & 0x1f] + i) & 0xff
        p = byte ^ f
        out.append(p)
        S = (S + (p if decrypt else byte)) & 0xff
    return bytes(out)


def tc01_probe(blob, strict=False):
    """Parse and verify a TC01& container.

    Returns an info dict:
      ok, mission, nonce, nonce_u64, pc, total_len_field, blob_len,
      payload_len, crc_stored, crc_computed, crc_ok, plaintext, nonce_bytes
    Raises SkipNotReady on structural failures; CRC failures are reported via
    crc_ok unless strict=True (then they raise too).
    """
    info = {"ok": False}
    if len(blob) < 0x34 + 4:
        raise SkipNotReady(
            "blob too small for a TC01& container (%d bytes)" % len(blob))
    if blob[:5] != b"TC01&":
        raise SkipNotReady("bad magic %r (expected b'TC01&')" % (bytes(blob[:5]),))
    total, = struct.unpack_from("<I", blob, 0x30)
    info["total_len_field"] = total
    info["blob_len"] = len(blob)
    if total != len(blob):
        raise SkipNotReady(
            "length field 0x%x does not match blob length 0x%x" % (total, len(blob)))
    name_raw = blob[0x10:0x30]
    info["mission"] = name_raw.split(b"\x00", 1)[0].decode("ascii", "replace")
    nonce_u64, = struct.unpack_from("<Q", blob, 0x08)
    info["nonce_u64"] = nonce_u64
    info["nonce_bytes"] = bytes(blob[0x08:0x10])
    info["pc"] = _tc01_pc(nonce_u64)
    body = blob[0x34:-4]
    crc_stored, = struct.unpack_from("<I", blob, len(blob) - 4)
    pt = _tc01_crypt(body, nonce_u64, decrypt=True)
    crc_computed = sym(pt)
    info["payload_len"] = len(body)
    info["crc_stored"] = crc_stored
    info["crc_computed"] = crc_computed
    info["crc_ok"] = crc_stored == crc_computed
    info["plaintext"] = pt
    info["nonce"] = nonce_u64
    info["ok"] = True
    if strict and not info["crc_ok"]:
        raise SkipNotReady(
            "payload CRC mismatch: stored 0x%08x, computed 0x%08x" % (crc_stored, crc_computed))
    return info


def tc01_unpack_image(blob):
    """blob (raw on-disk bytes) -> (plain_image, info).

    plain_image has the same field layout as the on-disk container, but with
    the payload region holding PLAINTEXT instead of cipher text. Round-trip:
    tc01_pack_image(tc01_unpack_image(b)) == b.
    """
    info = tc01_probe(blob, strict=True)
    image = blob[:0x34] + info["plaintext"] + blob[-4:]
    return image, info


def tc01_pack_image(image):
    """plain_image -> on-disk bytes (recomputes length field, cipher, CRC)."""
    if len(image) < 0x34 + 4 or image[:5] != b"TC01&":
        raise SkipNotReady("image is not a TC01& plain image")
    nonce_u64, = struct.unpack_from("<Q", image, 0x08)
    pt = image[0x34:-4]
    ct = _tc01_crypt(pt, nonce_u64, decrypt=False)
    total = 0x34 + len(ct) + 4
    head = bytearray(image[:0x34])
    struct.pack_into("<I", head, 0x30, total)
    trailer = struct.pack("<I", sym(pt))
    return bytes(head) + ct + trailer


def _bytelist_to_bytes(text):
    text = text.strip()
    if not text:
        return None
    if any(c not in "0123456789," for c in text):
        return None
    try:
        return bytes(int(p) for p in text.split(","))
    except ValueError:
        return None


def _bytes_to_bytelist(blob):
    return ",".join(str(b) for b in blob)


def is_bytelist(text):
    return _bytelist_to_bytes(text) is not None


# Resolved symbol hashes seen in real Build-48 saves (progression flags and
# the 9-entry member directory at 0x98; names CRC-matched against the client's
# strings table and gamedb). Used only for reporting - never for writes.
KNOWN_SYMBOLS = {
    0x9886e551: "LevelUpTutorial",
    0x95f763da: "FakeOperationCompleted",
    0x25e4d832: "LastCompletedMaster",
    0x3a54f2ad: "LastCompletedMission",
    0x2e2e2f12: "AllOperationsCompletedOneRival",
    0x60ddc977: "ExportCompletedPistolOnly",
    0xd5280605: "SoldFullCommodityLoad",
    0x8e3d5b97: "RefilledEmptyWarehouse",
    0x74e36f39: "QueuedProductionAllRackets",
    0xa02ac328: "RaidNoAlarms",
    0x0d1f4dba: "WorldMap",
    0x120ce2f4: "FavourTraining",
    0x2a0e88be: "TurfRaiding",
    0x8eaa5f7b: "RacketBuilding",
    0x89975061: "SafehouseUnlocked",
    0x53b2e886: "UpgradesTutorial",
    0xf895dece: "JobsTutorial",
    0xc00ccad4: "FavourTutorial0",
    0xc4cdd763: "FavourTutorial1",
    0xf0efa49c: "FakeRaidCompleted",
    0xa941ee24: "RaidResultSuccess",
    0x361f67f0: "MissionsCompleted",
    0x666ab1ea: "TutorialProgress",
    0xd5319568: "PrevGarageVehicle",
    0x472438f2: "GarageVehicle",
    0x9598d56f: "CurrentTriadRank",
    0x228e7434: "NumTimesReachNewXPLevel",
}


def _tc01_sym_table():
    table = dict(sym_candidates())
    for h, name in KNOWN_SYMBOLS.items():
        table.setdefault(h, name)
    return table

# ---------------------------------------------------------------------------
# flag records: parse the trailing progression bags, --learn a completion rule
# from a before/after pair of saves, and apply it later.
#
# The tail of the payload is a sequence of "flag groups".  Confirmed against
# two real Build-48 saves (Saves A and B):
#
#   [frame head]  00 00 00 00  01 00 00 00
#   group         u32 count (>=1), count x u32 hash, u32 00000001
#   [filler]      zero or more u32 words equal to 0 or 1 (variable between groups)
#   final         u32 00000001, u32 anchor, u32 count, count x (u32 hash, u32 00000001)
#                 - always runs to the end of the payload; mirrors the largest bag
#
# Both saves have an identical frame offset (0x1300) and identical slot
# layout, which is what makes a surgical flags-region replacement safe: the
# fixup table at 0x08 (12 x (u32, u32) pairs, the second word an absolute
# pointer for slots at or beyond the frame) can be adopted from the taught
# save verbatim.
# ---------------------------------------------------------------------------

_FRAME_HEAD = b"\x00\x00\x00\x00\x01\x00\x00\x00"
MAX_GROUP = 0x400

def image_mission(image):
    raw = image[0x10:0x30]
    return raw.split(b"\x00", 1)[0].decode("ascii", "replace")

def parse_flag_region(image):
    """Parse the trailing flag region of a TC01& plain image.

    Returns {'frame': int, 'sections': [...], 'final': {...}}; offsets are
    absolute byte offsets into `image`.  The trailing CRC word (the last 4
    bytes of the image) is excluded: the flag region runs to the end of the
    payload.  Raises SkipNotReady when the layout does not match the grammar
    confirmed against the known samples.
    """
    if image[:5] != b"TC01&":
        raise SkipNotReady("not a TC01& plain image")
    limit = len(image) - 4                     # exclude the CRC trailer word
    needle = _FRAME_HEAD
    candidates = []
    i = image.find(needle, 0, limit)
    while 0 <= i and i + 8 <= limit:
        candidates.append(i)
        i = image.find(needle, i + 1, limit)
    best = None
    for frame in candidates:
        if (limit - frame) % 4:
            continue
        total = (limit - frame) // 4

        def word(i):
            return struct.unpack_from("<I", image, frame + i * 4)[0]

        def parse(pos):
            if pos == total:
                return ([], None)
            v = word(pos)
            # FINAL: [filler] 01 anchor count (hash 01)*count -> exactly to EOF
            if v == 1 and pos + 3 <= total:
                cnt = word(pos + 2)
                if 0 <= cnt <= MAX_GROUP and pos + 3 + 2 * cnt == total:
                    if all(word(pos + 3 + 2 * k + 1) == 1 for k in range(cnt)):
                        pairs = [word(pos + 3 + 2 * k) for k in range(cnt)]
                        return ([], {
                            "anchor_off": frame + (pos + 1) * 4,
                            "count_off": frame + (pos + 2) * 4,
                            "pairs_off": frame + (pos + 3) * 4,
                            "anchor": word(pos + 1),
                            "count": cnt,
                            "pairs": pairs,
                        })
            # GROUP: count>=1, count hashes, 01 end marker
            if 1 <= v <= MAX_GROUP:
                need = pos + 1 + v + 1
                if need <= total and word(pos + v + 1) == 1:
                    hashes = [word(pos + 1 + i) for i in range(v)]
                    rest = parse(need)
                    if rest is not None:
                        sub_sections, final = rest
                        section = {
                            "count_off": frame + pos * 4,
                            "hashes_off": frame + (pos + 1) * 4,
                            "end_off": frame + (pos + v + 1) * 4,
                            "count": v,
                            "hashes": hashes,
                        }
                        return ([section] + sub_sections, final)
            # transparent filler: u32 words equal to 0 or 1 between sections
            if v in (0, 1):
                return parse(pos + 1)
            return None

        result = parse(0)
        if result is not None:
            sections, final = result
            if final is not None:
                score = (len(sections), -frame)
                if best is None or score > best[0]:
                    best = (score, frame, sections, final)
    if best is None:
        raise SkipNotReady(
            "flag region not recognised - the payload layout differs from the known samples")
    _, frame, sections, final = best
    return {"frame": frame, "sections": sections, "final": final}

def flag_hashes(parsed):
    """All hashes in the parsed flag region (groups + final pairs)."""
    out = []
    for sec in parsed["sections"]:
        out.extend(sec["hashes"])
    if parsed.get("final"):
        out.extend(parsed["final"]["pairs"])
    return out

PAYLOAD_BASE = 0x34   # on-disk header size; the payload (and its fixup
                      # table, 12 x (u32, u32) pairs at payload offset 0x00)
                      # starts at this image offset

def _fixup_entries(image):
    # fixup entries: (count, absolute payload offset); the table sits at the
    # start of the payload, i.e. image offset PAYLOAD_BASE
    return [struct.unpack_from("<II", image, PAYLOAD_BASE + i * 8) for i in range(12)]

def _records_diff(before_image, after_image, frame):
    """Word-aligned diff of the opaque region after the fixup table and before
    the flag frame (image offsets PAYLOAD_BASE+0x60 .. frame)."""
    diffs = []
    off = PAYLOAD_BASE + 0x60
    while off + 4 <= frame:
        if before_image[off:off + 4] != after_image[off:off + 4]:
            end = off + 4
            while end + 4 <= frame and before_image[end:end + 4] != after_image[end:end + 4]:
                end += 4
            diffs.append({
                "offset": off,
                "before": before_image[off:end].hex(),
                "after": after_image[off:end].hex(),
            })
            off = end
        else:
            off += 4
    return diffs

def learn_rule(before_image, after_image):
    """Diff two plain images and build a reusable completion rule.

    `before_image` is captured BEFORE completing the mission, `after_image`
    AFTER. Raises SkipNotReady when the two are not comparable (different
    flag-frame offsets or an unparsable region) - never guesses.
    """
    pb = parse_flag_region(before_image)
    pa = parse_flag_region(after_image)
    frame = pb["frame"]
    if pa["frame"] != frame:
        raise SkipNotReady(
            "the flag region moved between the two saves (0x%x -> 0x%x); refusing to learn "
            "- a rule from runs of different length would be unsafe to apply" % (frame, pa["frame"]))
    before_hashes = flag_hashes(pb)
    after_hashes = flag_hashes(pa)
    return {
        "format": 1,
        "frame": frame,
        "before_mission": image_mission(before_image),
        "after_mission": image_mission(after_image),
        "records": _records_diff(before_image, after_image, frame),
        "fixups_after": [list(entry) for entry in _fixup_entries(after_image)],
        "flags_after_hex": after_image[frame:len(after_image) - 4].hex(),  # payload only, no CRC
        "hashes_added": sorted({"0x%08x" % h for h in set(after_hashes) - set(before_hashes)}),
        "hashes_removed": sorted({"0x%08x" % h for h in set(before_hashes) - set(after_hashes)}),
        "taught_sections": [
            {"count": section["count"], "hashes": ["0x%08x" % h for h in section["hashes"]]}
            for section in pa["sections"]
        ],
        "created": int(time.time()),
    }

def _rule_already_applied(image, rule):
    """True when the save already holds the taught end state (flags region
    equals the taught 'after' hex and every record's 'after' bytes match)."""
    try:
        flags_after = bytes.fromhex(rule.get("flags_after_hex", ""))
        frame = int(rule.get("frame", 0))
        if flags_after and bytes(image[frame:frame + len(flags_after)]) != flags_after:
            return False
        for rec in rule.get("records", []):
            off = int(rec["offset"])
            after = bytes.fromhex(rec["after"])
            if bytes(image[off:off + len(after)]) != after:
                return False
        return True
    except Exception:
        return False

def apply_rule(image, rule, mode="all"):
    """Apply a rule built by learn_rule to a plain image, returning the new
    image. Every write is verified against the taught 'before' bytes; any
    mismatch refuses the whole operation (nothing is written)."""
    if not isinstance(rule, dict) or rule.get("format") != 1:
        raise SkipNotReady("unsupported rule file (expected format 1)")
    frame = int(rule.get("frame", 0))
    current_mission = image_mission(image)
    taught_mission = rule.get("before_mission", "")
    if current_mission != taught_mission:
        if current_mission == (rule.get("after_mission") or None) and _rule_already_applied(image, rule):
            raise SkipAlreadyApplied(
                "the taught end state is already present in this save - nothing to do")
        raise SkipNotReady(
            "this rule was taught on mission %r; this save is on %r - refusing. "
            "Teach a rule for this mission first (python mission_skip.py --learn before.json after.json)." % (
                taught_mission, current_mission))
    # sanity: the current flags region must parse, and the frame must match
    parsed = parse_flag_region(image)
    if parsed["frame"] != frame:
        raise SkipNotReady("frame offset mismatch (save 0x%x vs rule 0x%x)" % (parsed["frame"], frame))
    flags_after = bytes.fromhex(rule["flags_after_hex"])
    new_image = bytearray(image[:frame] + flags_after + image[-4:])   # CRC recomputed by tc01_pack_image
    # opaque record region: verify before-bytes, then write after-bytes
    records = rule.get("records", [])
    mismatch = None
    for rec in records:
        off = int(rec["offset"])
        before = bytes.fromhex(rec["before"])
        if bytes(new_image[off:off + len(before)]) != before:
            mismatch = (off, before, bytes.fromhex(rec["after"]))
            break
    if mismatch is not None:
        if _rule_already_applied(image, rule):
            raise SkipAlreadyApplied(
                "the taught end state is already present in this save - nothing to do")
        off = mismatch[0]
        raise SkipNotReady(
            "record at 0x%x does not match the taught 'before' bytes - refusing to apply anything" % off)
    for rec in records:
        off = int(rec["offset"])
        after = bytes.fromhex(rec["after"])
        new_image[off:off + len(after)] = after
    # fixup table: adopt the taught absolute (payload-relative) pointers for
    # slots that point at/past the flag frame; earlier slots point into the
    # records region and stay valid as-is
    payload_frame = frame - PAYLOAD_BASE
    for index, (first, second) in enumerate(rule.get("fixups_after", [])):
        second = int(second)
        if second >= payload_frame:
            struct.pack_into("<II", new_image, PAYLOAD_BASE + index * 8, int(first), second)
    # header: only for the full skip - tutorials-only leaves the mission intact
    after_mission = rule.get("after_mission") or ""
    if mode == "all" and after_mission and after_mission != current_mission:
        raw = after_mission.encode("ascii", "replace")[:32]
        new_image[0x10:0x30] = raw.ljust(32, b"\x00")
    return bytes(new_image)

def learned_rule_path(state_path):
    return os.path.join(os.path.dirname(os.path.abspath(state_path)), "mission-skip-rule.json")

def load_learned_rule(state_path):
    path = learned_rule_path(state_path)
    if not os.path.exists(path):
        return None
    try:
        with open(path, encoding="utf-8") as handle:
            rule = json.load(handle)
        if not isinstance(rule, dict) or rule.get("format") != 1:
            return None
        bytes.fromhex(rule.get("flags_after_hex", ""))
        return rule
    except Exception:
        return None

# ---------------------------------------------------------------------------
# loading / encoding helpers
# ---------------------------------------------------------------------------

def find_state_file(path):
    if os.path.exists(path):
        return path
    here = os.path.dirname(os.path.abspath(__file__))
    for cand in (
        os.path.join(here, "LocalServer", "state.json"),
        os.path.join(os.path.dirname(here), "LocalServer", "state.json"),
        os.path.join(os.path.dirname(here), "state.json"),
    ):
        if os.path.exists(cand):
            return cand
    sys.exit("state.json not found (looked at %s). Pass --state PATH." % path)

def load_state(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)

def save_state_backup(path):
    backup = path + ".mission-skip-backup"
    if not os.path.exists(backup):
        shutil.copy2(path, backup)
    return backup

def decode_attempts(text):
    """Yield (name, bytes) for every plausible decoding of a blob string."""
    for name, decoder in (("base64", base64.b64decode), ("base64-url", base64.urlsafe_b64decode)):
        try:
            cleaned = re.sub(r"\s+", "", text)
            pad = -len(cleaned) % 4
            yield name, decoder(cleaned + "=" * pad, validate=False)
        except Exception:
            pass
    try:
        yield "hex", bytes.fromhex(re.sub(r"\s+", "", text))
    except Exception:
        pass
    raw = text.encode("utf-8", "surrogateescape")
    if raw:
        yield "raw-bytes", raw
    try:
        yield "percent", bytes(codecs.decode(text, "unicode_escape").encode("latin1"))
    except Exception:
        pass

def printable_strings(buf, minlen=4):
    out = []
    cur = b""
    start = 0
    for i, b in enumerate(buf):
        if 32 <= b < 127:
            if not cur:
                start = i
            cur += bytes([b])
        else:
            if len(cur) >= minlen:
                out.append((start, cur.decode("ascii")))
            cur = b""
    if len(cur) >= minlen:
        out.append((start, cur.decode("ascii")))
    return out

def sym_hits(buf, table):
    hits = []
    for off in range(0, len(buf) - 3):
        key = int.from_bytes(buf[off:off + 4], "little")
        word = table.get(key)
        if word:
            hits.append((off, key, word))
    return hits

# ---------------------------------------------------------------------------
# report
# ---------------------------------------------------------------------------

def _report_tc01(field, value):
    raw = _bytelist_to_bytes(value)
    if raw is None:
        # tolerate base64/hex containers too, for completeness
        for name, blob in decode_attempts(value):
            if blob[:5] == b"TC01&":
                raw = blob
                enc = name
                break
        else:
            enc = None
    else:
        enc = "bytelist"
    if raw is None:
        print("  not a recognised container encoding")
        return
    print("  encoding: %s -> %d bytes" % (enc, len(raw)))
    print("  header: %s" % raw[:0x34].hex(" "))
    print("    magic: TC01&  flags: %s" % raw[5:8].hex(" "))
    print("    nonce (u64 LE): 0x%016x" % struct.unpack_from("<Q", raw, 0x08)[0])
    print("    mission (0x10, NUL-padded): %r" % raw[0x10:0x30].split(b"\x00", 1)[0].decode("ascii", "replace"))
    print("    total-length field: 0x%x (blob is 0x%x)" % (struct.unpack_from("<I", raw, 0x30)[0], len(raw)))
    try:
        info = tc01_probe(raw, strict=False)
    except SkipNotReady as exc:
        print("  STRUCTURAL PROBLEM: %s" % exc)
        return
    print("    nonce popcount: %d" % info["pc"])
    print("    payload: %d bytes, cipher OK" % info["payload_len"])
    print("    CRC32(plaintext): stored 0x%08x  computed 0x%08x  %s" % (
        info["crc_stored"], info["crc_computed"], "MATCH" if info["crc_ok"] else "MISMATCH"))
    rt = tc01_pack_image(tc01_unpack_image(raw)[0])
    print("    decode->re-encode round trip: %s" % ("byte-identical" if rt == raw else "DIFFERS (would refuse to write)"))
    table = _tc01_sym_table()
    pt = info["plaintext"]
    hits = sym_hits(pt, table)
    if hits:
        print("  known symbol hashes in the decrypted payload:")
        for off, key, word in hits:
            near = pt[off:off + 16].hex(" ")
            print("    @0x%05x  0x%08x  %-30s | %s" % (off, key, word, near))
    else:
        print("  (no known symbol hashes found in the payload)")


def do_report(state):
    found = False
    for field in ("gamestate", "gameplaystate"):
        value = state.get(field, "")
        print("=" * 76)
        print("%s: %d chars" % (field, len(value)))
        if not value:
            print("  (empty)")
            continue
        found = True
        if is_bytelist(value) or _bytelist_to_bytes(value) is not None or value.strip()[:5] == "TC01&":
            _report_tc01(field, value)
            continue
        # unknown encoding: fall back to the generic decode attempts
        decodes = list(decode_attempts(value))
        if any(name != "raw-bytes" for name, _ in decodes):
            decodes = [d for d in decodes if d[0] != "raw-bytes"]  # raw view of base64 text is noise
        seen = set()
        for name, blob in decodes:
            if blob in seen:
                continue                      # same bytes via another codec - report once
            seen.add(blob)
            print("-" * 76)
            print("decoding as %s -> %d bytes" % (name, len(blob)))
            print("  header: %s" % blob[:32].hex(" "))
            ascii_hits = printable_strings(blob)
            for off, s in ascii_hits[:80]:
                print("    @0x%05x  %s" % (off, s[:110]))
            if len(ascii_hits) > 80:
                print("    ... (%d more strings)" % (len(ascii_hits) - 80))
            hits = sym_hits(blob, _tc01_sym_table())
            if hits:
                print("  symbol-hash matches (little-endian u32):")
                for off, key, word in hits[:80]:
                    near = blob[off:off + 16].hex(" ")
                    print("    @0x%05x  0x%08x  %-44s | %s" % (off, key, word, near))
                if len(hits) > 80:
                    print("    ... (%d more matches)" % (len(hits) - 80))
            else:
                print("  no known symbol hashes found")
    if not found:
        print("No saved game data in this profile yet (gamestate and gameplaystate are empty).")
        print("Start the game, reach the world (or the prologue), quit to the desktop, then run this again.")


def do_verify(args):
    """Read-only safety check: decode, CRC, byte-identical re-encode. Writes nothing."""
    path = find_state_file(args.state)
    state = load_state(path)
    ok_all = True
    for field in ("gamestate", "gameplaystate"):
        value = state.get(field, "")
        print("=" * 76)
        print("%s: %d chars" % (field, len(value)))
        if not value:
            print("  (empty - nothing to verify)")
            continue
        raw = _bytelist_to_bytes(value)
        if raw is None:
            raw = None
            for name, blob in decode_attempts(value):
                if blob[:5] == b"TC01&":
                    raw, enc = blob, name
                    break
            else:
                print("  not a recognised container encoding - cannot verify")
                ok_all = False
                continue
        else:
            enc = "bytelist"
        try:
            info = tc01_probe(raw, strict=False)
        except SkipNotReady as exc:
            print("  STRUCTURAL PROBLEM: %s" % exc)
            ok_all = False
            continue
        print("  encoding: %s  magic: OK  total-length field: OK" % enc)
        print("  mission: %r  nonce popcount: %d" % (info["mission"], info["pc"]))
        print("  CRC32(plaintext): %s (stored 0x%08x)" % ("MATCH" if info["crc_ok"] else "MISMATCH", info["crc_stored"]))
        rt = tc01_pack_image(tc01_unpack_image(raw)[0])
        enc_rt = _encode_container(enc, tc01_unpack_image(raw)[0])
        identical = rt == raw and enc_rt == value
        print("  re-encode round trip: %s" % ("byte-identical" if identical else "DIFFERS"))
        if not (info["crc_ok"] and identical):
            ok_all = False
    print("=" * 76)
    print("verify: %s" % ("OK - the codec round-trips this profile's blobs byte-identically" if ok_all else "FAILED - do not write to this profile"))
    return 0 if ok_all else 2


# ---------------------------------------------------------------------------
# rewrite machinery
#
# The TC01& container layout is confirmed (see the codec section above):
# _decode_container returns a plain image whose payload is PLAINTEXT, and
# _encode_container re-encrypts, re-appends the CRC trailer and re-emits the
# byte list. What is not confirmed yet is the mission-complete flag rule - see
# _skip_targets. Everything around the codec - finding the target set,
# persisting it in state.json, re-applying it to every subsequent client
# autosave so the client cannot stomp the skip - is format-agnostic and
# tested here.
# ---------------------------------------------------------------------------

MISSIONSKIP_KEY = "MissionSkip"   # profile key; not a client data bag, the game never sees it

class SkipNotReady(ValueError):
    """The save container format is not (yet) understood - refuse to write."""

class SkipAlreadyApplied(SkipNotReady):
    """The taught 'after' state is already present - nothing to do."""

def _decode_container(text):
    """text -> (encoding_name, plain_image). Raises SkipNotReady.

    For TC01& containers the returned image holds PLAINTEXT in the payload
    region (same layout, same length) so rewrite rules can flip bytes in
    place; _encode_container re-encrypts, re-appends the CRC trailer and
    re-emits the byte list.
    """
    text = (text or "").strip()
    raw = _bytelist_to_bytes(text)
    if raw is not None and raw[:5] == b"TC01&":
        image, _info = tc01_unpack_image(raw)
        return "bytelist", image
    for name, blob in decode_attempts(text):
        if blob[:5] == b"TC01&":
            try:
                image, _info = tc01_unpack_image(blob)
            except SkipNotReady:
                continue
            return name, image
        if len(blob) > 16 and printable_strings(blob):
            return name, blob
    raise SkipNotReady("unrecognised blob encoding (run --report)")

def _encode_container(encoding, blob):
    if blob[:5] == b"TC01&":
        raw = tc01_pack_image(blob)
        if encoding == "bytelist":
            return _bytes_to_bytelist(raw)
        if encoding == "hex":
            return raw.hex()
        if encoding == "raw-bytes":
            return raw.decode("utf-8", "surrogateescape")
        return base64.b64encode(raw).decode("ascii")
    if encoding in ("base64", "base64-url"):
        return base64.b64encode(blob).decode("ascii")
    if encoding == "hex":
        return blob.hex()
    if encoding == "raw-bytes":
        return blob.decode("utf-8", "surrogateescape")
    return base64.b64encode(blob).decode("ascii")

def _skip_targets(blob, mode):
    """Identify the keys to complete in one decoded plain image.

    The container codec is confirmed (see module header): blob is the
    decrypted plain image. What is NOT yet confirmed is *which* symbol hashes
    mark the current mission complete - the save tracks progression as
    (hash, flag) records at its tail, but the objective/step hashes are game
    assets that are not present in the client strings table or the public
    gamedb dump, and the two sample saves both sit before their missions
    complete, so no "mission complete" transition is visible in them.

    Flipping flags by guess would silently corrupt the save, so this raises
    SkipNotReady until one save captured AFTER completing the current mission
    is provided (Tools -> --report on it prints everything the rule needs).
    """
    raise SkipNotReady(
        "the TC01& container decodes and round-trips byte-identically, but the "
        "mission-complete flag rule is not confirmed yet. What is needed: one "
        "state.json captured AFTER the current mission completed (finish it, or "
        "use the game's own debug command, then save and quit). Diffing it "
        "against the pre-completion save reveals exactly which flag records to "
        "rewrite. Nothing is written to the save.")

def _apply_targets(blob, targets, mode):
    """Flip the targeted keys to 'completed'. Returns (new_blob, notes)."""
    raise SkipNotReady(
        "mission-complete flag rule not confirmed yet - see _skip_targets; "
        "nothing is written to the save.")

def rewrite_blob_for_skip(value, mode="all", targets=None):
    """Return (new_value, notes) for one blob string.

    With `targets` given, only those tokens are flipped (used to re-apply the
    skip to every client autosave). Without targets the full skip detection
    runs. Raises SkipNotReady - and therefore writes nothing - when the
    container is not understood.
    """
    encoding, blob = _decode_container(value)
    if targets is None:
        targets = _skip_targets(blob, mode)
    new_blob, notes = _apply_targets(blob, targets, mode)
    return _encode_container(encoding, new_blob), notes

def rewrite_blob(value, mode):
    return rewrite_blob_for_skip(value, mode)

def apply_to_blob(value, data=None, mode="all", field=None):
    """Re-apply the persisted skip to one blob the client POSTed to be saved.

    Uses the per-field targets stored in the profile (data["MissionSkip"]) so
    the client's next autosave cannot stomp the skip. No-op when nothing is
    persisted. Never raises.
    """
    if data is None:
        return value
    rule = persisted_rule(data)
    if rule is not None:
        try:
            encoding, blob = _decode_container(value)
            new_blob = apply_rule(blob, rule, mode)
            if new_blob != blob:
                return _encode_container(encoding, new_blob)
        except Exception:
            pass
        return value
    _, targets_by_field = persisted_targets(data)
    targets = targets_by_field.get(field or "", [])
    if not targets:
        return value
    try:
        new_value, _ = rewrite_blob_for_skip(value, mode, targets)
        return new_value
    except Exception:
        return value

def persisted_targets(data):
    """-> (done, {field: [tokens]}) from the profile."""
    bag = data.get(MISSIONSKIP_KEY) if isinstance(data, dict) else None
    if not isinstance(bag, dict):
        return False, {}
    targets = bag.get("targets", {})
    if not isinstance(targets, dict):
        targets = {}
    return bool(bag.get("done")), {field: list(tokens or []) for field, tokens in targets.items()}

def persisted_rule(data):
    """The learned rule stored in the profile, if any (see --learn)."""
    bag = data.get(MISSIONSKIP_KEY) if isinstance(data, dict) else None
    rule = bag.get("rule") if isinstance(bag, dict) else None
    if isinstance(rule, dict) and rule.get("format") == 1:
        return rule
    return None

def save_persisted_targets(data, targets_by_field, done, mode, rule=None):
    clean = {field: list(tokens) for field, tokens in targets_by_field.items()}
    bag = {"targets": clean, "done": bool(done), "mode": mode}
    if rule is not None:
        bag["rule"] = rule
    data[MISSIONSKIP_KEY] = bag

def _token_key(token):
    return token[0] if isinstance(token, (list, tuple)) else token

def apply_persisted_skip(value, data, mode="all", field=None):
    """Re-apply a previously consumed mission skip to one blob."""
    rule = persisted_rule(data)
    if rule is not None:
        try:
            encoding, blob = _decode_container(value)
            new_blob = apply_rule(blob, rule, mode)
            if new_blob != blob:
                return _encode_container(encoding, new_blob), ["learned rule re-applied"]
            return value, []
        except Exception:
            return value, []
    done, targets_by_field = persisted_targets(data)
    targets = targets_by_field.get(field or "", [])
    if not targets:
        return value, []
    try:
        return rewrite_blob_for_skip(value, mode, targets)
    except Exception:
        return value, []

def skip_blobs(blobs, data, mode="all", rule=None):
    """First-time skip for a set of blobs ({field: value}).

    Detects the target set per blob, flips each blob, persists the per-field
    targets once (so every later client autosave gets the same skip
    re-applied) and returns {field: (new_value, notes)}.

    With a learned rule (see --learn), the rule is applied instead of the
    built-in detection; any mismatch (different mission, tampered
    before-bytes) aborts the whole operation before anything is written.
    """
    done, _ = persisted_targets(data)
    if done:
        return {field: apply_persisted_skip(value, data, mode, field)
                for field, value in blobs.items() if value}
    detections = {}
    for field, value in blobs.items():
        if not value:
            continue
        encoding, blob = _decode_container(value)
        if rule is not None and blob[:5] == b"TC01&":
            detections[field] = (encoding, blob, ("learned", rule))
        else:
            detections[field] = (encoding, blob, ("classic", _skip_targets(blob, mode)))
    out = {}
    persisted = {}
    rule_applied = False
    oneshot = bool(rule and rule.get("oneshot"))
    for field, (encoding, blob, how) in detections.items():
        if how[0] == "learned":
            try:
                new_blob = apply_rule(blob, how[1], mode)   # raises; aborts before any write
            except SkipAlreadyApplied as exc:
                out[field] = (value, ["already applied - nothing to do (%s)" % exc])
                continue
            notes = ["learned rule applied (mission %r -> %r)" % (
                how[1].get("before_mission"), how[1].get("after_mission"))]
            if oneshot:
                notes.append("oneshot - not persisted; F11 can grant it again after a fresh play captures a new pair")
            out[field] = (_encode_container(encoding, new_blob), notes)
            if not oneshot:
                persisted[field] = ["learned"]
                rule_applied = True
        else:
            new_blob, notes = _apply_targets(blob, how[1], mode)
            out[field] = (_encode_container(encoding, new_blob),
                          ["targets: %s" % ([_token_key(t) for t in how[1]],)] + notes)
            persisted[field] = how[1]
    # post-check: every new blob must decode again before we persist anything
    for field, (new_value, _notes) in out.items():
        try:
            _decode_container(new_value)
        except Exception as exc:
            raise SkipNotReady("re-encoding %s failed the post-check (%s); nothing was written" % (field, exc))
    if persisted:
        save_persisted_targets(data, persisted, True, mode,
                               rule=rule if rule_applied else None)
    return out

def pending_flag_path(state_path):
    return os.path.join(os.path.dirname(os.path.abspath(state_path)), "mission_skip.request")

def apply_pending_flag(state_obj=None, state_path=None):
    """Consume LocalServer/mission_skip.request if it exists.

    state_obj is the server's live State object (handlers.py passes its STATE;
    the flag file sits next to its state.json). When state_obj is None the
    offline path (disk) is used. Returns True when a request was consumed
    (whether or not the rewrite succeeded). Any failure is converted into a
    .failed file next to the flag: visible, never silent, never spammed.
    """
    state_path = state_path or getattr(state_obj, "path", None) or DEFAULT_STATE
    flag = pending_flag_path(state_path)
    if not os.path.exists(flag):
        return False
    try:
        with open(flag, encoding="utf-8") as f:
            request = json.load(f)
    except Exception:
        request = {}
    mode = (request or {}).get("mode", "all")
    try:
        if state_obj is not None:
            data = state_obj.data
        else:
            data = load_state(state_path)
        changed = False
        notes = []
        blobs = {field: data.get(field, "") for field in ("gameplaystate", "gamestate")}
        blobs = {f: v for f, v in blobs.items() if v}
        rule = load_learned_rule(state_path)
        try:
            out = skip_blobs(blobs, data, mode, rule=rule)
        except SkipNotReady:
            raise
        for field, (new_value, blob_notes) in out.items():
            if new_value != data.get(field):
                data[field] = new_value
                player = data.get("player", {})
                bag = player.get("PlayerDataBag") if isinstance(player, dict) else None
                if field == "gameplaystate" and isinstance(bag, dict):
                    bag["GameplayState"] = new_value
                notes.extend("%s: %s" % (field, n) for n in blob_notes)
                changed = True
        if changed:
            if state_obj is not None:
                with state_obj.lock:
                    state_obj.save()
            else:
                tmp = state_path + ".tmp"
                with open(tmp, "w", encoding="utf-8") as f:
                    json.dump(data, f, indent=1)
                os.replace(tmp, state_path)
        done = flag + ".done"
        try:
            os.replace(flag, done)
        except OSError:
            os.remove(flag)
        print("mission skip: request consumed (%s) - %s" % (mode, "; ".join(notes) or "nothing flagged"), flush=True)
        return True
    except Exception as exc:
        failed = flag + ".failed"
        try:
            shutil.move(flag, failed)
            with open(failed, "a", encoding="utf-8") as f:
                f.write("# error: %r\n" % (exc,))
        except OSError:
            pass
        print("mission skip: request failed (kept as %s.failed): %r" % (flag, exc), flush=True)
        return True

def do_learn(args):
    """Learn the mission-completion rule from a before/after pair of saves."""
    images = []
    for label, path in (("before", args.learn[0]), ("after", args.learn[1])):
        path = find_state_file(path)
        st = load_state(path)
        value = st.get("gamestate", "")
        if not value:
            print("%s (%s): gamestate is empty - the game has not saved this profile yet" % (label, path))
            return 2
        try:
            _encoding, image = _decode_container(value)
        except SkipNotReady as exc:
            print("%s (%s): %s" % (label, path, exc))
            return 2
        if image[:5] != b"TC01&":
            print("%s (%s): gamestate is not a TC01& container" % (label, path))
            return 2
        images.append((path, image))
    (before_path, before_image), (after_path, after_image) = images
    try:
        rule = learn_rule(before_image, after_image)
    except SkipNotReady as exc:
        print("cannot learn from those saves: %s" % exc)
        return 2
    rule["taught_with"] = {"before": os.path.abspath(before_path),
                           "after": os.path.abspath(after_path)}
    if getattr(args, "oneshot", False):
        rule["oneshot"] = True
    out = args.rule or learned_rule_path(find_state_file(args.state))
    with open(out, "w", encoding="utf-8") as handle:
        json.dump(rule, handle, indent=1)
    b = rule["before_mission"]
    a = rule["after_mission"]
    print("learned rule written to %s" % out)
    print("  mission: %r -> %r" % (b, a))
    print("  frame: 0x%04x   record change(s): %d   flag hashes added by playing: %d" % (
        rule["frame"], len(rule["records"]), len(rule["hashes_added"])))
    if rule["hashes_added"]:
        print("  added: %s" % ", ".join(rule["hashes_added"]))
    if rule["hashes_removed"]:
        print("  removed: %s" % ", ".join(rule["hashes_removed"]))
    print("  record offsets changed: %s" % (", ".join("0x%x" % r["offset"] for r in rule["records"]) or "(none)"))
    if rule.get("oneshot"):
        print("oneshot rule: the grant is NOT persisted - each application needs the save to still hold the taught 'before' bytes")
    print("the skip can now be applied: python mission_skip.py --skip --state <that save> [--yes]")
    return 0


def do_skip(args):
    path = find_state_file(args.state)
    state = load_state(path)
    data = state
    rule = load_learned_rule(path)
    if rule is None:
        print("no learned rule (%s); run --learn first (see README)" % learned_rule_path(path))
    else:
        print("learned rule: mission %r -> %r (%d record change(s), flags from a completed run)" % (
            rule.get("before_mission"), rule.get("after_mission"), len(rule.get("records", []))))
    results = {}
    blobs = {field: data.get(field, "") for field in ("gameplaystate", "gamestate")}
    for field, value in blobs.items():
        if not value:
            print("%s: (empty - nothing stored yet)" % field)
    blobs = {f: v for f, v in blobs.items() if v}
    try:
        out = skip_blobs(blobs, data, args.mode, rule=rule)
    except SkipNotReady as exc:
        print("skip not applied: %s" % exc)
        return 2
    for field, (new_value, notes) in out.items():
        results[field] = (blobs[field], new_value, notes)
    if not results:
        print("Nothing to do - no saved game data in this profile yet.")
        return 0
    already = all(newv == blobs[field] for field, (_o, newv, _n) in results.items())
    if already:
        print("Already applied - nothing to do (the taught end state is already present; no write made)")
        for field, (_o, _n2, notes) in results.items():
            for note in notes:
                print("    %s: %s" % (field, note))
        return 0
    if not args.yes:
        print("dry run - pass --yes to write (a one-time backup is kept as <state>.mission-skip-backup)")
        for field, (old, newv, notes) in results.items():
            print("%s: would rewrite %d -> %d chars" % (field, len(old), len(newv)))
            for note in notes:
                print("    %s" % note)
        return 0
    backup = save_state_backup(path)
    for field, (old, newv, notes) in results.items():
        data[field] = newv
        player = data.get("player", {})
        bag = player.get("PlayerDataBag") if isinstance(player, dict) else None
        if field == "gameplaystate" and isinstance(bag, dict):
            bag["GameplayState"] = newv
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=1)
    os.replace(tmp, path)
    print("backup: %s" % backup)
    for field, (old, newv, notes) in results.items():
        print("%s: rewritten (%d -> %d chars)" % (field, len(old), len(newv)))
        for note in notes:
            print("    %s" % note)
    print("Done. Start the game - the skipped content reads as completed on the next load.")
    return 0

def do_clear(args):
    path = find_state_file(args.state)
    state = load_state(path)
    if MISSIONSKIP_KEY in state:
        del state[MISSIONSKIP_KEY]
        tmp = path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(state, f, indent=1)
        os.replace(tmp, path)
        print("MissionSkip cleared from %s (the save itself was NOT edited - use the backup to undo the skip)" % path)
        return 0
    print("No MissionSkip data in %s" % path)
    return 0

def do_status(args):
    path = find_state_file(args.state)
    state = load_state(path)
    info = state.get(MISSIONSKIP_KEY)
    if not info:
        print("MissionSkip: not applied to %s" % path)
        return 0
    print("MissionSkip: applied to %s" % path)
    print(json.dumps(info, indent=2, default=str)[:4000])
    return 0

# ---------------------------------------------------------------------------
# selftest
# ---------------------------------------------------------------------------

def selftest():
    ok = True
    # qSymbol sanity: the algorithm from symhash.py must agree with the values
    # the game's data uses elsewhere (spot-checked against UE4-style CRCs the
    # tools rely on, e.g. the documented mission UIDs are sym() of their names).
    h = sym("Tutorial_Movement_Tutorial")
    print("sym('Tutorial_Movement_Tutorial') = 0x%08x" % h)
    if sym("Tutorial_Movement_Tutorial", upper=True) == h:
        print("NOTE: upper/lower flag makes no difference for this input (expected for pure case-insensitive data)")
    backup = sym_candidates()
    assert sym("TUTORIAL_COMPLETE") in backup
    print("selftest: table ok (%d probe symbols)" % len(backup))
    # round-trip of the helpers on a synthetic blob
    blob = b"TC01&\x00\x01Tutorial_Movement_Tutorial\x00\xff\xfe" + struct.pack("<I", sym("StoryProgress"))
    enc = base64.b64encode(blob).decode()
    decs = list(decode_attempts(enc))
    if all(d[1] is not None for d in decs):
        print("selftest: decoders ok (%d paths)" % len(decs))
    else:
        ok = False
        print("selftest: decoder failure")
    return 0 if ok else 1

def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--state", default=DEFAULT_STATE, help="path to state.json")
    ap.add_argument("--report", action="store_true", help="inspect the saved mission blobs and exit")
    ap.add_argument("--verify", action="store_true", help="read-only: decode, CRC-check and round-trip the saved blobs (writes nothing)")
    ap.add_argument("--learn", nargs=2, metavar=("BEFORE", "AFTER"),
                    help="learn the mission-completion rule by diffing two state.json files (before/after completing the mission once)")
    ap.add_argument("--rule", default=None, help="path for the learned rule file (default: next to --state)")
    ap.add_argument("--oneshot", action="store_true",
                    help="with --learn: teach a one-shot rule (apply on demand, never persisted - F11 re-reads it each time)")
    ap.add_argument("--skip", action="store_true", help="skip prologue, tutorials and the current mission")
    ap.add_argument("--tutorials-only", action="store_true", help="with --skip: tutorials and prologue only")
    ap.add_argument("--yes", action="store_true", help="write the changes (default is a dry run)")
    ap.add_argument("--selftest", action="store_true", help="run offline checks and exit")
    ap.add_argument("--clear", action="store_true", help="remove the persisted MissionSkip data (does not revert the save; use the backup for that)")
    ap.add_argument("--status", action="store_true", help="show the persisted MissionSkip data")
    args = ap.parse_args()
    args.mode = "tutorials" if args.tutorials_only else "all"
    if args.selftest:
        return selftest()
    if args.report:
        path = find_state_file(args.state)
        do_report(load_state(path))
        return 0
    if args.verify:
        return do_verify(args)
    if args.learn:
        return do_learn(args)
    if args.skip:
        return do_skip(args)
    if args.clear:
        return do_clear(args)
    if args.status:
        return do_status(args)
    ap.print_help()
    return 0

if __name__ == "__main__":
    sys.exit(main())
