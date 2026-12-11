// gore_tw.h - the real dismemberment runtime for TriadWars (Build 48 exe).
//
// This is the port of sdmod's Sleeping Dogs gore mod (mods/gore/gore.cc) to
// TriadWars, using the disasm-verified addresses in tw_addresses.h.  It owns
// everything game-side: skeleton queries, limb classification, sever state,
// gib spawning, and the deferred GoreFrame queues.  gore_hooks.cpp provides
// the trampolines and calls into these entry points; nothing here patches
// game memory itself.
//
// Windows + TriadWars.exe only, but no ImGui and no menu types.
#pragma once

#include <cstdint>

namespace tw {
namespace gore {
namespace rt {

// Resolves engine function pointers from the fixed Build-48 addresses and
// loads gore.ini.  Safe to call more than once; returns false when a core
// address does not look like the expected function (prologue spot-check).
bool ResolveOnce();

// True once ResolveOnce() has succeeded.
bool Resolved();

// Per-frame service (drained from the draw hooks, rate-limited): preloads
// gib property sets, mounts gore.bix, spawns queued gibs, retries physics,
// runs stump spurts / blood pools, GCs gibs, sweeps stale state.
void GoreFrame();

// --- hooks (trampolines come from gore_hooks.cpp) -------------------------

using CdcSkinnedFn = void (*)(void* self, void* view, void* binding,
                              void* rootMat, void* pose,
                              unsigned instanceUid);
using CdcRigidFn = void (*)(void* self, void* view, void* binding,
                            void* rootMat, void* pose);
using SkinDrawFn = void (*)(void* skinning, void* params);
using BulletDmgFn = unsigned long long (*)(void*, void*, void*, void*,
                                           unsigned long long);
using HealthDmgFn = unsigned long long (*)(void*, int, void*, void*,
                                           unsigned long long);

// CDC::DrawSkinnedModel entry: tags the thread-local draw uid (self+0x28 ->
// SimObject uid) so the Skinning hook knows whose mask to apply, then calls
// the trampoline.
void HookCdcSkinned(void* self, void* view, void* binding, void* rootMat,
                    void* pose, unsigned instanceUid, CdcSkinnedFn tramp);

// Skinning::DrawSkinnedModel: substitutes severed bones in a ring-buffer copy
// of the inverse/xform arrays (params +0x20 inv, +0x30 xform, +0x3C count,
// +0xA1 cache flag - layout disasm-verified on 0x1400223C0, same as SD),
// draws, restores.
void HookSkinDraw(void* skinning, void* params, SkinDrawFn tramp);

// CDC::DrawRigidModel: hides rigid attachments whose binding bone (+0x98
// word) is severed on the drawn instance.
void HookCdcRigid(void* self, void* view, void* binding, void* rootMat,
                  void* pose, CdcRigidFn tramp);

// BulletManager::ApplyDamage: records the exact impact point per victim
// (hitInfo +0xAC pos, +0xB8 normal) and allows shooting limbs off corpses;
// then runs the original.
unsigned long long HookBulletDmg(void* mgr, void* a2, void* a3, void* a4,
                                 unsigned long long a5, BulletDmgFn tramp);

// HealthComponent::ApplyHealthDamage: kill/corpse detection around the
// original call; evaluates severing with the merged recent-hit data.
unsigned long long HookHealthDmg(void* self, int damage, void* attacker,
                                 void* hitRecord, unsigned long long maybeProj,
                                 HealthDmgFn tramp);

// --- status (menu / hotkeys read these) -----------------------------------

std::uint32_t SeveredVictims();
std::uint32_t GibsAlive();
std::uint32_t GibsSpawned();
bool GibsLoaded();      // property sets resolved at least once
bool BigMounted();      // gore.bix mounted

// Blood decal trampoline (original SpawnDecals) handed over by the hook
// installer so the runtime can place decal bursts without a hook-table hop.
void SetDecalsTrampoline(unsigned long long (*fn)(void*, int));

}  // namespace rt
}  // namespace gore
}  // namespace tw
