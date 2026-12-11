# TriadWars Gore Pack (v2) - native dismemberment & gibbing

A port of **sdmod's Sleeping Dogs gore mod**
([`mods/gore`](https://github.com/matteo101man/sdmod/tree/main/mods/gore)) to
TriadWars - same engine generation (UFG), so the whole mechanism transfers:
shoot a body part and the limb **collapses to its stump on every LOD and
shadow**, and real **gib props** (head, brain, arms, hands, legs, feet,
heart, liver, lung, gut, meat chunks) tumble out with blood from the game's
own decal spawner.

The feature set follows Garry's Mod gore packs (Dinky's / Zippy's Enhanced):
per-limb severing, headshots, explosion gibs, corpse gibbing - not a screen
tint.

## How it ships (Build-48 debug menu pack)

The Build-48 menu ships as a binary (`TriadWars-Menu (1).zip` on `main`) with
no source and no plugin API, so the gore pack installs as a **dinput8
proxy DLL** next to it:

```
TriadWars/
  dinput8.dll          <- this build (gore runtime + dinput8 forwarder)
  dinput8_48.dll       <- the menu's dinput8.dll from TriadWars-Menu (1).zip,
                          renamed (the proxy loads it; without it the proxy
                          falls back to System32\dinput8.dll and only gore
                          is active)
  gore.ini             <- optional config (defaults are fine)
  gore/                <- gib content (copy from gore/assets/)
     gore.bix, gore.big, g_hd1.xml ... g_mt3.xml
  TW_MenuLog.txt       <- status log (written by both the menu and gore)
```

### Hotkeys (logged to `TW_MenuLog.txt`)

| Key | Action |
|-----|--------|
| F5  | log a status line (severed victims, gib counts, mount state) |
| F6  | master on/off (installs/removes all 7 detours) |
| F7  | dismemberment toggle |
| F8  | blood decals toggle |
| F9  | gore intensity cycle (1 / 2 / 3 / 4 / 6 / 8 - scales blood) |

Everything is also available to the in-process Build-48 menu as C exports
(`GoreHotkey*`) should a future menu build want rows.

## What is hooked (all RVAs disasm-verified against `TriadWars.exe` v1.0.0.48)

| Target | RVA | Purpose |
|--------|-----|---------|
| `CDC::DrawSkinnedModel` | `0x6370` | tags the drawn instance's sim-uid, drains `GoreFrame` |
| `Skinning::DrawSkinnedModel` | `0x223C0` | substitutes severed bones (inverse + transform arrays) |
| `CDC::DrawRigidModel` | `0x61B0` | hides rigid attachments on severed bones |
| `BulletManager::ApplyDamage` | `0x4E0A30` | records exact impact point per victim |
| `HealthComponent::ApplyHealthDamage` | `0x5BEC30` | kill/corpse detection -> sever evaluation |
| `HealthComponent::SetHealth` | `0x5EC650` | kill-signal fallback probe |
| `SpawnDecals` | `0x211C40` | blood: trampolined decal bursts |

Every prologue is byte-audited at install time **and** by
`tests/test_signatures.py` against the real executable (63 checks); a
mismatched build refuses to patch.

Engine calls used (see `tw_addresses.h`): `GetBoneIndex`, `GetPositionWS`,
`GetComponentOfType/Next`, `FindPropertySet`, `NewLoadXML`, `SpawnObject`,
`QueueDelete`, `SetMotionType`, `SetVelocity/Angular`, `LoadBigFileIndex`,
`StringToSymbol`, `SpawnDecals`.

## Build

```sh
PYTHON=python3 gore/tools/build_proxy.sh     # needs: pip install ziglang pefile
python3 gore/tools/run_tests.py              # 203 checks (core + menu + signatures)
```

`gore/dist/dinput8.dll` is the deliverable (x64 PE, exports
`DirectInput8Create` / `DllCanUnloadNow` / `DllGetClassObject`).

## Content

`gore/assets/` is copied verbatim from sdmod's `mods/gore/`: `gore.big`
(9.9 MB of gib meshes/materials), `gore.bix` (its big-file index) and the 18
loose gib PropertySet XMLs (`g_hd1..g_mt3.xml`).  At runtime the pack mounts
`gore/gore.bix` through `LoadBigFileIndex` and registers the XMLs through
`PropertySetManager::NewLoadXML`; until PropertySetManager exists it retries
once a frame, so startup order never matters.

## Source map

| File | Role |
|------|------|
| `gore_tw.cpp` / `gore_tw.h` | the port: classification, severing, gib spawn, `GoreFrame` queues |
| `gore_hooks.cpp` / `gore_hooks.h` | detours, trampolines, ThreadSet-suspend patching, hotkey exports |
| `gore_signatures.h` | the 7 hook signatures (RVA + prologue bytes) |
| `tw_addresses.h` | disasm-verified Build-48 address table |
| `gore_proxy.c` / `dinput8.def` | dinput8 forwarder to `dinput8_48.dll`, F5-F9 watcher |
| `gore_core.*`, `gore_menu.*`, `gore_overlay.*` | portable state/menu-row model (unit-tested; no menu rows on Build-48) |
| `gore_log.h` | `TW_Log` -> `TW_MenuLog.txt` |
| `tests/` | 203 checks: core formulas, menu row behaviour, signature audit vs the exe |

## Deferred (documented gaps)

* Screen-blood overlay (no ImGui on the Build-48 pack; `ScreenBlood` flag is
  inert).
* Ground-ray blood pools (`CastRay` not resolved) - pools are decal bursts.
* Melee-only severing without a prior bullet hit (no hit-position source).
* `SetVelocity` vs `SetAngularVelocity` slot assignment is RE-guided but
  untested in-game.
