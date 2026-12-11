// TriadWars.exe (Build48) — reverse-engineered addresses, disasm-verified.
// Base: /home/user/reverse/exe/TriadWars.exe  ImageBase 0x140000000
// Regenerate/extend via extracted/LocalServer/tools/twre.py (dis/func/calls/xref).
#pragma once
#include <cstdint>

namespace tw {

// ---- Rendering (verified; parallel structure to sdmod's SD:DE builds) ----
inline constexpr std::uintptr_t kCdcDrawSkinnedModel   = 0x140006370; // (self,view,binding,rootMat,pose@stack) shared body 0x1400063B6
inline constexpr std::uintptr_t kCdcDrawRigidModel     = 0x1400061B0; // same args; binding boneIdx word at +0x98, mask/flags word +0x9A, bone xforms [binding+0x18] stride 0x30
inline constexpr std::uintptr_t kSkinningDrawSkinned   = 0x1400223C0; // params: +0x18 cache key, +0x30 transform, +0x3C count, +0xA1 cache flag (restore at 0x140022A7A)

// ---- Damage / death ----
inline constexpr std::uintptr_t kApplyHealthDamage      = 0x1405BEC30; // (self, ?, attacker, hitRecord) victim [self+0x28], hp [self+0x54]/+0x74, deadflag [so+0x78]
inline constexpr std::uintptr_t kSetHealth             = 0x1405EC650;
inline constexpr std::uintptr_t kSpawnDecals           = 0x140211C40;

// ---- Skeleton / animation ----
inline constexpr std::uintptr_t kGetBoneIndex          = 0x1401F3890; // (skel, hash): hka=[skel+8], table=[skel+0x10] {u32 hash,u32 idx}, namecount=[hka+0x30]
// CreatureOf (TW form, from fn 0x140189290): comp = GetComponentOfType(so, uidAnim); creature = [comp+0x98];
// gate [creature+0x1B8] != 0; skeleton = [creature+0x1E0].  (uidAnim below.)

// ---- Components / sim objects ----
inline constexpr std::uintptr_t kGetComponentOfType    = 0x1401C8AE0; // (SimObject*, typeUid)
inline constexpr std::uintptr_t kGetComponentNext      = 0x1401C8B40;
inline constexpr std::uintptr_t kSimObjectManagerFind  = 0x1401C8770; // (name hash*) -> SimObject*
inline constexpr std::uintptr_t kSimObjectManagerGlobal= 0x1423F2510; // global passed by Find thunk at 0x1401C84C0+0xC0
// Type-uid globals seen feeding GetComponentOfType: 0x1422ED1A0, 0x1422EE318 (animation-comp family — verify identity)
// (RigidBodyComponent uid TBD: scan GetComponentOfType callers whose result feeds [x+0xA8].)

// ---- Property sets / content ----
inline constexpr std::uintptr_t kFindPropertySet       = 0x140229E70; // (const qSymbol* name) -> PropertySet* (entry+0x68)
inline constexpr std::uintptr_t kPropertySetManagerGlobal = 0x1423FF590;
inline constexpr std::uintptr_t kLoadBigFileIndex      = 0x1402377D0; // (path, dbg, ?) -> index entry ([entry+0x78]=1 when cached)
inline constexpr std::uintptr_t kQueueStream           = 0x140239320;
// NewLoadXML: TBD (NOT 0x140FD06F0 — that was Scaleform)

// ---- Spawning / deletion ----
inline constexpr std::uintptr_t kSpawnObject           = 0x14063DF30; // (qSymbol* name, PropertySet*, qMatrix44* xf, int flags(5=DontCare), ?, ?)
inline constexpr std::uintptr_t kSpawnObjectWrapper    = 0x14063DEB0; // skybox-style convenience wrapper
// QueueDelete: TBD (standalone `mov rdx,rcx; lea rcx; jmp` thunk not found; find via corpse cleanup path)

// ---- RigidBody ----
inline constexpr std::uintptr_t kSetMotionType         = 0x1400C7220; // (self, u32) packed bits [self+0x110] &=~0x3C0 | type; switch {0x40,0x80,0x100,0x180} on [rb+0xA8]
inline constexpr std::uintptr_t kSetVelocity           = 0x1400B64F0; // (self, const float* v)  havok wrapper vtable slot +0xC0  [unverified which of lin/ang]
inline constexpr std::uintptr_t kSetAngularVelocity    = 0x1400B6A00; // (self, const float* v)  slot +0xB0 [unverified twin]
inline constexpr std::uintptr_t kSetVelocityAndAngular = 0x1400B6950; // (self, lin*, ang*)
inline constexpr std::uintptr_t kRigidBodyLazyInit     = 0x1400B6070; // called when [rcx+0xA8] havok ptr null; global [1423D73C8]
inline constexpr std::uintptr_t kHavokVecCall          = 0x140E8CA30; // internal: pack/copy vec3 to havok

// ---- Misc ----
inline constexpr std::uintptr_t kInflateCandidate      = 0x1400BCF80; // [rcx+0x108], table [rcx+0x80] loop -> 0xE8BD20
inline constexpr std::uintptr_t kGetMotionTypeGetter   = 0x1400BF4E0; // reads [rb+0xA8]->[+0x4C]&0x1F; "UFG::PhysicsObjectProperties"

// ---- NEW (segment 2) ----
inline constexpr std::uintptr_t kGetPositionWS         = 0x1401F6280; // (pose, boneIdx, out mat) — call with (creature+0xF0, idx, out); TU order matches SD
inline constexpr std::uintptr_t kGetQsTransformLS      = 0x1401F6410; // pose cluster sibling (not needed v1)
inline constexpr std::uintptr_t kNewLoadXML            = 0x1402276D0; // (const char* path, bool* found) — hashes path, find-or-load via 0x1402272F0; PropertySet* returned (status in eax ok — sdmod logs it only)
inline constexpr std::uintptr_t kQueueDelete           = 0x1400A9680; // (obj*) dedup key [obj+0x18], node[+0x20]=obj, queue global 0x1423D37E0, locked
inline constexpr std::uintptr_t kBulletApplyDamage     = 0x1404E0A30; // (BulletMgr global, hitInfo*, ?, ?, ?) — caller 0x1404E2630; hit pos candidate [arg2+0xAC] (vec3 written pre-call); VERIFY at runtime
inline constexpr std::uintptr_t kBulletManagerGlobal   = 0x1425D6868;
inline constexpr std::uintptr_t kStringToSymbol        = 0x1401C34F0; // (const char* name, int seed=-1) -> u32 symbol/uid  (used by component-type registry at 0x1416141F0)
inline constexpr std::uintptr_t kUidAnimGlobal         = 0x1422ED1A0; // AnimationComponent type uid (loaded by fn 0x140189290: comp=GetComponentOfType(so,uid); creature=[comp+0x98])
inline constexpr std::uintptr_t kRigidBodyUidCandidate = 0x1422E72D0; // cross-check vs kStringToSymbol("default-component-RigidBody",-1) at runtime
// CreatureOf (verified chain from 0x140189290): comp=GetComponentOfType(so,[kUidAnimGlobal]); creature=[comp+0x98];
//   gate [creature+0x1B8]!=0; skeleton=[creature+0x1E0]; hka=[skel+0x08]; parents int16=[hka+0x18]; count=[hka+0x20]; bone table=[skel+0x10] {u32 hash,u32 idx}
// CDC::DrawRigidModel binding: boneIdx word at +0x98, second word +0x9A, bone xforms [binding+0x18] stride 0x30
// Deferred (v1 no-op): CastRay/RayCastData::Init, OnDeath, HitReaction::Handle, FXManager::CreateEffect, ObjectResourceManager Preload/Instance
// GetOrm candidate (unverified): fn 0x1404552B9 -> global 0x1425B21C0

// ---- SD (sdmod) reference — TW deltas documented in comments above ----
// ApplyHealthDamage SD 0x5221C0 -> TW 0x5BEC30 (+0x9CB70); GetBoneIndex SD 0x1B94E0 -> TW 0x1F3890 (+0x3A410)
// TW hitRecord: ApplyHealthDamage reads only [rsi+0x3c] & [rsi] — SD:DE +0x08/+0xF8/+0x110 layout NOT confirmed.

} // namespace tw
