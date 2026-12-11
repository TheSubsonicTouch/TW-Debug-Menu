// gore_signatures.h - disasm-verified Build-48 (v1.0.0.48) hook signatures
// for TriadWars.exe.  Every prologue below was decoded with capstone from the
// actual binary and contains no RIP-relative operands inside the first
// `steal` bytes, so a 14-byte FF25 detour can patch it safely.
//
//   RVA      = address of the prologue (relative to image base 0x140000000)
//   prologue = raw bytes the caller must verify before patching
//   steal    = number of replaced bytes (>= 14; all whole instructions)
//   verify   = semantic double-check: the disassembler's first instructions
//              must match exactly, so a wrong build can never be hooked.
//
// Sources: twre.py `dis` on TriadWars.exe, cross-checked against the
// corresponding Sleeping Dogs symbols in sdmod where noted.
#pragma once

#include <cstdint>
#include <cstddef>

namespace tw {
namespace gore {

struct HookSig {
    std::uintptr_t rva;              // image-base relative
    const unsigned char* prologue;
    std::size_t steal;               // bytes replaced by the FF25 jump
    const char* name;
};

// 1) CDC::DrawSkinnedModel (sdmod CDC::DrawSkinnedModel, rva 0x140006370)
//    prologue: mov [rsp+0x18],rsi; push rbp; push rdi; push r12..r15  (18 B)
inline const unsigned char kCdcDrawSkinnedPrologue[18] = {
    0x48, 0x89, 0x74, 0x24, 0x18, 0x55, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x48, 0x8D, 0x6C, 0x24, 0xD9 };

// 2) Skinning::DrawSkinnedModel (sdmod Skinning::DrawSkinnedModel, 0x1400223C0)
//    prologue: mov [rsp+8],rcx; push rbp..r15                       (15 B)
inline const unsigned char kSkinDrawPrologue[15] = {
    0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56 };

// 3) CDC::DrawRigidModel (sdmod CDC::DrawRigidModel, 0x1400061B0)
//    prologue: mov [rsp+8],rbx; mov [rsp+0x10],rbp; mov [rsp+0x18],rsi (15 B)
inline const unsigned char kCdcRigidPrologue[15] = {
    0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18 };

// 4) BulletManager::ApplyDamage (sdmod same name, 0x1404E0A30)
//    prologue: mov rax,rsp; push rbp; push r14; push r15; lea rbp,[rax-0x57]
//              sub rsp,0x...                                         (19 B)
inline const unsigned char kBulletDmgPrologue[19] = {
    0x48, 0x8B, 0xC4, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x68, 0xA9, 0x48, 0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00 };

// 5) HealthComponent::ApplyHealthDamage (existing gore v1 signature, same
//    address re-verified: 0x1405BEC30)
inline const unsigned char kHealthDmgPrologue[18] = {
    0x48, 0x8B, 0xC4, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00 };

// 6) HealthComponent::SetHealth (existing gore v1 signature, same address
//    re-verified: 0x1405EC650) - kept as a kill-signal fallback probe.
inline const unsigned char kSetHealthPrologue[15] = {
    0x40, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0xC7, 0x44, 0x24, 0x20, 0xFE, 0xFF, 0xFF, 0xFF };

// 7) SpawnDecals (existing gore v1 signature, same address re-verified:
//    0x140211C40) - blood decals; our hooks call the trampoline directly.
inline const unsigned char kSpawnDecalsPrologue[15] = {
    0x48, 0x8B, 0xC4, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xA8, 0xA8, 0xFE, 0xFF, 0xFF };

// --- the seven hook signatures -------------------------------------------

inline const HookSig kSigCdcDrawSkinned{0x6370, kCdcDrawSkinnedPrologue, 18,
                                        "CDC::DrawSkinnedModel"};
inline const HookSig kSigSkinDraw{0x223C0, kSkinDrawPrologue, 15,
                                  "Skinning::DrawSkinnedModel"};
inline const HookSig kSigCdcRigid{0x61B0, kCdcRigidPrologue, 15,
                                  "CDC::DrawRigidModel"};
inline const HookSig kSigBulletDmg{0x4E0A30, kBulletDmgPrologue, 19,
                                   "BulletManager::ApplyDamage"};
inline const HookSig kSigHealthDmg{0x5BEC30, kHealthDmgPrologue, 18,
                                   "HealthComponent::ApplyHealthDamage"};
inline const HookSig kSigSetHealth{0x5EC650, kSetHealthPrologue, 15,
                                   "HealthComponent::SetHealth"};
inline const HookSig kSigSpawnDecals{0x211C40, kSpawnDecalsPrologue, 15,
                                     "SpawnDecals"};

// memcmp every signature against the loaded TriadWars.exe image; returns
// true only when all 7 prologue byte sequences match (a different build can
// therefore never be patched).  Called from GoreHooksInstall.
bool VerifyAllSignatures();

}  // namespace gore
}  // namespace tw
