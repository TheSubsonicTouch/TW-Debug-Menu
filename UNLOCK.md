# Unlock all content — what the press does, and what makes the game playable

**UNLOCK > Unlock all content** in the debug menu, and the local server it talks to.

The press used to be one long function in the menu: it read the game's extracted object
database (`LocalServer/devdata/gamedb.json`, 15 MB of analysis data that the server ships
*without*) and wrote every upgrade, weapon and piece of clothing into `state.json`. On a
fresh install there is no such file, so the menu said so and the game stayed as it was -
three tutorial jobs, no event, seven empty rival turfs, and a wardrobe that only had what
the shops sold.

That work is split in two now, along the line the two halves actually run on:

| Where | What it does | Files |
| --- | --- | --- |
| **the menu** (`dinput8.dll`) | decides the profile is unlocked: `UnlockBag.All`, an empty job board, a joined event. Nothing else | [`camera/patch/unlock_all_content.cpp`](../camera/patch/unlock_all_content.cpp), applied by [`camera/patch/apply_unlock_patch.py`](../camera/patch/apply_unlock_patch.py) |
| **the server** (`LocalServer`) | fills the profile from the catalogue files it ships, once, the first time it sees the flag - and opens the job board, the event, the rivals and the street | [`localserver/state.py`](state.py) `ensure_playable`, [`localserver/unlock_rules.py`](unlock_rules.py) |

Neither half needs the other's data: the menu needs no game database, and the server needs
no new files dropped next to it.

## What the player gets

Pressing it once, then opening the jobs, shop or events screen:

| | before | after |
| --- | --- | --- |
| Enforcer / triad level | 1 | 50 (the top of the game's own XP ladder) |
| Money | 25,000 clean / 5,000 dirty / 0 gold | 500,000 / 5,000,000 / 1,000,000 |
| Enforcer upgrades | 2 | all 145, including the two with no favour card ("Health Regen Cap II" and "V") |
| Favour cards | 2 | all 137, the two free-to-play-only ones included |
| Weapons | none | all 130 models (3,638 objects in the data are 130 guns listed per level) |
| Vehicles | none | all 247 |
| Wardrobe | none | 835 pieces, and all 28 outfits (12 of them non-player models) |
| Turf | an empty block, safehouse 1 | five rackets, every building at level 10 |
| Rival turfs | seven empty sites | seven built ones, five rackets and a level 6-9 safehouse each |
| Job board | the tutorial's first rung | all 116 jobs, rotated |
| Event | nothing running | a challenge, started and joined, a week ahead |
| Rival cooldowns | 10 minutes after a raid | none - every site stays on the map |
| Street | 6 paid encounters an hour | no cap; crime scenes stay on the map |

It is one-way from there: the fill happens once, so what the player spends, sells, raids or
demolishes stays that way. Removing `UnlockBag` from `state.json` (or just its `"All"`) is
how the README says to go back to the story ladder, and nothing else in the profile is
undone.

## Why the server fills it, rather than the menu

* The catalogues are already there: `data/store_items.json` (every shop), `data/favour_upgrades.json`
  (the 137 cards), and two files added for this - `data/enforcer_upgrades.json` (all 145)
  and `data/weapons.json` (one object per gun model). The menu would have to parse all of
  them to do the same job, which is exactly the dependency that failed before.
* The server is the side that knows the profile's shape: `state.py` builds it, so it can
  fill it with the same `favour_instance` / `inventory_item` / `racket_instance` helpers
  that the rest of the server uses, and the result cannot be a bag half the client rejects.
* It can be re-run. A profile that was flagged by an older build, or edited by hand, or
  restored from a backup, is filled the same way - on the next load, or the next request.

The menu still has to be the one to *ask*, because it is the only side that can read a key
press.

## What was wrong with the old press, in the end

Four separate things, all fixed here:

1. **It needed a file the server does not ship.** `gamedb.json` is analysis data (see
   `tools/gamedb.py`); the server's `devdata/` folder is not part of the package. The press
   now needs nothing but `state.json`.
2. **It wrote content the server then ignored.** `EnforcerUpgradesBag` with `Item2: 0`
   means "slotted 0" rather than "owned"; the server writes `Item2: null`, which the client
   reads as "not slotted". A weapon was written with `AccountID: "1"` whatever the profile's
   account was.
3. **It set a triad level that does not exist.** `PlayerDataBag.TriadLevel` is not a field
   of the client's player bag (the level comes from `EnforcerXP`), and it set racket levels
   to 10 on turf *buildings* that start at 1 without the build points to hold them.
4. **It could not be re-run.** It cleared and rewrote the bags and set the balances, so a
   second press undid everything bought in between.

## Turning it on and off without the menu

`tools/unlock.py` is the same switch from a command line, for a build without the menu or a
profile that has to be fixed by hand:

    python localserver/tools/unlock.py status    # locked or unlocked, and whether the server filled it
    python localserver/tools/unlock.py on        # what the press writes - the flag, an empty board, a joined event
    python localserver/tools/unlock.py off       # delete UnlockBag; the rivals go back to bare

`on` writes no bags, balances or levels, exactly like the press: the fill still happens in
`state.ensure_playable` on the server's next read. `off` is the "delete UnlockBag" of the
READMEs, done without hand-editing an indented file. Both want the game and the server
closed (the server keeps `state.json` in memory), or `--force`.

`tools/test_unlock.py` checks that `on` writes what the press writes and that `off` removes
it, and the drop folder's SETUP.txt points at it, so a player never has to open the JSON.

## The data files

Two of the server's catalogue files are new, built from the game's own object database by
scripts in `localserver/tools/` (each explains what it does, and why the numbers are what
they are):

```
python tools/enforcer_upgrades.py [gamedb.json]   # 145 upgrades, 8 without a card
python tools/weapons.py [gamedb.json]             # 130 weapon models from 6,395 objects
python tools/gold_store.py [gamedb.json]          # the Gold Store's 9 gold packs
python tools/unlock_rules.py [gamedb.json]        # max XP and the cardless upgrades
```

`tools/unlock_rules.py` writes `data/unlock_rules.json`, the two constants that are *game*
data rather than server data (the XP of level 50, and the upgrades with no favour card).
`localserver/unlock_rules.py` reads it together with the catalogues and is the single
Python definition of "what the unlocked profile holds"; the menu's C++ half and the
server's `ensure_playable` are both checked against it.

## Tests

```sh
cd localserver/tools
python test_unlock.py       # UnlockBag.All: the fill, the board, the cards, the contacts
python test_shops.py        # every catalogue and every purchase, the Gold Store included
python test_endpoints.py    # all 112 request paths answered, and a session end to end
python test_raids.py        # rivals: bare when locked, built when unlocked
python test_jobs.py test_exports.py test_activities.py test_looks.py

cd ../../localserver/tools && python smoke_test.py --port 8443   # against a running server
python ../../camera/tools/run_tests.py                          # including the press itself
```

`camera/tools/run_tests.py`'s last suite compiles the real `unlock_all_content.cpp` against
the menu's own JSON tree, runs it on a throw-away profile, and then runs the server's python
on the result - so "the menu flags it" and "the server fills it" are checked as one thing.

## Limits, stated plainly

* **Not run in the game.** There is no copy of `TriadWars.exe` in this repository. The
  server's half is exercised by the suites above; the menu's half writes three JSON keys,
  and the test shows the server reading them.
* **The shipped DLL is not rebuilt.** `TriadWars-Menu (1).zip` carries build 48, which was
  not built from the published sources (see `camera/README.md`). This repository can build
  a DLL with the camera, the attach row and the new press; using it in place of build 48
  means losing build 48's own sections.
* **Gold is not bought, it is paid out.** The Gold Store's packs are priced in gold and pay
  the "clean money" ladder the errands pay; the original shop took real money through Steam,
  which cannot happen offline. Its two mixed bundles ("Underground Bundle" and friends) sell
  their gold only - the items they bundled are not described by any table this server has.
