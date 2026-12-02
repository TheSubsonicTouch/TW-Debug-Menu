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

**How the skip actually works now: it learns from your own saves.** No flag
hash is guessed. The tool diffs a `state.json` captured before the mission
completes against one captured after, and derives a *completion rule* — the
exact record bytes that change, the flag-region hashes that get set, and the
fixup-table/length/CRC consequences. Applying the rule is verified
byte-for-byte against the taught "before" image; if anything differs, it
refuses and writes nothing.

Your two uploaded saves are such a pair:

- `state.json` — captured while on **Intro - Vehicle Chase Operation**
- `state (1).json` — captured later, on **Intro - Choose Turf**
  (i.e. *after* Vehicle Chase Operation completed and the game advanced)

So the skip for that mission is teachable right now:

```
python MissionSkip\mission_skip.py --learn "before.json" "after.json" --state "before.json"
```

That writes `mission-skip-rule.json` next to your save. From then on:

- `python MissionSkip\mission_skip.py --skip --state <your state.json> --yes`
  applies it offline (one-time backup kept), and
- **F11** in-game consumes the request on the next server request and applies
  the rule on the next save load, persisting it inside the profile
  (`MissionSkip.rule`) so every autosave keeps it in place.

Verified end-to-end on copies of your real saves: learn → skip → `--verify`
passes, the resulting blob loads as **Intro - Choose Turf** with a matching
CRC, and the autosave re-apply path re-patches stale blobs (and is a no-op on
already-patched ones). `tests/test_learn_rule.py` covers the same flow
against a synthetic container and against your real pair (read-only).

**Honesty note:** applying the rule makes the save byte-identical to your
"after" save — it grants that exact end state, not a minimal "mission done"
bit. If the after-save was captured hours into the next mission, anything
you did in it is granted as well. To teach a *clean* rule, capture the
after-save as early as possible (ideally the moment the mission completes,
before playing on). Each mission needs its own before/after pair taught the
same way; the rule for one mission never fires on another (it refuses by
mission name, frame offset and taught bytes).

## What is in this folder

| file | what it is |
|---|---|
| `tw_mission_skip_proxy.c` / `.def` | source of the proxy DLL (F11 hotkey → writes a request flag) |
| `dinput8.dll` | pre-built proxy (x86_64). Build 48's DLL is renamed `dinput8_48.dll` and chained, so the Debug Menu keeps working |
| `mission_skip.py` | the rewrite engine + offline CLI (`--learn`, `--skip`, `--verify`, `--status`, `--clear`, `--report`, `--selftest`) |
| `install_mission_skip.py` | one-shot installer for the game folder (proxy + server hook), plus `--restore` |
| `LocalServer_mission_skip_shim.py` | installed as `LocalServer/mission_skip.py`; lets `handlers.py` load the engine |
| `tests/run_tests.py` | end-to-end tests against a toy container format (format hooks monkeypatched) — 22 checks, all passing |
| `tests/test_tc01_codec.py` | round-trip/CRC checks for the `TC01&` codec against a synthetic container — 16 checks, all passing |
| `tests/test_learn_rule.py` | learn/apply round trips on a synthetic pair + your real pair (read-only) — all checks passing |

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

3. Teach the rule once (game closed):

   ```
   python MissionSkip\mission_skip.py --learn before.json after.json --state <your state.json>
   ```

   (`mission-skip-rule.json` lands next to the state file; or pass `--rule <path>`.)
4. Launch the game. **Press F11** to request a skip. The request is consumed
   on the next server request and the skip is written into the save and into
   every later autosave (persisted under the `MissionSkip` key in the profile —
   it's not a client data bag, the game never sees it). Without a taught
   rule, F11 refuses safely (`mission_skip.request.failed` carries the reason).
4. Skip applies on the next save load — quit to the main menu (or restart).
   It is not live during an in-progress mission.

No Python? Use the offline tool with the game closed:

```
python MissionSkip\mission_skip.py --report      # decode + inspect the save (read-only)
python MissionSkip\mission_skip.py --verify      # prove the codec round-trips your blobs (read-only)
python MissionSkip\mission_skip.py --learn before.json after.json --state before.json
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

- **One-shot rules (e.g. a single turf raid) are taught the same way** — with
  `--learn ... --oneshot`. Unlike a mission skip, a one-shot rule is **not**
  persisted in the profile: it applies once, and only to a save that still
  holds the taught "before" bytes. Press F11 after playing the action once
  and the tool reports it as already applied instead of granting it twice.
  There is no always-available "+1 raid / +5000" button: each in-game delta
  is taught from one real sample, and applying it elsewhere is refused.
- **The skip is taught, not guessed — one before/after pair per mission.**
  `--learn` needs a `state.json` from before and after the mission completes;
  it refuses to learn from incomparable saves (different flag-frame offset,
  unparsable region) and `--skip` refuses to apply a rule to a mission it
  wasn't taught on, or to any save whose bytes don't match the taught
  "before" image. Nothing is ever flipped speculatively.
- **Applying the rule grants the taught end state.** See the honesty note in
  Status — capture the after-save right when the mission completes.
- **Tutorials/prologue flip without a learned rule** (that path is
  evidence-based and tested); story missions need their taught rule.
  See `tests/run_tests.py` and `tests/test_learn_rule.py`.
- The proxy is x86_64. If your `TriadWars.exe` is 32-bit, say so and I'll
  rebuild with `-target x86-windows-gnu`.
- Not live during an in-progress mission; applies on next load (your choice).
- The server rewrite can't flip the *in-memory* client state mid-mission; it
  rewrites what the server stores/serves.

## Using it on your own save (game closed)

Your two uploaded saves are already a before/after pair for the mission you
were on, so:

```
python MissionSkip\mission_skip.py --learn "work/real/state.json" "work/real/state (1).json" --state "work/real/state.json" --rule mission-skip-rule.json
python MissionSkip\mission_skip.py --skip --state <your live state.json> --yes
```

(A `mission-skip-rule.json` taught from your pair is already staged at
`work/mission-skip-rule.json` — uncommitted, and regenerable at any time with
the first command.) To skip a *later* mission, repeat the `--learn` step with
that mission's own before/after pair.

## One-shot grants (recorded in-game actions, e.g. a turf raid)

Doing a turf raid changed exactly five counters in the save — raid counters
`+1`, `+5000` at one offset and `150 -> 124` at another — with **no** flag or
mission changes. To teach a one-shot rule for that single action:

```
python MissionSkip\mission_skip.py --learn before.json after.json --state <write target> --rule turf-raid-rule.json --oneshot
copy <your pre-action state.json> <live state.json>   # only if you want the grant again
copy turf-raid-rule.json <live folder>\mission-skip-rule.json
:: in game, press F11 — the save is rewritten as if the action had happened
```

Notes that matter:

- A one-shot rule is **not** persisted in the profile; the F11 handler loads
  `mission-skip-rule.json` next to the live `state.json` each time. Swap the
  file back to the mission-completion rule (or delete it) when you're done.
- The grant only fires on a save holding the taught "before" bytes. If you
  already did the action (like the raid that produced `state-3.json`), the
  tool reports it as already applied and writes nothing.
- There is no "repeatable +5000" mode: one sample can only prove one delta,
  and the tool never applies it twice or to a save it wasn't taught on.

