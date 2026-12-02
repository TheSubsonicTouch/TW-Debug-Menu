# Unlock All + Unstuck — companion for the Triad Wars Debug Menu

Your menu's **Unlock All Content already works**; keep using it normally.
This companion adds **F9 Unstuck (Enter/continue)** without modifying the
compiled Build 48 menu. **F8 is an optional unlock fallback**, not a replacement
for the menu entry. No C++ menu sources were found in the release/tag archives
checked; GitHub's automatic source archives contain a packaged DLL, not the
menu's C++ project.

The installer also removes the old MissionSkip server hooks when their backup
is available. It does not replace your normal LocalServer implementation.

- **F8 — optional Unlock All fallback.** One press (in-game) unlocks everything the normal
  local server can offer: all 116 jobs, the weekly event/challenge, all 137
  favour cards at any level, rival turfs without post-raid cooldown, the
  street payout cap lifted — plus the content itself: every enforcer
  upgrade, every vehicle and every clothing piece from the game's own
  `gamedb.json`, Enforcer/Triad at level 50 and rackets at tier 10, Face raised above any
  rank, all favours fresh. It writes the same `UnlockBag.All` flag the
  Debug Menu's "Unlock all content" entry writes, then **touches
  `LocalServer\handlers.py` so the running server re-reads the profile on its
  next request** (that reload is built into the normal server; no server
  changes are installed). The whole thing is idempotent — pressing F8
  twice is harmless.
- **F9 — Unstuck.** Sends one **Enter** into the game. For the "Press
  Enter / Continue" boards and dialogs whose input is dead — mission
  complete screens, job boards, NPC dialogue. It injects the keystroke at
  the OS input level (and posts a `WM_KEYDOWN`/`WM_KEYUP` pair to the
  window as a fallback), but whether the game accepts synthetic input still needs in-game testing.
  Hotkeys only act while this game is foreground. Press it as many times as you need; the menu's own F10 (panic
  reset) is untouched.

## Install (game closed)

```
python install_unlock_all.py --game-dir <your Triad Wars folder>
```

(or run it with the game folder as the current directory, no `--game-dir`)

What the installer does, in order:

1. **Reverts the old MissionSkip local-server hooks** (this is the "back to
   the normal local server" step): restores `LocalServer\handlers.py` from
   its `.before-mission-skip` backup if one exists, removes the
   `LocalServer\mission_skip.py` shim and any pending `mission_skip.request*`
   files. If you never installed MissionSkip, this step prints
   "nothing to revert". (A `mission-skip-rule.json` you may have created is
   left alone — it's your taught data; delete it by hand if you want it gone.)
2. **Chains the proxy**: `TriadWars.exe` loads `dinput8.dll` (this proxy).
   It forwards everything to `dinput8_48.dll`, which is your Debug Menu
   renamed once by the installer — the menu keeps working exactly as
   before — and falls back to the system DirectInput if the menu is
   absent (the game still runs, only the menu is missing).
3. **Installs `LocalServer\unlock_all.py`** — the engine F8 runs.

Launch the game as usual (`Play-TriadWars.bat`). Use the menu’s existing
**Unlock All Content** entry as before. Only if you want the fallback, press
**F8** once after the world loads; the unlock lands on the game's next request to the local
server, so quit to the menu (or restart) to see it fully applied. Press
**F9** whenever a board or dialog wants Enter and won't take it.

## Verify

- `python LocalServer\unlock_all.py --dry-run` — prints what it would
  change, writes nothing.
- `TW_MenuLog.txt` (next to `TriadWars.exe`) — one line per F8/F9 press
  and the proxy's startup line (chained-to-menu or system fallback).
- `python LocalServer\tools\test_unlock.py` — the normal server's own
  checks for the `UnlockBag.All` flag (all should pass).

## Undo

```
python install_unlock_all.py --game-dir <your Triad Wars folder> --restore
```

Removes the proxy and puts your Debug Menu DLL back as `dinput8.dll`,
removes `LocalServer\unlock_all.py`, and re-applies the MissionSkip revert
(no-op if already done). Your profile keeps its data — `UnlockBag.All`
and the granted items stay in your save; delete the `UnlockBag` block in
`LocalServer\state.json` by hand if you want the story ladder back.
The one-time backups (`dinput8.dll.before-unlockall`,
`state.json.before-unlock-<utc>`) are always kept.

## Notes & honest limits

- **F8 re-applies your own profile** — it fills what your account is
  missing; it's additive and safe to press again later.
- **F9 is a keystroke, not a magic "finish the mission" button.** It
  continues boards/dialogs that are *waiting for input*. If a screen is
  stuck because the local server never told the client a board/mission is
  complete (a different failure mode), Enter doesn't help — the screens
  described in the frozen-board fix notes need the server to answer
  completely, which the normal server does for the standard boards.
- **The Debug Menu itself is untouched** — Build 48's DLL is only
  renamed. There is no supported way to add entries into the menu's UI
  (no menu C++ sources were found in the checked release/tag archives); F8/F9 are the equivalents, available
  everywhere in the game.
- This pack replaced the MissionSkip pack — see the PR notes and the
  closed PR #2 for that path's history.
- Proxy is x86_64 (the game is 64-bit). Rebuild: `python3 -m ziglang cc
  -target x86_64-windows-gnu -shared -O2 tw_unlock_all_proxy.c
  tw_unlock_all_proxy.def -o dinput8.dll -lkernel32 -luser32`
  (ziglang via `pip install ziglang`).

## Validation status

Installer/profile tests can run without Windows. The DLL can be cross-compiled
here, but DLL chaining, Python launch via F8, and F9 input acceptance have **not
been tested in the actual game**. F9 cannot guarantee recovery of every stuck
action, a blocked input handler, or a missing server response. Weapons are
excluded from the fallback grants. Back up your game folder and save first.

Run the isolated installer smoke test: `python test_installer.py`. It uses a
temporary fake game folder, including reinstall and restore checks.
