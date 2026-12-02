# Mission Skip — Triad Wars (Build 48)

Skips the prologue, the tutorials and the mission you are currently on, and
marks them completed/passed — applied to the save, the same way the Debug
Menu itself rewrites `state.json`.

## Status

**The save container is cracked and verified.** The `gamestate` blob is an
ASCII byte list holding a `TC01&` container:

```
0x00  4   'TC01' magic
0x04  1   0x26 '&'
0x05  3   00 07 00
0x08  8   u64 LE per-save nonce
0x10  32  mission name (ASCII, NUL-padded)
0x30  4   u32 LE total container length (== blob length)
0x34  N   payload, scrambled with a custom 32-byte-key stream cipher
len-4  4   u32 LE sym-CRC32 of the *decrypted* payload
```

The cipher, lifted from `TriadWars.exe` (`0x14053c1e0`) and the trailer CRC
(sym-CRC32, the same CRC-32/MPEG-2 variant the game uses for symbols) were
confirmed against two real saves; decoding and re-encoding round-trips
**byte-identically** on both, CRC included. Run it read-only against your own
profile:

```
python MissionSkip\mission_skip.py --verify
```

**What this buys you today:** `--verify` proves your profile parses and
round-trips cleanly; `--report` decodes the container and lists the
progression symbol hashes inside it (most resolve to known tutorial /
progression names). You do not need to send the file around any more.

**What is still missing for the actual skip:** the rule for *which flag
records mark the current mission complete*. The payload tail tracks
progression as `(symbol hash, 1)` records, but the objective/step hashes for
story missions are game assets that are not in the client strings table or
the public `gamedb.json` dump, and both real samples sit *before* their
missions complete, so no completion transition is visible in them. Flipping
flags by guess would silently corrupt the save, so `--skip` and the F11 hook
refuse to write — they never corrupt the save, and F11 requests end in
`mission_skip.request.failed` with the reason.

**To finish, I need one more save from you:** a `state.json` captured AFTER
the current mission completed. The reliable way to get one:

1. In-game, complete the mission you are on (or trigger the game's own
   `COMPLETE_MISSION` / `ADVANCE_MISSION` debug command if you know the
   sequence for your build),
2. quit to the desktop (so the save is written),
3. run `python MissionSkip\mission_skip.py --report` on it or send it over.

Diffing it against the pre-completion save reveals exactly which flag records
to rewrite; then `_skip_targets`/`_apply_targets` get filled in and the skip
becomes real. Until then everything else (proxy, F11 flag, server hook,
autosave re-apply, offline tool, installer, restore) is built and tested —
22/22 plumbing tests pass, plus 16 codec checks against a synthetic `TC01&`
container in `tests/test_tc01_codec.py`.

## What is in this folder

| file | what it is |
|---|---|
| `tw_mission_skip_proxy.c` / `.def` | source of the proxy DLL (F11 hotkey → writes a request flag) |
| `dinput8.dll` | pre-built proxy (x86_64). Build 48's DLL is renamed `dinput8_48.dll` and chained, so the Debug Menu keeps working |
| `mission_skip.py` | the rewrite engine + offline CLI (`--skip`, `--verify`, `--status`, `--clear`, `--report`, `--selftest`) |
| `install_mission_skip.py` | one-shot installer for the game folder (proxy + server hook), plus `--restore` |
| `LocalServer_mission_skip_shim.py` | installed as `LocalServer/mission_skip.py`; lets `handlers.py` load the engine |
| `tests/run_tests.py` | end-to-end tests against a toy container format (format hooks monkeypatched) — 22 checks, all passing |
| `tests/test_tc01_codec.py` | round-trip/CRC checks for the `TC01&` codec against a synthetic container — 16 checks, all passing |

## Install (game closed)

1. Copy this whole `MissionSkip` folder into the game folder (the one with
   `TriadWars.exe`), i.e. `<game>\MissionSkip\`.
2. Run:

   ```
   python MissionSkip\install_mission_skip.py --game-dir .
   ```

   It will:
   - rename your Build 48 `dinput8.dll` → `dinput8_48.dll` (Debug Menu intact)
     and put the proxy in its place;
   - copy `mission_skip.py` + the LocalServer shim, and patch
     `LocalServer/handlers.py` (backed up first as
     `handlers.py.before-mission-skip`) with four small hooks. If any anchor
     doesn't match, it restores the backup and changes nothing else.

3. Launch the game. **Press F11** to request a skip. The request is consumed
   on the next server request and the skip is written into the save and into
   every later autosave (persisted under the `MissionSkip` key in the profile —
   it's not a client data bag, the game never sees it).
4. Skip applies on the next save load — quit to the main menu (or restart).
   It is not live during an in-progress mission.

No Python? Use the offline tool with the game closed:

```
python MissionSkip\mission_skip.py --report      # decode + inspect the save (read-only)
python MissionSkip\mission_skip.py --verify      # prove the codec round-trips your blobs (read-only)
python MissionSkip\mission_skip.py --skip        # dry run
python MissionSkip\mission_skip.py --skip --yes  # write it (one-time backup kept)
python MissionSkip\mission_skip.py --status      # show what was applied
python MissionSkip\mission_skip.py --clear       # remove the persisted skip
```

## Undo

- `python MissionSkip\install_mission_skip.py --game-dir . --restore` —
  removes the proxy (restores Build 48 `dinput8.dll`), reverts `handlers.py`
  from its backup, removes the shim.
- Undoing the skip itself: restore the one-time backup
  (`state.json.mission-skip-backup`) next to `state.json`.
- `MissionSkip\mission_skip.py --clear` only removes the persisted skip
  marker; it does not revert the save.

## How it works

- The Debug Menu's Build 48 DLL already edits `LocalServer/state.json` to
  unlock jobs/rivals/favours. The proxy DLL does the same kind of thing, with
  an F11 hotkey instead of a menu: it writes
  `<game>\LocalServer\mission_skip.request` containing simply
  `{"request": "skip", "mode": "all"}`. No code injection, no hooks into the
  game process; the DLL only wraps DirectInput (chains to the renamed Build 48
  menu DLL) and watches for F11.
- The LocalServer consumes the flag on its next request
  (`serializedplayerdata`, `gameplaystate` save, `playersavegame` save),
  rewrites the `gameplaystate`/`gamestate` blobs, mirrors the mirrored
  `GameplayState` inside `player.PlayerDataBag`, persists the skip target set,
  saves the profile, and moves the flag to `mission_skip.request.done`
  (or `.failed` with the error if anything went wrong — never silent).
- The persisted target set is re-applied to every subsequent client autosave,
  so the client cannot overwrite the skip with its own save data.

## Limits (read me)

- **Mission-complete flag rule pending.** The container codec is confirmed
  (see Status). What is not confirmed is which symbol hashes mark the
  current mission complete, so `_skip_targets`/`_apply_targets` refuse to
  flip anything and `--skip` stops with `Refusing to write`; F11 requests end
  up in `mission_skip.request.failed` (nothing is corrupted). One
  post-mission-complete `state.json` is all that is missing.
  Everything around them — persistence, autosave re-application, the F11
  path, the offline tool, backups, restore — is implemented and covered by
  `tests/run_tests.py` and `tests/test_tc01_codec.py`.
- The proxy is x86_64. If your `TriadWars.exe` is 32-bit, say so and I'll
  rebuild with `-target x86-windows-gnu`.
- Not live during an in-progress mission; applies on next load (your choice).
- The server rewrite can't flip the *in-memory* client state mid-mission; it
  rewrites what the server stores/serves.

## What I need from you

1. **A `state.json` captured AFTER the current mission completes.** Finish
   the mission you are on, quit to the desktop so the save is written, then
   `python MissionSkip\mission_skip.py --report` on it (read-only) or send
   me the file. That one diff turns the skip from "refused, safely" into
   "verified".
2. Whether to commit this pack to the branch (`MissionSkip/` folder). Right
   now everything in `MissionSkip/` is uncommitted and `work/` is scratch.
