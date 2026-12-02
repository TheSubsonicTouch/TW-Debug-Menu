#!/usr/bin/env python3
"""End-to-end tests for the MissionSkip plumbing with a toy container format.

The TC01& container codec is confirmed and tested separately in
test_tc01_codec.py. The mission-complete flag rule is NOT confirmed yet, so
rewrite_blob_for_skip() refuses to write for real saves. These tests
monkeypatch the three format hooks (_decode_container, _skip_targets,
_apply_targets) with a toy layout - keyed CRC symbols with byte flags - and
verify the whole machine around them: target detection + persistence, the
offline tool, the F11 flag consumption hook, the autosave re-apply, and the
safety rails (a malformed blob never reaches disk).

    python tests/run_tests.py
"""
import base64
import contextlib
import importlib.util
import io
import json
import os
import shutil
import sys
import tempfile
import types

HERE = os.path.dirname(os.path.abspath(__file__))
PACK = os.path.dirname(HERE)

spec = importlib.util.spec_from_file_location("mission_skip", os.path.join(PACK, "mission_skip.py"))
ms = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ms)


def toy_encode(flags):
    """flags: dict {sym_u32: 0/1}"""
    out = bytearray(b"TOY1")
    for key, value in sorted(flags.items()):
        out += b"\x00" + key.to_bytes(4, "little") + bytes([value])
    out += b"\xff"
    return base64.b64encode(bytes(out)).decode()


def toy_decode(text):
    blob = base64.b64decode(text)
    assert blob[:4] == b"TOY1", "bad toy magic"
    flags = {}
    off = 4
    while off < len(blob):
        if blob[off] == 0xFF:
            break
        key = int.from_bytes(blob[off + 1:off + 5], "little")
        flags[key] = blob[off + 5]
        off += 6
    return flags


def install_toy_format():
    TOY_TOKENS = {
        ms.sym("Tutorial_Movement_Tutorial"): "tutorial",
        ms.sym("Tutorial_Strikes_Tutorial"): "tutorial",
        ms.sym("Prologue"): "prologue",
        ms.sym("CurrentMission"): "mission",
    }

    def _decode_container(text):
        try:
            flags = toy_decode(text)
        except Exception as exc:
            raise ms.SkipNotReady("not a toy container: %r" % exc)
        return "base64", text, flags  # signature games not needed; keep simple

    def _skip_targets(blob, mode):
        flags = toy_decode(blob.decode() if isinstance(blob, (bytes, bytearray)) else blob)
        targets = []
        for key, word in TOY_TOKENS.items():
            if key in flags and flags[key] != 1:
                if mode == "tutorials" and word == "mission":
                    continue
                targets.append((key, word))
        return targets

    def _apply_targets(blob, targets, mode):
        flags = toy_decode(blob.decode() if isinstance(blob, (bytes, bytearray)) else blob)
        notes = []
        for token in targets:
            key = token[0] if isinstance(token, (list, tuple)) else token
            if key in flags:
                if flags[key] != 1:
                    flags[key] = 1
                    notes.append("0x%08x -> completed" % key)
            else:
                raise ms.SkipNotReady("target key 0x%08x missing from blob" % key)
        return _toy_rebuild(flags), notes

    def _toy_rebuild(flags):
        out = bytearray(b"TOY1")
        for key, value in sorted(flags.items()):
            out += b"\x00" + key.to_bytes(4, "little") + bytes([value])
        out += b"\xff"
        return base64.b64encode(bytes(out)).decode()

    # patch the format hooks used by rewrite_blob_for_skip/compute_and_apply.
    # _decode_container returns (name, raw_blob); make the toy blob keep its base64 text
    def decode_hook(text):
        try:
            toy_decode(text)
        except Exception as exc:
            raise ms.SkipNotReady("not a toy container: %r" % (exc,))
        return "base64", text.encode()

    def encode_hook(encoding, blob):
        # _apply_targets returns base64 *text* for this toy; decode_container keeps the
        # base64 text as the "blob", so re-encoding is just passing the text through.
        return blob if isinstance(blob, str) else blob.decode()

    def targets_hook(blob, mode):
        return _skip_targets(blob, mode)

    def apply_hook(blob, targets, mode):
        return _apply_targets(blob, targets, mode)

    ms._decode_container = decode_hook
    ms._encode_container = encode_hook
    ms._skip_targets = targets_hook
    ms._apply_targets = apply_hook
    return TOY_TOKENS


def fresh_profile():
    flags = {
        ms.sym("Tutorial_Movement_Tutorial"): 0,
        ms.sym("Tutorial_Strikes_Tutorial"): 0,
        ms.sym("Prologue"): 0,
        ms.sym("CurrentMission"): 0,
        ms.sym("SomeOtherStuff"): 0,
    }
    blob = toy_encode(flags)
    return {
        "version": 8,
        "created": 1,
        "player": {"PlayerDataBag": {"Name": "Toy", "GameplayState": blob}},
        "opponents": [],
        "gamestate": blob,
        "gameplaystate": blob,
    }


def check(cond, label):
    status = "PASS" if cond else "FAIL"
    print("  [%s] %s" % (status, label))
    return bool(cond)


def main():
    install_toy_format()
    failures = 0
    tmp = tempfile.mkdtemp(prefix="missionskip-test-")
    try:
        state_path = os.path.join(tmp, "state.json")
        with open(state_path, "w", encoding="utf-8") as f:
            json.dump(fresh_profile(), f)

        print("== offline tool: dry run then apply (in-process; toy format is monkeypatched)")
        args = types.SimpleNamespace(state=state_path, mode="all", yes=False)
        out, rc = capture(lambda: ms.do_skip(args))
        failures += not check("dry run" in out, "dry run prints the plan")
        with open(state_path, encoding="utf-8") as f:
            before = json.load(f)
        failures += not check(before["gamestate"] == fresh_profile()["gamestate"], "dry run changed nothing")

        args = types.SimpleNamespace(state=state_path, mode="all", yes=True)
        out, rc = capture(lambda: ms.do_skip(args))
        failures += not check("rewritten" in out, "apply reports the rewrite (rc=%d)" % rc)
        with open(state_path, encoding="utf-8") as f:
            after = json.load(f)
        flags = toy_decode(after["gamestate"])
        failures += not check(flags[ms.sym("Tutorial_Movement_Tutorial")] == 1, "tutorial 1 completed")
        failures += not check(flags[ms.sym("Prologue")] == 1, "prologue completed")
        failures += not check(flags[ms.sym("CurrentMission")] == 1, "current mission completed")
        failures += not check(flags[ms.sym("SomeOtherStuff")] == 0, "unrelated content untouched")
        failures += not check(os.path.exists(state_path + ".mission-skip-backup"), "backup written")
        failures += not check(after["player"]["PlayerDataBag"]["GameplayState"] == after["gameplaystate"],
                              "mirrored GameplayState in sync")
        persisted = after.get("MissionSkip", {}).get("targets", {})
        failures += not check(len(persisted.get("gamestate", [])) >= 3, "gamestate targets persisted")
        failures += not check(len(persisted.get("gameplaystate", [])) >= 3, "gameplaystate targets persisted")

        print("== autosave re-apply cannot stomp the skip")
        unskipped_blob = fresh_profile()["gamestate"]
        reapplied = ms.apply_to_blob(unskipped_blob, after, "all", field="gamestate")
        flags = toy_decode(reapplied)
        failures += not check(flags[ms.sym("CurrentMission")] == 1, "client's fresh autosave gets the skip re-applied")
        failures += not check(flags[ms.sym("SomeOtherStuff")] == 0, "still no collateral damage")

        print("== F11 flag path (server hook, in-memory State object)")
        flagdir = os.path.join(tmp, "LocalServer")
        os.makedirs(flagdir, exist_ok=True)
        shim_state = os.path.join(flagdir, "state.json")
        shutil.copy2(state_path, shim_state)
        # reset profile to unskipped so the flag has something to do
        with open(shim_state, "w", encoding="utf-8") as f:
            json.dump(fresh_profile(), f)
        flag_path = os.path.join(flagdir, "mission_skip.request")
        with open(flag_path, "w", encoding="utf-8") as f:
            json.dump({"request": "skip", "mode": "all"}, f)

        class FakeState:
            def __init__(self, path):
                self.path = path
                self.lock = _RLock()
                with open(path, encoding="utf-8") as f:
                    self.data = json.load(f)
            def save(self):
                tmp2 = self.path + ".tmp"
                with open(tmp2, "w", encoding="utf-8") as f:
                    json.dump(self.data, f, indent=1)
                os.replace(tmp2, self.path)

        class _RLock:
            def __enter__(self):
                return self
            def __exit__(self, *a):
                return False

        state_obj = FakeState(shim_state)
        consumed = ms.apply_pending_flag(state_obj)
        failures += not check(consumed, "flag consumed")
        failures += not check(not os.path.exists(flag_path), "flag moved aside (.done)")
        failures += not check(os.path.exists(flag_path + ".done"), "done marker present")
        flags = toy_decode(state_obj.data["gamestate"])
        failures += not check(flags[ms.sym("CurrentMission")] == 1, "server-side consumption completed the current mission")
        flags = toy_decode(state_obj.data["gameplaystate"])
        failures += not check(flags[ms.sym("Prologue")] == 1, "server-side consumption completed the prologue")

        print("== safety: a corrupt blob never reaches disk")
        bad = dict(fresh_profile())
        bad["gamestate"] = base64.b64encode(b"NOT-A-CONTAINER-AT-ALL").decode()
        badpath = os.path.join(tmp, "bad-state.json")
        with open(badpath, "w", encoding="utf-8") as f:
            json.dump(bad, f)
        args = types.SimpleNamespace(state=badpath, mode="all", yes=True)
        out, rc = capture(lambda: ms.do_skip(args))
        failures += not check(rc == 2, "corrupt blob -> refusal (rc=2, saw rc=%d)" % rc)
        with open(badpath, encoding="utf-8") as f:
            unchanged = json.load(f)
        failures += not check(unchanged["gamestate"] == bad["gamestate"], "corrupt blob untouched on disk")

    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    print()
    if failures:
        print("%d FAILURE(S)" % failures)
        return 1
    print("all mission-skip tests passed")
    return 0


def capture(fn):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rc = fn()
    return buf.getvalue(), rc


if __name__ == "__main__":
    sys.exit(main())
