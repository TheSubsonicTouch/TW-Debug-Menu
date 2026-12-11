// gore_tw.cpp - native dismemberment & gore runtime for TriadWars (Build 48
// executable), ported from sdmod's Sleeping Dogs gore mod
// (https://github.com/matteo101man/sdmod mods/gore/gore.cc).
//
// What it does, in one pass:
//   * hooks CDC::DrawSkinnedModel / Skinning::DrawSkinnedModel /
//     CDC::DrawRigidModel so bones marked severed collapse to their stump
//     (and rigid attachments on them disappear) for every LOD and shadow;
//   * hooks BulletManager::ApplyDamage to remember the exact impact point of
//     every bullet per victim, and HealthComponent::ApplyHealthDamage to
//     notice killing blows / corpse hits;
//   * classifies the hit against live bone world positions, marks the
//     skeleton subtree severed, spawns real gib props (sdmod's 18 PropertySets
//     from gore.bix/gore.big) with keyframed->simulated rigid bodies, and
//     lays down blood with the game's own decal spawner;
//   * drains all deferred work from GoreFrame() on the render thread.
//
// All engine addresses are disasm-verified against TriadWars.exe and live in
// tw_addresses.h; every hook additionally re-checks its prologue bytes at
// install time (gore_signatures.h).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "gore_tw.h"

#include "gore_core.h"
#include "gore_log.h"
#include "tw_addresses.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace tw {
namespace gore {
namespace rt {

namespace {

// ---------------------------------------------------------------------------
// Engine entry points (fixed Build-48 addresses; see tw_addresses.h)
// ---------------------------------------------------------------------------

using GetBoneIndexFn   = int (*)(void* skel, std::uint32_t hash);
using GetPositionWSFn  = void (*)(void* pose, int boneIdx, float* out16);
using GetComponentFn   = std::uint8_t* (*)(void* so, std::uint32_t uid);
using GetComponentNFn  = std::uint8_t* (*)(void* so, std::uint32_t uid,
                                           std::uint32_t, void* prev);
using FindSimFn        = void* (*)(void* manager, std::uint32_t uid);
using FindPropSetFn    = void* (*)(const void* qSymbolPtr);
using NewLoadXmlFn     = void* (*)(const char* path, bool* foundExisting);
using SpawnObjectFn    = void* (*)(const void* qSymbolPtr, void* propSet,
                                   const void* matrix, int flags, void*, void*);
using QueueDeleteFn    = void (*)(void* so);
using SetMotionFn      = void (*)(void* rb, std::uint32_t motionType);
using SetVec3Fn        = void (*)(void* rb, const float* v);
using InflateFn        = void (*)(void* rb, bool);
using LoadBigIndexFn   = char (*)(const char* path, bool dbg, void*);
using StringToSymbolFn = unsigned (*)(const char* name, int seed);
// SetHealth (disasm-verified): rcx = health comp ([+0x54]=hp, [+0x78]=dead
// flag), edx = new HP as INT, r8 forwarded to the death handler; firing it
// at 0 on a living comp runs the normal EvtEntityDied death path.
using SetHealthRawFn   = unsigned long long (*)(void* self, int hp, void* a3,
                                                void* a4, unsigned long long a5);
using SpawnDecalsFn    = unsigned long long (*)(void* self, int n);

GetBoneIndexFn   gGetBoneIndex;
GetPositionWSFn  gGetPositionWS;
GetComponentFn   gGetComponent;
GetComponentNFn  gGetComponentNext;
FindSimFn        gFindSimObject;
FindPropSetFn    gFindPropSet;
NewLoadXmlFn     gNewLoadXml;
SpawnObjectFn    gSpawnObject;
QueueDeleteFn    gQueueDelete;
SetMotionFn      gSetMotion;
SetVec3Fn        gSetVelocity;
SetVec3Fn        gSetAngularVelocity;
InflateFn        gInflate;
LoadBigIndexFn   gLoadBigFileIndex;
StringToSymbolFn gStringToSymbol;
SetHealthRawFn   gSetHealthRaw;
SpawnDecalsFn    gSpawnDecals;   // trampoline-provided by gore_hooks.cpp
std::uint32_t    gUidAnim;       // AnimationComponent type uid
std::uint32_t    gUidRigidBody;  // RigidBodyComponent type uid

// SpawnDecals trampoline is handed in by gore_hooks.cpp (hook table).
using DecalsFn = unsigned long long (*)(void*, int);
DecalsFn gDecalsTramp = nullptr;

bool g_resolved = false;

// Rate-limit GoreFrame: the skinned-draw hook fires many times per frame.
std::atomic<unsigned> g_frameDivider{0};

bool LooksLikeFn(const void* p, const unsigned char* expect, int n) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(p, &mbi, sizeof mbi) != sizeof mbi) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    if (prot != PAGE_EXECUTE_READ && prot != PAGE_EXECUTE_READWRITE &&
        prot != PAGE_EXECUTE_WRITECOPY && prot != PAGE_EXECUTE) {
        return false;
    }
    return std::memcmp(p, expect, static_cast<size_t>(n)) == 0;
}

// The tw::k* table stores LINK-TIME VAs (ImageBase 0x140000000); the game
// rebases under ASLR, so every absolute use must go through this.
std::uintptr_t Abs(std::uintptr_t va) {
    static const std::uintptr_t kImageBase = 0x140000000ull;
    const std::uintptr_t base =
        reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    return base + (va - kImageBase);
}

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

template <class T>
T Rd(const void* base, size_t off) {
    return *reinterpret_cast<const T*>(static_cast<const std::uint8_t*>(base) + off);
}

bool MemOK(const void* p, size_t n) {
    if (!p) return false;
    const auto* b = static_cast<const std::uint8_t*>(p);
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(b, &mbi, sizeof mbi) != sizeof mbi) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    const bool ok = prot == PAGE_READONLY || prot == PAGE_READWRITE ||
                    prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READ ||
                    prot == PAGE_EXECUTE_READWRITE ||
                    prot == PAGE_EXECUTE_WRITECOPY;
    if (!ok) return false;
    const auto* last = b + (n ? n - 1 : 0);
    if ((reinterpret_cast<uintptr_t>(b) & ~uintptr_t(0xFFF)) !=
        (reinterpret_cast<uintptr_t>(last) & ~uintptr_t(0xFFF))) {
        MEMORY_BASIC_INFORMATION m2{};
        if (VirtualQuery(last, &m2, sizeof m2) != sizeof m2) return false;
        if (m2.State != MEM_COMMIT || (m2.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
            return false;
    }
    return true;
}

// qSymbol uid = CRC32 (poly 0x04C11DB7, MSB first, seed ~0), case-sensitive.
// Byte-for-byte the algorithm sdmod's content.cc uses, which matches the
// game's own StringToSymbol (0x1401C34F0).
std::uint32_t Hash32(const char* s) {
    static std::uint32_t table[256];
    if (!table[1]) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k)
                c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
            table[i] = c;
        }
    }
    std::uint32_t h = 0xFFFFFFFFu;
    for (; *s; ++s) h = (h << 8) ^ table[((h >> 24) ^ static_cast<std::uint8_t>(*s)) & 0xFF];
    return h;
}

std::uint32_t Hash32Upper(const char* s) {
    char buf[96];
    size_t i = 0;
    for (; s && s[i] && i + 1 < sizeof buf; ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        buf[i] = (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A'))
                                         : static_cast<char>(c);
    }
    buf[i] = '\0';
    return Hash32(buf);
}

std::uint64_t gRng = 0x5A17C3E91234567Full;
std::uint32_t NextRand() {
    std::uint64_t x = gRng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    gRng = x;
    return static_cast<std::uint32_t>((x * 0x2545F4914F6CDD1Dull) >> 32);
}
float RandRange(float lo, float hi) {
    return lo + (static_cast<float>(NextRand() & 0xFFFFu) / 65535.f) * (hi - lo);
}

bool VecNonZero(const float v[3]) {
    return (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) > 1e-6f;
}
void Normalize3(const float in[3], float out[3],
                float fx = 0.f, float fy = 0.f, float fz = 1.f) {
    const float lenSq = in[0] * in[0] + in[1] * in[1] + in[2] * in[2];
    if (lenSq > 1e-8f) {
        const float inv = 1.f / sqrtf(lenSq);
        out[0] = in[0] * inv; out[1] = in[1] * inv; out[2] = in[2] * inv;
    } else {
        out[0] = fx; out[1] = fy; out[2] = fz;
    }
}
float DistSq3(const float a[3], const float b[3]) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}

// ---------------------------------------------------------------------------
// Config ([gore] in gore.ini next to TriadWars.exe)
// ---------------------------------------------------------------------------

struct GoreCfg {
    bool enabled            = true;
    int bulletThreshold     = 20;
    int meleeThreshold      = 20;
    int explosionThreshold  = 15;
    bool alwaysHeadshotKill = true;
    bool fullGibExplosion   = true;
    bool bloodSpurts        = true;
    bool bloodPools         = true;
    int maxGibs             = 24;
    int gibLifetimeSec      = 15;
    bool protectPlayer      = true;
    bool debugLog           = true;
};
GoreCfg gCfg;
char gIniPath[MAX_PATH]{};

int IniInt(const char* key, int def) {
    if (!gIniPath[0]) return def;
    return static_cast<int>(GetPrivateProfileIntA("gore", key, def, gIniPath));
}

void LoadConfig() {
    wchar_t full[MAX_PATH];
    GetModuleFileNameW(nullptr, full, MAX_PATH);
    wchar_t* slash = wcsrchr(full, L'\\');
    if (slash) {
        wcscpy(slash + 1, L"gore.ini");
        WideCharToMultiByte(CP_ACP, 0, full, -1, gIniPath, MAX_PATH, nullptr, nullptr);
    }
    gCfg.enabled = IniInt("enabled", 1) != 0;
    gCfg.bulletThreshold = std::max(1, std::min(100, IniInt("bullet_threshold", 20)));
    gCfg.meleeThreshold = std::max(1, std::min(100, IniInt("melee_threshold", 20)));
    gCfg.explosionThreshold = std::max(1, std::min(100, IniInt("explosion_threshold", 15)));
    gCfg.alwaysHeadshotKill = IniInt("always_headshot_kill", 1) != 0;
    gCfg.fullGibExplosion = IniInt("full_gib_explosion", 1) != 0;
    gCfg.bloodSpurts = IniInt("blood_spurts", 1) != 0;
    gCfg.bloodPools = IniInt("blood_pools", 1) != 0;
    gCfg.maxGibs = std::max(4, std::min(64, IniInt("max_gibs", 24)));
    gCfg.gibLifetimeSec = std::max(5, std::min(120, IniInt("gib_lifetime_sec", 15)));
    gCfg.protectPlayer = IniInt("protect_player", 1) != 0;
    gCfg.debugLog = IniInt("debug_log", 1) != 0;
}

// ---------------------------------------------------------------------------
// SimObject / creature / skeleton access
// ---------------------------------------------------------------------------

// flags at +0x4C: bit14 = character, bit1 = "not spawnable/dead placeholder"
// (same layout sdmod verified on SD:DE; TW's ApplyHealthDamage reads the same
// word).
bool IsCharacterSimObject(void* so) {
    if (!MemOK(so, 0x4E)) return false;
    const std::uint16_t flags = Rd<std::uint16_t>(so, 0x4C);
    return (flags & 0x4000u) != 0 && (flags & 0x0002u) == 0;
}

void* LocalPlayer() {
    // skybox-verified kPlayerGlobal (RVA 0x23F25F8): the game stores the
    // player SimObject* there.  If unreadable, protection never matches.
    static const std::uint8_t* kPlayerSlot = [] {
        auto* baseAddr = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
        return baseAddr ? baseAddr + 0x23F25F8 : static_cast<const std::uint8_t*>(nullptr);
    }();
    if (!MemOK(kPlayerSlot, 8)) return nullptr;
    return *reinterpret_cast<void* const*>(kPlayerSlot);
}

bool IsProtectedTarget(void* so) {
    return !so || (gCfg.protectPlayer && so == LocalPlayer());
}

std::uint32_t SimUidOf(void* so) {
    // sdmod reads the uid at +0x48; verified indirectly on TW via
    // DeleteQueueNode's [obj+0x18]-keyed queue - both guarded by MemOK.
    if (!MemOK(so, 0x4C)) return 0u;
    return Rd<std::uint32_t>(so, 0x48);
}

bool IsLivingCharacter(void* so) {
    if (!MemOK(so, 0x68)) return false;
    const std::uint32_t count = Rd<std::uint32_t>(so, 0x60);
    std::uint8_t* tbl = Rd<std::uint8_t*>(so, 0x68);
    if (!tbl || count <= 6) return false;
    if (!MemOK(tbl, 0x68)) return false;
    std::uint8_t* health = Rd<std::uint8_t*>(tbl, 0x60);
    if (!health || !MemOK(health, 0x58)) return false;
    return (Rd<std::uint32_t>(health, 0x18) & 0xFE000000u) == 0xAA000000u &&
           Rd<float>(health, 0x54) > 0.f;
}

// kSimObjectTransform = +0x58, kTransformWorld = +0x80 (UFG SDK offsets,
// same engine generation as SD:DE where sdmod verified them).
bool WorldPosOf(void* so, float out[3]) {
    if (!MemOK(so, 0x60)) return false;
    std::uint8_t* tn = Rd<std::uint8_t*>(so, 0x58);
    if (!tn || !MemOK(tn, 0x80 + 64)) return false;
    const float* m = reinterpret_cast<const float*>(tn + 0x80);
    out[0] = m[12]; out[1] = m[13]; out[2] = m[14];
    return true;
}

// TW form (verified in fn 0x140189290): AnimationComponent via type uid, then
// creature at [anim+0x98].  sdmod reached the same creature through
// SimObject::GetBaseAnimation, which is fully inlined on TW.
void* CreatureOf(void* so) {
    if (!so || !gGetComponent || !gUidAnim) return nullptr;
    std::uint8_t* anim = gGetComponent(so, gUidAnim);
    if (!anim || !MemOK(anim, 0xA0)) return nullptr;
    return Rd<void*>(anim, 0x98);
}

void* SkelOf(void* creature) {
    if (!creature || !MemOK(creature, 0x1E8)) return nullptr;
    void* skel = Rd<void*>(creature, 0x1E0);
    return skel;
}

bool GetBoneWorldPos(void* creature, int boneIdx, float posOut[3],
                     float axisOut[3] = nullptr) {
    if (!creature || boneIdx < 0 || !gGetPositionWS) return false;
    void* skel = SkelOf(creature);
    if (!skel) return false;
    // Creature::GetBoneWorld == GetPositionWS(creature + 0xF0, ...): the pose
    // lives at creature+0xF0 (sdmod calls the pose function directly).
    alignas(16) float mat[16]{};
    gGetPositionWS(static_cast<std::uint8_t*>(creature) + 0xF0, boneIdx, mat);
    posOut[0] = mat[12]; posOut[1] = mat[13]; posOut[2] = mat[14];
    if (axisOut) {
        axisOut[0] = mat[0]; axisOut[1] = mat[1]; axisOut[2] = mat[2];
    }
    return true;
}

// ---------------------------------------------------------------------------
// Dismemberment state
// ---------------------------------------------------------------------------

constexpr std::uint32_t kMaxBones = 192;

enum LimbRegion : std::uint32_t {
    LIMB_NONE   = 0,
    LIMB_HEAD   = 1u << 0,
    LIMB_LARM_U = 1u << 1,
    LIMB_LARM_L = 1u << 2,
    LIMB_RARM_U = 1u << 3,
    LIMB_RARM_L = 1u << 4,
    LIMB_LLEG_U = 1u << 5,
    LIMB_LLEG_L = 1u << 6,
    LIMB_RLEG_U = 1u << 7,
    LIMB_RLEG_L = 1u << 8,
};

struct BoneMask {
    std::uint64_t lo = 0, hi = 0, ex = 0;
    std::uint8_t stumpBone[kMaxBones]{};
    bool Any() const { return (lo | hi | ex) != 0; }
    bool Test(std::uint32_t b) const {
        if (b < 64) return (lo & (1ull << b)) != 0;
        if (b < 128) return (hi & (1ull << (b - 64))) != 0;
        if (b < kMaxBones) return (ex & (1ull << (b - 128))) != 0;
        return false;
    }
    void Set(std::uint32_t b, std::uint8_t stump) {
        if (b < 64) lo |= (1ull << b);
        else if (b < 128) hi |= (1ull << (b - 64));
        else if (b < kMaxBones) ex |= (1ull << (b - 128));
        else return;
        stumpBone[b] = stump;
    }
};

struct DismemberState {
    BoneMask mask{};
    std::uint32_t severedRegions = 0;
    bool poolScheduled      = false;
    ULONGLONG createdMs     = 0;
    ULONGLONG lastDrawMs    = 0;   // last skinned draw we saw for this uid
    ULONGLONG lastCorpseHit = 0;
    void* obj              = nullptr;  // victim pointer at sever time
};

SRWLOCK gDismemberLock = SRWLOCK_INIT;
std::unordered_map<std::uint32_t, DismemberState> gDismemberMap;
std::atomic<std::size_t> gDismemberCount{0};

alignas(16) float gInvRing[64][kMaxBones][16];
std::atomic<std::uint32_t> gInvRingCursor{0};

thread_local std::uint32_t tDrawSimUid = 0;

struct DrawUidGuard {
    std::uint32_t prev;
    explicit DrawUidGuard(std::uint32_t uid) : prev(tDrawSimUid) { tDrawSimUid = uid; }
    ~DrawUidGuard() { tDrawSimUid = prev; }
};

// ---------------------------------------------------------------------------
// Last-hit tracking
// ---------------------------------------------------------------------------

struct LastHit {
    float pos[3]{};
    float normal[3]{};
    int damage       = 0;
    bool hasPos      = false;
    bool isExplosion = false;
    bool isMelee     = false;
    bool isBullet    = false;
    ULONGLONG tickMs = 0;
};

SRWLOCK gHitLock = SRWLOCK_INIT;
std::unordered_map<std::uint32_t, LastHit> gLastHitMap;

void RecordLastHit(std::uint32_t uid, const LastHit& h) {
    if (!uid) return;
    AcquireSRWLockExclusive(&gHitLock);
    gLastHitMap[uid] = h;
    ReleaseSRWLockExclusive(&gHitLock);
}

bool FetchRecentHit(std::uint32_t uid, ULONGLONG maxAgeMs, LastHit& out) {
    if (!uid) return false;
    const ULONGLONG now = GetTickCount64();
    bool ok = false;
    AcquireSRWLockShared(&gHitLock);
    auto it = gLastHitMap.find(uid);
    if (it != gLastHitMap.end() && now - it->second.tickMs <= maxAgeMs) {
        out = it->second;
        ok = true;
    }
    ReleaseSRWLockShared(&gHitLock);
    return ok;
}

// ---------------------------------------------------------------------------
// Deferred queues
// ---------------------------------------------------------------------------

enum GibId : int {
    GIB_HEAD1 = 0, GIB_HEAD2, GIB_HEAD3, GIB_BRAIN, GIB_EYE,
    GIB_ARM_UP, GIB_ARM_LO, GIB_HAND,
    GIB_LEG_UP, GIB_LEG_LO, GIB_FOOT,
    GIB_HEART, GIB_LIVER, GIB_LUNG, GIB_GUT,
    GIB_MEAT1, GIB_MEAT2, GIB_MEAT3,
    GIB_COUNT
};

const char* const kGibSetNames[GIB_COUNT] = {
    "object-physical-prop-StreamedObject-SDMOD_GoreHead1",
    "object-physical-prop-StreamedObject-SDMOD_GoreHead2",
    "object-physical-prop-StreamedObject-SDMOD_GoreHead3",
    "object-physical-prop-StreamedObject-SDMOD_GoreBrain",
    "object-physical-prop-StreamedObject-SDMOD_GoreEye",
    "object-physical-prop-StreamedObject-SDMOD_GoreArmUp",
    "object-physical-prop-StreamedObject-SDMOD_GoreArmLo",
    "object-physical-prop-StreamedObject-SDMOD_GoreHand",
    "object-physical-prop-StreamedObject-SDMOD_GoreLegUp",
    "object-physical-prop-StreamedObject-SDMOD_GoreLegLo",
    "object-physical-prop-StreamedObject-SDMOD_GoreFoot",
    "object-physical-prop-StreamedObject-SDMOD_GoreHeart",
    "object-physical-prop-StreamedObject-SDMOD_GoreLiver",
    "object-physical-prop-StreamedObject-SDMOD_GoreLung",
    "object-physical-prop-StreamedObject-SDMOD_GoreGut",
    "object-physical-prop-StreamedObject-SDMOD_GoreMeat1",
    "object-physical-prop-StreamedObject-SDMOD_GoreMeat2",
    "object-physical-prop-StreamedObject-SDMOD_GoreMeat3",
};

// Loose XMLs shipped next to the exe in gore\ (loaded through
// PropertySetManager::NewLoadXML once the manager exists).
const char* const kGibXmlPaths[GIB_COUNT] = {
    "gore\\g_hd1.xml", "gore\\g_hd2.xml", "gore\\g_hd3.xml",
    "gore\\g_brn.xml", "gore\\g_eye.xml",
    "gore\\g_aru.xml", "gore\\g_arl.xml", "gore\\g_hnd.xml",
    "gore\\g_lgu.xml", "gore\\g_lgl.xml", "gore\\g_ft.xml",
    "gore\\g_hrt.xml", "gore\\g_lvr.xml", "gore\\g_lng.xml",
    "gore\\g_gut.xml",
    "gore\\g_mt1.xml", "gore\\g_mt2.xml", "gore\\g_mt3.xml",
};

struct PendingGib { GibId gib; float pos[3]; float vel[3]; float angVel[3]; };
struct PendingDecal { std::uint32_t simUid; void* obj; int count; float delayMs; };
struct StumpSpurt {
    std::uint32_t simUid; void* obj; int stumpBone;
    ULONGLONG expiresAt; ULONGLONG nextPulseAt;
};
struct PendingPool { std::uint32_t simUid; void* obj; float fallbackPos[3]; ULONGLONG spawnAt; };
struct ActiveGib { std::uint32_t uid; void* obj; ULONGLONG spawnedAt; };
struct PendingGibPhysics {
    std::uint32_t uid; void* obj; float vel[3]; float angVel[3]; int frames;
};

SRWLOCK gQueueLock = SRWLOCK_INIT;
std::vector<PendingGib>    gPendingGibs;
std::vector<PendingDecal>  gPendingDecals;
std::vector<StumpSpurt>    gPendingSpurts;
std::vector<PendingPool>   gPendingPools;

bool gGibsResolved = false;     // property sets looked up at least once
int  gGibResolveAttempts = 0;
bool gBigMountTried = false;
bool gBigMounted = false;
void* gGibPropSets[GIB_COUNT]{};
std::uint32_t gGibSpawnSeq = 1;
std::deque<ActiveGib> gActiveGibs;
std::vector<PendingGibPhysics> gPendingGibPhysics;
std::vector<StumpSpurt> gActiveSpurts;
std::vector<PendingPool> gActivePools;
std::atomic<std::uint32_t> gGibsSpawned{0};

void EnqueueGib(GibId gib, const float pos[3], const float baseDir[3],
                float speedMin, float speedMax) {
    PendingGib g{};
    g.gib = gib;
    g.pos[0] = pos[0] + RandRange(-0.07f, 0.07f);
    g.pos[1] = pos[1] + RandRange(-0.07f, 0.07f);
    g.pos[2] = pos[2] + RandRange(-0.03f, 0.08f);
    float dir[3];
    Normalize3(baseDir, dir, RandRange(-1.f, 1.f), RandRange(-1.f, 1.f), 0.7f);
    const float spd = RandRange(speedMin, speedMax);
    g.vel[0] = dir[0] * spd + RandRange(-1.6f, 1.6f);
    g.vel[1] = dir[1] * spd + RandRange(-1.6f, 1.6f);
    g.vel[2] = dir[2] * spd + RandRange(1.4f, 3.8f);
    g.angVel[0] = RandRange(-10.f, 10.f);
    g.angVel[1] = RandRange(-10.f, 10.f);
    g.angVel[2] = RandRange(-10.f, 10.f);
    AcquireSRWLockExclusive(&gQueueLock);
    if (gPendingGibs.size() < 64) gPendingGibs.push_back(g);
    ReleaseSRWLockExclusive(&gQueueLock);
}

// Blood through the game's own decal spawner (no FXManager on this build):
// spawn `count` extra decal bursts on the victim after `delayMs`.  The menu
// intensity slider (1..8, default 3) scales the burst size.
void EnqueueDecal(std::uint32_t simUid, void* obj, int count, float delayMs) {
    if (!gCfg.enabled || !simUid) return;
    const float inten = State().intensity.load(std::memory_order_relaxed);
    count = static_cast<int>(static_cast<float>(count) * (inten / 3.f) + 0.5f);
    if (count < 1) count = 1;
    if (count > 8) count = 8;
    AcquireSRWLockExclusive(&gQueueLock);
    if (gPendingDecals.size() < 48)
        gPendingDecals.push_back({simUid, obj, count, delayMs});
    ReleaseSRWLockExclusive(&gQueueLock);
}

void EnqueueSpurt(std::uint32_t simUid, void* obj, int stumpBone) {
    if (!gCfg.bloodSpurts || !simUid || stumpBone < 0) return;
    const ULONGLONG now = GetTickCount64();
    AcquireSRWLockExclusive(&gQueueLock);
    if (gPendingSpurts.size() < 32)
        gPendingSpurts.push_back({simUid, obj, stumpBone, now + 2800ull, now});
    ReleaseSRWLockExclusive(&gQueueLock);
}

void ScheduleBloodPool(std::uint32_t simUid, void* obj, const float fallbackPos[3]) {
    if (!gCfg.bloodPools || !simUid) return;
    bool should = false;
    AcquireSRWLockExclusive(&gDismemberLock);
    auto& st = gDismemberMap[simUid];
    if (!st.createdMs) st.createdMs = GetTickCount64();
    if (!st.obj) st.obj = obj;
    if (!st.poolScheduled) { st.poolScheduled = true; should = true; }
    gDismemberCount.store(gDismemberMap.size(), std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&gDismemberLock);
    if (!should) return;
    PendingPool p{};
    p.simUid = simUid;
    p.obj = obj;
    std::memcpy(p.fallbackPos, fallbackPos, sizeof p.fallbackPos);
    p.spawnAt = GetTickCount64() + 1200ull;
    AcquireSRWLockExclusive(&gQueueLock);
    if (gPendingPools.size() < 32) gPendingPools.push_back(p);
    ReleaseSRWLockExclusive(&gQueueLock);
}

// ---------------------------------------------------------------------------
// Bone hashes + subtree marking
// ---------------------------------------------------------------------------

std::uint32_t gHashHead, gHashNeck, gHashPelvis, gHashSpine, gHashSpine1, gHashSpine2;
std::uint32_t gHashLClav, gHashLUArm, gHashLFarm, gHashLHand, gHashLUpTwist, gHashLForeTwist;
std::uint32_t gHashRClav, gHashRUArm, gHashRFarm, gHashRHand, gHashRUpTwist, gHashRForeTwist;
std::uint32_t gHashLThigh, gHashLCalf, gHashLFoot;
std::uint32_t gHashRThigh, gHashRCalf, gHashRFoot;

void InitBoneHashes() {
    gHashHead       = Hash32Upper("BIP01 HEAD");
    gHashNeck       = Hash32Upper("BIP01 NECK");
    gHashPelvis     = Hash32Upper("BIP01 PELVIS");
    gHashSpine      = Hash32Upper("BIP01 SPINE");
    gHashSpine1     = Hash32Upper("BIP01 SPINE1");
    gHashSpine2     = Hash32Upper("BIP01 SPINE2");
    gHashLClav      = Hash32Upper("BIP01 L CLAVICLE");
    gHashLUArm      = Hash32Upper("BIP01 L UPPERARM");
    gHashLFarm      = Hash32Upper("BIP01 L FOREARM");
    gHashLHand      = Hash32Upper("BIP01 L HAND");
    gHashLUpTwist   = Hash32Upper("BIP01 LUPARMTWIST");
    gHashLForeTwist = Hash32Upper("BIP01 L FORETWIST");
    gHashRClav      = Hash32Upper("BIP01 R CLAVICLE");
    gHashRUArm      = Hash32Upper("BIP01 R UPPERARM");
    gHashRFarm      = Hash32Upper("BIP01 R FOREARM");
    gHashRHand      = Hash32Upper("BIP01 R HAND");
    gHashRUpTwist   = Hash32Upper("BIP01 RUPARMTWIST");
    gHashRForeTwist = Hash32Upper("BIP01 R FORETWIST");
    gHashLThigh     = Hash32Upper("BIP01 L THIGH");
    gHashLCalf      = Hash32Upper("BIP01 L CALF");
    gHashLFoot      = Hash32Upper("BIP01 L FOOT");
    gHashRThigh     = Hash32Upper("BIP01 R THIGH");
    gHashRCalf      = Hash32Upper("BIP01 R CALF");
    gHashRFoot      = Hash32Upper("BIP01 R FOOT");
}

int BoneIdx(void* skel, std::uint32_t hash) {
    return (skel && gGetBoneIndex) ? gGetBoneIndex(skel, hash) : -1;
}

bool MarkSubtree(void* skel, int rootIdx, int stumpIdx,
                 const int* extraRoots, int extraCount, BoneMask& mask) {
    if (!skel || rootIdx < 0 || stumpIdx < 0 ||
        stumpIdx >= static_cast<int>(kMaxBones)) {
        return false;
    }
    std::uint8_t* hkaSkel = Rd<std::uint8_t*>(skel, 0x08);
    if (!hkaSkel || !MemOK(hkaSkel, 0x28)) return false;
    const std::int16_t* parents = Rd<const std::int16_t*>(hkaSkel, 0x18);
    const std::int32_t count    = Rd<std::int32_t>(hkaSkel, 0x20);
    if (!parents || count <= 0 || !MemOK(parents, static_cast<size_t>(count) * 2))
        return false;

    const int limit = (std::min)(count, static_cast<int>(kMaxBones));
    bool markedAny = false;
    for (int b = 0; b < limit; ++b) {
        int cur = b;
        for (int depth = 0; cur >= 0 && cur < count && depth < count; ++depth) {
            bool match = (cur == rootIdx);
            if (!match) {
                for (int e = 0; e < extraCount; ++e) {
                    if (extraRoots[e] >= 0 && cur == extraRoots[e]) {
                        match = true;
                        break;
                    }
                }
            }
            if (match) {
                mask.Set(static_cast<std::uint32_t>(b),
                         static_cast<std::uint8_t>(stumpIdx));
                markedAny = true;
                break;
            }
            cur = parents[cur];
        }
    }
    if (!markedAny) {
        static std::atomic<int> s_markLog{4};
        if (s_markLog.fetch_sub(1, std::memory_order_relaxed) > 0)
            TW_Log("gore: MarkSubtree no bones matched root=%d stump=%d count=%d skel=%p",
                   rootIdx, stumpIdx, count, skel);
    }
    return markedAny;
}

// ---------------------------------------------------------------------------
// Classification + severing
// ---------------------------------------------------------------------------

LimbRegion ClassifyHitLimb(void* actor, const float hitPos[3], int effectBone) {
    void* creature = CreatureOf(actor);
    void* skel = SkelOf(creature);
    if (!creature || !skel) return LIMB_NONE;

    struct Candidate { std::uint32_t hash; LimbRegion region; float bias; };
    static const Candidate kCandidates[] = {
        { gHashHead,   LIMB_HEAD,   -0.06f },
        { gHashLUArm,  LIMB_LARM_U,  0.00f },
        { gHashLFarm,  LIMB_LARM_L, -0.02f },
        { gHashLHand,  LIMB_LARM_L, -0.02f },
        { gHashRUArm,  LIMB_RARM_U,  0.00f },
        { gHashRFarm,  LIMB_RARM_L, -0.02f },
        { gHashRHand,  LIMB_RARM_L, -0.02f },
        { gHashLThigh, LIMB_LLEG_U,  0.00f },
        { gHashLCalf,  LIMB_LLEG_L, -0.02f },
        { gHashLFoot,  LIMB_LLEG_L, -0.02f },
        { gHashRThigh, LIMB_RLEG_U,  0.00f },
        { gHashRCalf,  LIMB_RLEG_L, -0.02f },
        { gHashRFoot,  LIMB_RLEG_L, -0.02f },
        { gHashSpine2, LIMB_NONE,    0.04f },
        { gHashSpine1, LIMB_NONE,    0.04f },
        { gHashSpine,  LIMB_NONE,    0.04f },
        { gHashPelvis, LIMB_NONE,    0.04f },
    };

    float queryPos[3]{};
    bool haveQuery = hitPos && VecNonZero(hitPos);
    if (haveQuery) {
        std::memcpy(queryPos, hitPos, sizeof queryPos);
    } else if (effectBone >= 0) {
        haveQuery = GetBoneWorldPos(creature, effectBone, queryPos);
    }
    if (!haveQuery) return LIMB_NONE;

    const int headIdx = BoneIdx(skel, gHashHead);
    if (headIdx >= 0) {
        float headPos[3]{};
        if (GetBoneWorldPos(creature, headIdx, headPos)) {
            headPos[2] += 0.06f;
            if (DistSq3(queryPos, headPos) <= 0.22f * 0.22f) return LIMB_HEAD;
        }
    }

    float bestScore = 0.55f;
    LimbRegion best = LIMB_NONE;
    for (const auto& c : kCandidates) {
        const int idx = BoneIdx(skel, c.hash);
        if (idx < 0) continue;
        float bpos[3]{};
        if (!GetBoneWorldPos(creature, idx, bpos)) continue;
        const float d = sqrtf(DistSq3(queryPos, bpos)) + c.bias;
        if (d < bestScore) { bestScore = d; best = c.region; }
    }
    return best;
}

const char* RegionName(LimbRegion r) {
    switch (r) {
        case LIMB_HEAD:   return "HEAD";
        case LIMB_LARM_U: return "L_UPPERARM";
        case LIMB_LARM_L: return "L_FOREARM";
        case LIMB_RARM_U: return "R_UPPERARM";
        case LIMB_RARM_L: return "R_FOREARM";
        case LIMB_LLEG_U: return "L_THIGH";
        case LIMB_LLEG_L: return "L_CALF";
        case LIMB_RLEG_U: return "R_THIGH";
        case LIMB_RLEG_L: return "R_CALF";
        default:          return "NONE";
    }
}

bool SeverLimb(void* actor, LimbRegion region, const float impulseDir[3],
               bool isExplosion, bool emitSound);

void FullGibExplosion(void* actor, const float blastDir[3]) {
    if (!IsCharacterSimObject(actor) || IsProtectedTarget(actor)) return;
    const std::uint32_t uid = SimUidOf(actor);
    if (!uid) return;

    const bool any =
        SeverLimb(actor, LIMB_HEAD,   blastDir, true, false) |
        SeverLimb(actor, LIMB_LARM_U, blastDir, true, false) |
        SeverLimb(actor, LIMB_RARM_U, blastDir, true, false) |
        SeverLimb(actor, LIMB_LLEG_U, blastDir, true, false) |
        SeverLimb(actor, LIMB_RLEG_U, blastDir, true, false);
    if (!any) return;

    float torsoPos[3]{};
    void* creature = CreatureOf(actor);
    void* skel = SkelOf(creature);
    const int spineIdx = skel ? BoneIdx(skel, gHashSpine1) : -1;
    if (!(spineIdx >= 0 && GetBoneWorldPos(creature, spineIdx, torsoPos))) {
        if (!WorldPosOf(actor, torsoPos)) return;
        torsoPos[2] += 0.95f;
    }
    const float upDir[3] = {
        blastDir ? blastDir[0] : 0.f,
        blastDir ? blastDir[1] : 0.f,
        1.0f,
    };
    EnqueueGib(GIB_HEART, torsoPos, upDir, 5.f, 10.f);
    EnqueueGib(GIB_LIVER, torsoPos, upDir, 5.f, 10.f);
    EnqueueGib(GIB_LUNG,  torsoPos, upDir, 4.5f, 9.5f);
    EnqueueGib(GIB_GUT,   torsoPos, upDir, 4.f, 8.5f);
    EnqueueGib(GIB_MEAT1, torsoPos, upDir, 5.f, 11.f);
    EnqueueGib(GIB_MEAT2, torsoPos, upDir, 5.f, 11.f);
    EnqueueGib(GIB_MEAT3, torsoPos, upDir, 5.f, 11.f);
    EnqueueDecal(uid, actor, 4, 0.f);
    ScheduleBloodPool(uid, actor, torsoPos);
    if (gCfg.debugLog) TW_Log("gore: full-gib explosion on simUid=%08X", uid);
}

bool SeverLimb(void* actor, LimbRegion region, const float impulseDir[3],
               bool isExplosion, bool emitSound) {
    (void)emitSound;  // no custom Wwise bank on TW
    if (region == LIMB_NONE || !IsCharacterSimObject(actor) ||
        IsProtectedTarget(actor)) {
        return false;
    }
    const std::uint32_t uid = SimUidOf(actor);
    if (!uid) return false;
    void* creature = CreatureOf(actor);
    void* skel = SkelOf(creature);
    if (!creature || !skel) return false;

    int rootIdx = -1, stumpIdx = -1;
    int extras[2] = { -1, -1 };
    int extraCount = 0;

    switch (region) {
        case LIMB_HEAD:
            rootIdx  = BoneIdx(skel, gHashHead);
            stumpIdx = BoneIdx(skel, gHashNeck);  // NEVER sever BIP01 NECK
            break;
        case LIMB_LARM_U:
            rootIdx  = BoneIdx(skel, gHashLUArm);
            stumpIdx = BoneIdx(skel, gHashLClav);
            extras[extraCount++] = BoneIdx(skel, gHashLUpTwist);
            extras[extraCount++] = BoneIdx(skel, gHashLForeTwist);
            break;
        case LIMB_LARM_L:
            rootIdx  = BoneIdx(skel, gHashLFarm);
            stumpIdx = BoneIdx(skel, gHashLUArm);
            extras[extraCount++] = BoneIdx(skel, gHashLForeTwist);
            break;
        case LIMB_RARM_U:
            rootIdx  = BoneIdx(skel, gHashRUArm);
            stumpIdx = BoneIdx(skel, gHashRClav);
            extras[extraCount++] = BoneIdx(skel, gHashRUpTwist);
            extras[extraCount++] = BoneIdx(skel, gHashRForeTwist);
            break;
        case LIMB_RARM_L:
            rootIdx  = BoneIdx(skel, gHashRFarm);
            stumpIdx = BoneIdx(skel, gHashRUArm);
            extras[extraCount++] = BoneIdx(skel, gHashRForeTwist);
            break;
        case LIMB_LLEG_U:
            rootIdx  = BoneIdx(skel, gHashLThigh);
            stumpIdx = BoneIdx(skel, gHashPelvis);
            break;
        case LIMB_LLEG_L:
            rootIdx  = BoneIdx(skel, gHashLCalf);
            stumpIdx = BoneIdx(skel, gHashLThigh);
            break;
        case LIMB_RLEG_U:
            rootIdx  = BoneIdx(skel, gHashRThigh);
            stumpIdx = BoneIdx(skel, gHashPelvis);
            break;
        case LIMB_RLEG_L:
            rootIdx  = BoneIdx(skel, gHashRCalf);
            stumpIdx = BoneIdx(skel, gHashRThigh);
            break;
        default:
            return false;
    }
    if (rootIdx < 0 || stumpIdx < 0) return false;

    std::uint32_t prevRegions = 0;
    bool newlySevered = false;
    {
        AcquireSRWLockExclusive(&gDismemberLock);
        auto& st = gDismemberMap[uid];
        if (!st.createdMs) st.createdMs = GetTickCount64();
        st.obj = actor;
        prevRegions = st.severedRegions;

        bool already = (prevRegions & region) != 0;
        if (region == LIMB_LARM_L && (prevRegions & LIMB_LARM_U)) already = true;
        if (region == LIMB_RARM_L && (prevRegions & LIMB_RARM_U)) already = true;
        if (region == LIMB_LLEG_L && (prevRegions & LIMB_LLEG_U)) already = true;
        if (region == LIMB_RLEG_L && (prevRegions & LIMB_RLEG_U)) already = true;

        if (!already && MarkSubtree(skel, rootIdx, stumpIdx, extras, extraCount,
                                    st.mask)) {
            st.severedRegions |= region;
            if (region == LIMB_LARM_U) st.severedRegions |= LIMB_LARM_L;
            if (region == LIMB_RARM_U) st.severedRegions |= LIMB_RARM_L;
            if (region == LIMB_LLEG_U) st.severedRegions |= LIMB_LLEG_L;
            if (region == LIMB_RLEG_U) st.severedRegions |= LIMB_RLEG_L;
            newlySevered = true;
        }
        gDismemberCount.store(gDismemberMap.size(), std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&gDismemberLock);
    }
    if (!newlySevered) return false;

    float jointPos[3]{};
    if (!GetBoneWorldPos(creature, rootIdx, jointPos)) {
        if (!WorldPosOf(actor, jointPos)) return true;
        jointPos[2] += 1.0f;
    }
    float dir[3] = { 0.f, 0.f, 1.f };
    if (impulseDir && VecNonZero(impulseDir)) {
        Normalize3(impulseDir, dir, 0.f, 0.f, 1.f);
    }

    const float spdMin = isExplosion ? 5.5f : 2.2f;
    const float spdMax = isExplosion ? 11.5f : 5.2f;

    switch (region) {
        case LIMB_HEAD: {
            const GibId headChunk =
                static_cast<GibId>(GIB_HEAD1 + (NextRand() % 3u));
            EnqueueGib(headChunk, jointPos, dir, spdMin, spdMax);
            EnqueueGib(GIB_BRAIN, jointPos, dir, spdMin * 0.9f, spdMax * 1.1f);
            EnqueueGib(GIB_EYE, jointPos, dir, spdMin * 0.8f, spdMax);
            EnqueueGib(static_cast<GibId>(GIB_MEAT1 + (NextRand() % 3u)),
                       jointPos, dir, spdMin * 0.7f, spdMax);
            break;
        }
        case LIMB_LARM_U:
        case LIMB_RARM_U:
            EnqueueGib(GIB_ARM_UP, jointPos, dir, spdMin, spdMax);
            if (!((region == LIMB_LARM_U && (prevRegions & LIMB_LARM_L)) ||
                  (region == LIMB_RARM_U && (prevRegions & LIMB_RARM_L)))) {
                EnqueueGib(GIB_ARM_LO, jointPos, dir, spdMin * 0.9f, spdMax);
                EnqueueGib(GIB_HAND, jointPos, dir, spdMin * 0.8f, spdMax * 1.1f);
            }
            break;
        case LIMB_LARM_L:
        case LIMB_RARM_L:
            EnqueueGib(GIB_ARM_LO, jointPos, dir, spdMin, spdMax);
            EnqueueGib(GIB_HAND, jointPos, dir, spdMin * 0.9f, spdMax);
            break;
        case LIMB_LLEG_U:
        case LIMB_RLEG_U:
            EnqueueGib(GIB_LEG_UP, jointPos, dir, spdMin, spdMax);
            if (!((region == LIMB_LLEG_U && (prevRegions & LIMB_LLEG_L)) ||
                  (region == LIMB_RLEG_U && (prevRegions & LIMB_RLEG_L)))) {
                EnqueueGib(GIB_LEG_LO, jointPos, dir, spdMin * 0.9f, spdMax);
                EnqueueGib(GIB_FOOT, jointPos, dir, spdMin * 0.8f, spdMax * 1.1f);
            }
            break;
        case LIMB_LLEG_L:
        case LIMB_RLEG_L:
            EnqueueGib(GIB_LEG_LO, jointPos, dir, spdMin, spdMax);
            EnqueueGib(GIB_FOOT, jointPos, dir, spdMin * 0.9f, spdMax);
            break;
        default:
            break;
    }

    // Blood: decal bursts on the victim + arterial stump pulses + pool.
    EnqueueDecal(uid, actor, 3, 0.f);
    EnqueueDecal(uid, actor, 2, 260.f);
    EnqueueSpurt(uid, actor, stumpIdx);
    ScheduleBloodPool(uid, actor, jointPos);

    if (gCfg.debugLog) {
        TW_Log("gore: severed %s on simUid=%08X (root=%d stump=%d expl=%d)",
               RegionName(region), uid, rootIdx, stumpIdx, isExplosion ? 1 : 0);
    }
    return true;
}

void EvaluateDismember(void* victim, int dmg, bool willDie, bool isDead,
                       bool isExplosion, bool isMelee, bool isBullet,
                       const float* hitPos, const float* hitDir, int effectBone,
                       void* healthComp) {
    if (!IsCharacterSimObject(victim) || IsProtectedTarget(victim)) return;
    // NOTE: no willDie/isDead early-out — GMod-style dismemberment reacts to
    // qualifying hits on LIVING targets too; the thresholds below decide.

    if (gCfg.debugLog) {
        static int dbgCount = 0;
        if (dbgCount < 20) {
            ++dbgCount;
            TW_Log("gore: eval uid=%08X dmg=%d willDie=%d dead=%d expl=%d melee=%d bullet=%d pos=%d eBone=%d",
                   SimUidOf(victim), dmg, willDie ? 1 : 0, isDead ? 1 : 0,
                   isExplosion ? 1 : 0, isMelee ? 1 : 0, isBullet ? 1 : 0,
                   (hitPos && VecNonZero(hitPos)) ? 1 : 0, effectBone);
        }
    }

    if (isExplosion) {
        if (gCfg.fullGibExplosion && (dmg >= gCfg.explosionThreshold || willDie || isDead)) {
            FullGibExplosion(victim, hitDir);
            return;
        }
        if (dmg >= gCfg.explosionThreshold) {
            LimbRegion r = ClassifyHitLimb(victim, hitPos, effectBone);
            if (r == LIMB_NONE) {
                static constexpr LimbRegion kExplPool[] = {
                    LIMB_HEAD, LIMB_LARM_U, LIMB_RARM_U, LIMB_LLEG_U, LIMB_RLEG_U};
                r = kExplPool[NextRand() % 5u];
            }
            SeverLimb(victim, r, hitDir, true, true);
        }
        return;
    }

    const LimbRegion region = ClassifyHitLimb(victim, hitPos, effectBone);
    if (region == LIMB_NONE) return;

    const int threshold = isMelee ? gCfg.meleeThreshold : gCfg.bulletThreshold;

    if (region == LIMB_HEAD) {
        if (gCfg.alwaysHeadshotKill || dmg >= threshold || willDie || isDead) {
            const bool wasAlive = !willDie && !isDead;
            if (SeverLimb(victim, LIMB_HEAD, hitDir, false, true) && wasAlive &&
                healthComp && gSetHealthRaw) {
                // Popped the head off a living target: finish it through the
                // game's own SetHealth/EvtEntityDied path (hp = 0).
                gSetHealthRaw(healthComp, 0, nullptr, nullptr, 0);
            }
        }
        return;
    }
    // Body limbs: any hit at/over the threshold severs — living targets too.
    // Deaths and corpse hits always sever (previous behaviour preserved).
    if (dmg >= threshold || willDie || isDead) {
        SeverLimb(victim, region, hitDir, false, true);
    }
}

// ---------------------------------------------------------------------------
// Gib spawning + physics (game thread, inside GoreFrame)
// ---------------------------------------------------------------------------

bool ActivateGibPhysics(void* so, const float vel[3], const float angVel[3]) {
    if (!so || !gGetComponent || !gSetMotion || !gUidRigidBody) return false;
    int activated = 0;
    for (std::uint8_t* rb = gGetComponent(so, gUidRigidBody);
         rb && activated < 8;
         rb = gGetComponentNext ? gGetComponentNext(so, gUidRigidBody, 0, rb)
                                : nullptr) {
        if (!MemOK(rb, 0xB0)) continue;
        if (!Rd<void*>(rb, 0xA8) && Rd<void*>(rb, 0xA0) && gInflate) {
            gInflate(rb, true);
        }
        if (!Rd<void*>(rb, 0xA8)) continue;
        gSetMotion(rb, 0x100u);  // hard keyframe
        gSetMotion(rb, 0x080u);  // simulated
        if (gSetVelocity) gSetVelocity(rb, vel);
        if (gSetAngularVelocity) gSetAngularVelocity(rb, angVel);
        ++activated;
    }
    return activated > 0;
}

void EvictOldestGib() {
    if (gActiveGibs.empty()) return;
    const ActiveGib oldest = gActiveGibs.front();
    gActiveGibs.pop_front();
    // The pointer came straight from SpawnObject; delete only if the memory
    // still looks like a SimObject (never look it up by uid - see below).
    if (oldest.obj && MemOK(oldest.obj, 0x4E) && gQueueDelete)
        gQueueDelete(oldest.obj);
}

void SpawnGibNow(const PendingGib& req, ULONGLONG now) {
    if (!gSpawnObject || req.gib < 0 || req.gib >= GIB_COUNT) return;
    void* ps = gGibPropSets[req.gib];
    if (!ps) return;

    while (static_cast<int>(gActiveGibs.size()) >= gCfg.maxGibs) {
        EvictOldestGib();
    }

    const float yaw = RandRange(0.f, 6.2831853f);
    const float pitch = RandRange(-0.8f, 0.8f);
    const float cy = cosf(yaw), sy = sinf(yaw);
    const float cp = cosf(pitch), sp = sinf(pitch);

    // qMatrix44: rows 0..2 = basis, row 3 = translation (UFG convention).
    float xf[16]{};
    xf[0]  = cy * cp;  xf[1]  = sy * cp;  xf[2]  = sp;  xf[3]  = 0.f;
    xf[4]  = -sy;      xf[5]  = cy;       xf[6]  = 0.f; xf[7]  = 0.f;
    xf[8]  = -cy * sp; xf[9]  = -sy * sp; xf[10] = cp;  xf[11] = 0.f;
    xf[12] = req.pos[0];
    xf[13] = req.pos[1];
    xf[14] = req.pos[2];
    xf[15] = 1.f;

    char name[48];
    std::snprintf(name, sizeof name, "sdmod_gore_gib_%u", gGibSpawnSeq++);
    const std::uint32_t uid = Hash32(name);

    const std::uint32_t sym = uid;  // qSymbol is a plain u32 wrapper
    void* so = gSpawnObject(&sym, ps, xf, 5 /* DontCare */, nullptr, nullptr);
    if (!so) return;

    gActiveGibs.push_back({uid, so, now});
    gGibsSpawned.fetch_add(1, std::memory_order_relaxed);
    if (!ActivateGibPhysics(so, req.vel, req.angVel)) {
        PendingGibPhysics pend{};
        pend.uid = uid;
        pend.obj = so;
        std::memcpy(pend.vel, req.vel, sizeof pend.vel);
        std::memcpy(pend.angVel, req.angVel, sizeof pend.angVel);
        pend.frames = 0;
        gPendingGibPhysics.push_back(pend);
    }
    if (gCfg.debugLog) TW_Log("gore: spawned gib %s at (%.2f,%.2f,%.2f)",
                              name, req.pos[0], req.pos[1], req.pos[2]);
}

// ---------------------------------------------------------------------------
// Content: mount gore.bix, NewLoadXML the 18 gib sets, cache pointers
// ---------------------------------------------------------------------------

void TryMountBig() {
    if (gBigMountTried || !gLoadBigFileIndex) return;
    gBigMountTried = true;
    const char* candidates[] = { "gore\\gore.bix", "gore/gore.bix", "gore.bix" };
    for (const char* p : candidates) {
        const char r = gLoadBigFileIndex(p, false, nullptr);
        TW_Log("gore: LoadBigFileIndex(%s) -> %d", p, static_cast<int>(r));
        if (r) { gBigMounted = true; break; }
    }
}

void ResolveGibSets() {
    if (gGibsResolved) return;
    if (!gFindPropSet) return;

    // First: are they already registered (mounted big + stock registration)?
    int found = 0;
    for (int i = 0; i < GIB_COUNT; ++i) {
        if (gGibPropSets[i]) { ++found; continue; }
        const std::uint32_t h = Hash32(kGibSetNames[i]);
        void* ps = gFindPropSet(&h);
        if (ps) { gGibPropSets[i] = ps; ++found; }
    }
    if (found == GIB_COUNT) {
        gGibsResolved = true;
        TW_Log("gore: all %d gib PropertySets already registered", GIB_COUNT);
        return;
    }

    // Otherwise load the loose XMLs ourselves (once the manager is up).
    if (gNewLoadXml) {
        int loaded = 0;
        for (int i = 0; i < GIB_COUNT; ++i) {
            if (gGibPropSets[i]) continue;
            bool existed = false;
            void* ps = gNewLoadXml(kGibXmlPaths[i], &existed);
            const std::uint32_t h = Hash32(kGibSetNames[i]);
            void* foundPs = gFindPropSet(&h);
            if (foundPs) {
                gGibPropSets[i] = foundPs;
                ++loaded;
            } else if (gCfg.debugLog) {
                TW_Log("gore: gib set missing after XML load: %s (raw=%p existed=%d)",
                       kGibSetNames[i], ps, existed ? 1 : 0);
            }
        }
        if (loaded > 0) {
            TW_Log("gore: NewLoadXML registered %d/%d gib PropertySets", loaded,
                   GIB_COUNT);
        }
        found = 0;
        for (int i = 0; i < GIB_COUNT; ++i)
            if (gGibPropSets[i]) ++found;
        if (found == GIB_COUNT) gGibsResolved = true;
    }

    ++gGibResolveAttempts;
    if (!gGibsResolved && gGibResolveAttempts == 12) {
        TW_Log("gore: gib PropertySets unresolved after %d attempts (%d/%d found)",
               gGibResolveAttempts, found, GIB_COUNT);
    }
    if (gGibResolveAttempts > 600) gGibsResolved = true;  // stop retrying
}

// ---------------------------------------------------------------------------
// GoreFrame - everything deferred, on the render thread
// ---------------------------------------------------------------------------

void SpawnBloodPoolNow(const PendingPool& pool) {
    float at[3];
    std::memcpy(at, pool.fallbackPos, sizeof at);

    void* actor = (pool.obj && MemOK(pool.obj, 0x4E)) ? pool.obj : nullptr;
    if (actor) {
        void* creature = CreatureOf(actor);
        void* skel = SkelOf(creature);
        const int pelvis = skel ? BoneIdx(skel, gHashPelvis) : -1;
        float bpos[3]{};
        if (pelvis >= 0 && GetBoneWorldPos(creature, pelvis, bpos)) {
            std::memcpy(at, bpos, sizeof at);
        } else {
            WorldPosOf(actor, at);
        }
        // No FXManager on this build: expand the pool with the decal spawner.
        if (gDecalsTramp) {
            for (int i = 0; i < 3; ++i) gDecalsTramp(actor, 2);
        }
    }
}

std::atomic<bool> g_inFrame{false};

}  // namespace

// ---------------------------------------------------------------------------
// Public: hooks
// ---------------------------------------------------------------------------

void SetDecalsTrampoline(unsigned long long (*fn)(void*, int)) {
    gDecalsTramp = reinterpret_cast<DecalsFn>(fn);
}

void HookCdcSkinned(void* self, void* view, void* binding, void* rootMat,
                    void* pose, unsigned instanceUid, CdcSkinnedFn tramp) {
    if (!gDismemberCount.load(std::memory_order_relaxed) || !self) {
        tramp(self, view, binding, rootMat, pose, instanceUid);
        return;
    }
    // self is the CompositeDrawableComponent; its SimObject lives at +0x28
    // (sdmod-verified layout, TW prologue reads the same field).
    void* so = MemOK(self, 0x30) ? Rd<void*>(self, 0x28) : nullptr;
    const std::uint32_t uid = SimUidOf(so);

    // Liveness stamp: if this uid's sever state has not been drawn for more
    // than 15 s, treat the entry as belonging to a respawned character with a
    // recycled name uid and clear it instead of inheriting old stumps.
    if (uid) {
        const ULONGLONG now = GetTickCount64();
        bool resetNeeded = false;
        AcquireSRWLockShared(&gDismemberLock);
        auto it = gDismemberMap.find(uid);
        const bool have = it != gDismemberMap.end();
        const ULONGLONG last = have ? it->second.lastDrawMs : 0;
        ReleaseSRWLockShared(&gDismemberLock);
        if (have) {
            if (last && now - last > 15000ull) {
                resetNeeded = true;
            } else {
                AcquireSRWLockExclusive(&gDismemberLock);
                auto it2 = gDismemberMap.find(uid);
                if (it2 != gDismemberMap.end()) it2->second.lastDrawMs = now;
                ReleaseSRWLockExclusive(&gDismemberLock);
            }
        }
        if (resetNeeded) {
            AcquireSRWLockExclusive(&gDismemberLock);
            auto it2 = gDismemberMap.find(uid);
            if (it2 != gDismemberMap.end()) {
                it2->second = DismemberState{};
                it2->second.createdMs = now;
                it2->second.lastDrawMs = now;
                it2->second.obj = so;
            }
            gDismemberCount.store(gDismemberMap.size(),
                                  std::memory_order_relaxed);
            ReleaseSRWLockExclusive(&gDismemberLock);
        }
    }

    DrawUidGuard guard(uid);
    tramp(self, view, binding, rootMat, pose, instanceUid);
    // Drain deferred work, but not more than once per 8 draws.
    if ((g_frameDivider.fetch_add(1, std::memory_order_relaxed) & 7u) == 0u)
        GoreFrame();
}

void HookSkinDraw(void* skinning, void* params, SkinDrawFn tramp) {
    const std::uint32_t uid = tDrawSimUid;
    if (!uid || !params ||
        gDismemberCount.load(std::memory_order_relaxed) == 0) {
        tramp(skinning, params);
        return;
    }

    BoneMask mask;
    bool found = false;
    AcquireSRWLockShared(&gDismemberLock);
    auto it = gDismemberMap.find(uid);
    if (it != gDismemberMap.end() && it->second.mask.Any()) {
        mask = it->second.mask;
        found = true;
    }
    ReleaseSRWLockShared(&gDismemberLock);
    if (!found) {
        tramp(skinning, params);
        return;
    }

    // params layout (identical on TW, disasm-verified against 0x1400223C0):
    //   +0x20 qMatrix44* bone_inverse_array
    //   +0x30 uint8_t*  transform array (48 bytes/bone)
    //   +0x3C uint32_t  bone count
    //   +0xA1 uint8_t   mUsePersistentCache
    float(*origInv)[16] = reinterpret_cast<float(*)[16]>(
        *reinterpret_cast<std::uint8_t**>(
            static_cast<std::uint8_t*>(params) + 0x20));
    auto* origXform = *reinterpret_cast<std::uint8_t**>(
        static_cast<std::uint8_t*>(params) + 0x30);
    const std::uint32_t xCount =
        *reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(params) + 0x3C);
    const std::uint8_t origCache =
        *(static_cast<std::uint8_t*>(params) + 0xA1);

    if (!origInv || !origXform || xCount == 0 || xCount > kMaxBones) {
        tramp(skinning, params);
        return;
    }

    const std::uint32_t slot =
        gInvRingCursor.fetch_add(1, std::memory_order_relaxed) & 63u;
    float(*invSlot)[16] = gInvRing[slot];
    alignas(16) std::uint8_t xformCopy[kMaxBones * 48];

    std::memcpy(invSlot, origInv, static_cast<size_t>(xCount) * sizeof(float[16]));
    std::memcpy(xformCopy, origXform, static_cast<size_t>(xCount) * 48u);

    for (std::uint32_t b = 0; b < xCount; ++b) {
        if (!mask.Test(b)) continue;
        const std::uint8_t stump = mask.stumpBone[b];
        if (stump < xCount) {
            // hkQsTransformf::m_translation = float[4] at +0x00 of the 48-byte
            // transform: collapse the severed bone onto its stump's position.
            std::memcpy(xformCopy + static_cast<size_t>(b) * 48u,
                        origXform + static_cast<size_t>(stump) * 48u, 16u);
        }
        float(&m)[16] = invSlot[b];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) m[r * 4 + c] = 0.f;
        m[0] = m[5] = m[10] = 1e-4f;
        m[15] = 1.f;
    }

    *reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(params) + 0x20) =
        reinterpret_cast<std::uint8_t*>(invSlot);
    *reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(params) + 0x30) =
        xformCopy;
    *(static_cast<std::uint8_t*>(params) + 0xA1) = 0;  // no persistent cache

    tramp(skinning, params);

    *reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(params) + 0x20) =
        reinterpret_cast<std::uint8_t*>(origInv);
    *reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(params) + 0x30) =
        origXform;
    *(static_cast<std::uint8_t*>(params) + 0xA1) = origCache;
}

void HookCdcRigid(void* self, void* view, void* binding, void* rootMat,
                  void* pose, CdcRigidFn tramp) {
    if (gDismemberCount.load(std::memory_order_relaxed) != 0 && self && binding &&
        MemOK(binding, 0x9C)) {
        void* so = MemOK(self, 0x30) ? Rd<void*>(self, 0x28) : nullptr;
        const std::uint32_t uid = SimUidOf(so);
        // TW binding: bone index is the word at +0x98 (SD used +0x70).
        const std::uint16_t boneIdx = Rd<std::uint16_t>(binding, 0x98);
        if (uid && boneIdx < kMaxBones) {
            bool hide = false;
            AcquireSRWLockShared(&gDismemberLock);
            auto it = gDismemberMap.find(uid);
            if (it != gDismemberMap.end() && it->second.mask.Test(boneIdx))
                hide = true;
            ReleaseSRWLockShared(&gDismemberLock);
            if (hide) return;  // hat/helmet/glasses/watch on a severed bone
        }
    }
    tramp(self, view, binding, rootMat, pose);
}

unsigned long long HookBulletDmg(void* mgr, void* a2, void* a3, void* a4,
                                 unsigned long long a5, BulletDmgFn tramp) {
    GoreState& st = State();
    if (st.master.load(std::memory_order_relaxed) &&
        st.dismember.load(std::memory_order_relaxed)) {
        // a2 = the game's hit info: impact point at +0xAC, normal at +0xB8
        // (the caller computes them right before the call - disasm-verified).
        // sdmod's SD:DE layout put the point at +0x9C; probe both.
        void* hitInfo = a2;
        float hitPos[3]{}, hitNrm[3]{};
        bool hasPos = false;
        if (MemOK(hitInfo, 0xC4)) {
            float p1[3] = { Rd<float>(hitInfo, 0xAC), Rd<float>(hitInfo, 0xB0),
                            Rd<float>(hitInfo, 0xB4) };
            float p2[3] = { Rd<float>(hitInfo, 0x9C), Rd<float>(hitInfo, 0xA0),
                            Rd<float>(hitInfo, 0xA4) };
            if (VecNonZero(p1)) {
                std::memcpy(hitPos, p1, sizeof hitPos);
                hitNrm[0] = Rd<float>(hitInfo, 0xB8);
                hitNrm[1] = Rd<float>(hitInfo, 0xBC);
                hitNrm[2] = Rd<float>(hitInfo, 0xC0);
                hasPos = true;
            } else if (VecNonZero(p2)) {
                std::memcpy(hitPos, p2, sizeof hitPos);
                hitNrm[0] = Rd<float>(hitInfo, 0xA8);
                hitNrm[1] = Rd<float>(hitInfo, 0xAC);
                hitNrm[2] = Rd<float>(hitInfo, 0xB0);
                hasPos = true;
            }
        }

        // Victim: 5th arg, else derive from the hit-description chain
        // (hd+0x18 component -> +0x28 SimObject, sdmod's fallback).
        void* victim = nullptr;
        if (IsCharacterSimObject(reinterpret_cast<void*>(static_cast<uintptr_t>(a5))))
            victim = reinterpret_cast<void*>(static_cast<uintptr_t>(a5));
        if (!victim && MemOK(a3, 0x20)) {
            void* comp = Rd<void*>(a3, 0x18);
            if (comp && MemOK(comp, 0x30)) {
                void* cand = Rd<void*>(comp, 0x28);
                if (IsCharacterSimObject(cand)) victim = cand;
            }
        }
        if (!victim && IsCharacterSimObject(a4)) victim = a4;

        // First shots: publish what we extracted so field logs can confirm
        // the +0xAC hit-pos guess and the victim chain instead of guessing.
        {
            static std::atomic<int> s_hitLog{8};
            if (s_hitLog.fetch_sub(1, std::memory_order_relaxed) > 0)
                TW_Log("gore: bullet hasPos=%d pos=(%.2f,%.2f,%.2f) nrm=(%.2f,%.2f,%.2f) victim=%p uid=0x%X",
                       hasPos ? 1 : 0, hitPos[0], hitPos[1], hitPos[2],
                       hitNrm[0], hitNrm[1], hitNrm[2],
                       victim, victim ? SimUidOf(victim) : 0u);
        }

        if (hasPos && victim && IsCharacterSimObject(victim) &&
            !IsProtectedTarget(victim)) {
            const std::uint32_t uid = SimUidOf(victim);
            LastHit lh{};
            std::memcpy(lh.pos, hitPos, sizeof hitPos);
            std::memcpy(lh.normal, hitNrm, sizeof hitNrm);
            lh.hasPos = true;
            lh.isBullet = true;
            lh.tickMs = GetTickCount64();
            RecordLastHit(uid, lh);

            // Subtle bullet blood at the impact point.
            EnqueueDecal(uid, victim, 1, 0.f);

            // Shooting an already-dead corpse can dismember remaining limbs.
            if (!IsLivingCharacter(victim)) {
                bool allow = true;
                AcquireSRWLockExclusive(&gDismemberLock);
                auto& ds = gDismemberMap[uid];
                if (!ds.createdMs) ds.createdMs = lh.tickMs;
                if (lh.tickMs - ds.lastCorpseHit < 90ull) allow = false;
                else ds.lastCorpseHit = lh.tickMs;
                gDismemberCount.store(gDismemberMap.size(),
                                      std::memory_order_relaxed);
                ReleaseSRWLockExclusive(&gDismemberLock);
                if (allow) {
                    EvaluateDismember(victim, gCfg.bulletThreshold, false, true,
                                      false, false, true, hitPos, hitNrm, -1,
                                      nullptr);
                }
            }
        }
    }
    return tramp(mgr, a2, a3, a4, a5);
}

unsigned long long HookHealthDmg(void* self, int damage, void* attacker,
                                 void* hitRecord, unsigned long long maybeProj,
                                 HealthDmgFn tramp) {
    (void)hitRecord;   // TW hitRecord layout is not SD:DE's - we rely on the
                       // recent-hit cache filled by the bullet hook instead;
                       // never read SD offsets out of it.
    (void)maybeProj;
    (void)attacker;

    void* victim = self && MemOK(self, 0x30) ? Rd<void*>(self, 0x28) : nullptr;
    const float hpBefore =
        (self && MemOK(self, 0x58)) ? Rd<float>(self, 0x54) : 0.f;
    const bool wasAlreadyDead = hpBefore <= 0.f;

    GoreState& st = State();
    bool canEvaluate = false;
    float pos[3]{}, dir[3]{};
    bool hasPos = false, isExpl = false, isMelee = false, isBullet = false;
    int dmg = damage;

    if (st.master.load(std::memory_order_relaxed) &&
        st.dismember.load(std::memory_order_relaxed) && victim &&
        IsCharacterSimObject(victim) && !IsProtectedTarget(victim)) {
        const std::uint32_t uid = SimUidOf(victim);
        LastHit cached{};
        const bool haveCached = FetchRecentHit(uid, 250ull, cached);
        if (haveCached && cached.hasPos) {
            std::memcpy(pos, cached.pos, sizeof pos);
            std::memcpy(dir, cached.normal, sizeof dir);
            hasPos = true;
        }
        isBullet = haveCached && cached.isBullet;
        isExpl = haveCached && cached.isExplosion;
        if (!isBullet && !isExpl) isMelee = true;
        if (haveCached && cached.damage > dmg) dmg = cached.damage;

        LastHit merged{};
        std::memcpy(merged.pos, pos, sizeof pos);
        std::memcpy(merged.normal, dir, sizeof dir);
        merged.damage = dmg;
        merged.hasPos = hasPos;
        merged.isExplosion = isExpl;
        merged.isMelee = isMelee;
        merged.isBullet = isBullet;
        merged.tickMs = GetTickCount64();
        RecordLastHit(uid, merged);
        canEvaluate = true;
    }

    const unsigned long long res = tramp(self, damage, attacker, hitRecord, maybeProj);

    if (canEvaluate && self) {
        const float hpAfter = Rd<float>(self, 0x54);
        const bool killedNow = !wasAlreadyDead && (hpAfter <= 0.f);
        // Unlocated, non-melee/non-bullet damage above the threshold is an
        // explosion / heavy blast: give it the explosion treatment. Bullet
        // and melee hits always carry a cached position, so they never blast.
        const bool blast = !hasPos && !isMelee && !isBullet &&
                           dmg >= gCfg.explosionThreshold;
        {
            static std::atomic<int> s_evalLog{8};
            if (s_evalLog.fetch_sub(1, std::memory_order_relaxed) > 0)
                TW_Log("gore: eval uid=0x%X dmg=%d killed=%d wasDead=%d bullet=%d expl=%d melee=%d hasPos=%d pos=(%.2f,%.2f,%.2f)",
                       victim ? SimUidOf(victim) : 0u, dmg, killedNow ? 1 : 0,
                       wasAlreadyDead ? 1 : 0, isBullet ? 1 : 0,
                       (isExpl || blast) ? 1 : 0, isMelee ? 1 : 0,
                       hasPos ? 1 : 0, pos[0], pos[1], pos[2]);
        }
        // Evaluate on EVERY qualifying hit (not just kills): thresholds
        // inside decide whether a limb actually comes off.
        EvaluateDismember(victim, dmg, killedNow, wasAlreadyDead,
                          isExpl || blast, isMelee, isBullet,
                          hasPos ? pos : nullptr, dir, -1, self);
    }
    return res;
}

// ---------------------------------------------------------------------------
// Public: frame + status + resolve
// ---------------------------------------------------------------------------

void GoreFrame() {
    if (g_inFrame.load(std::memory_order_relaxed)) return;
    g_inFrame.store(true, std::memory_order_relaxed);

    // Content bring-up (cheap, once).
    TryMountBig();
    ResolveGibSets();

    GoreState& st = State();
    if (!st.master.load(std::memory_order_relaxed) ||
        !st.dismember.load(std::memory_order_relaxed)) {
        g_inFrame.store(false, std::memory_order_relaxed);
        return;
    }

    const ULONGLONG now = GetTickCount64();

    std::vector<PendingGib>   gibs;
    std::vector<PendingDecal> decals;
    std::vector<StumpSpurt>   newSpurts;
    std::vector<PendingPool>  newPools;
    {
        AcquireSRWLockExclusive(&gQueueLock);
        gibs.swap(gPendingGibs);
        decals.swap(gPendingDecals);
        newSpurts.swap(gPendingSpurts);
        newPools.swap(gPendingPools);
        ReleaseSRWLockExclusive(&gQueueLock);
    }

    for (const auto& d : decals) {
        void* actor = (d.obj && MemOK(d.obj, 0x4E)) ? d.obj : nullptr;
        if (!actor) continue;
        if (d.delayMs <= 0.f) {
            if (gDecalsTramp)
                for (int i = 0; i < d.count; ++i) gDecalsTramp(actor, 2);
        } else {
            PendingPool p{};
            p.simUid = d.simUid;
            p.obj = actor;
            WorldPosOf(actor, p.fallbackPos);
            p.spawnAt = now + static_cast<ULONGLONG>(d.delayMs);
            AcquireSRWLockExclusive(&gQueueLock);
            if (gActivePools.size() < 48) gActivePools.push_back(p);
            ReleaseSRWLockExclusive(&gQueueLock);
        }
    }

    for (const auto& g : gibs) SpawnGibNow(g, now);

    for (const auto& s : newSpurts) {
        if (gActiveSpurts.size() >= 32) gActiveSpurts.erase(gActiveSpurts.begin());
        gActiveSpurts.push_back(s);
    }
    for (const auto& p : newPools) {
        if (gActivePools.size() >= 32) gActivePools.erase(gActivePools.begin());
        gActivePools.push_back(p);
    }

    // Retry physics for gibs whose RigidBodyComponent attaches async.
    for (size_t i = 0; i < gPendingGibPhysics.size();) {
        auto& p = gPendingGibPhysics[i];
        void* so = (p.obj && MemOK(p.obj, 0x4E)) ? p.obj : nullptr;
        if (!so || ++p.frames > 30 || ActivateGibPhysics(so, p.vel, p.angVel)) {
            gPendingGibPhysics.erase(gPendingGibPhysics.begin() + i);
        } else {
            ++i;
        }
    }

    // Arterial stump pulses -> decal bursts every ~120 ms for 2.8 s.
    for (size_t i = 0; i < gActiveSpurts.size();) {
        auto& s = gActiveSpurts[i];
        if (now >= s.expiresAt) {
            gActiveSpurts.erase(gActiveSpurts.begin() + i);
            continue;
        }
        if (now >= s.nextPulseAt) {
            s.nextPulseAt = now + static_cast<ULONGLONG>(105 + (NextRand() % 35u));
            void* actor = (s.obj && MemOK(s.obj, 0x4E)) ? s.obj : nullptr;
            if (!actor) {
                gActiveSpurts.erase(gActiveSpurts.begin() + i);
                continue;
            }
            if (gDecalsTramp) gDecalsTramp(actor, 1);
        }
        ++i;
    }

    // Delayed blood pools.
    for (size_t i = 0; i < gActivePools.size();) {
        if (now >= gActivePools[i].spawnAt) {
            SpawnBloodPoolNow(gActivePools[i]);
            gActivePools.erase(gActivePools.begin() + i);
        } else {
            ++i;
        }
    }

    // Gib lifetime GC.
    const ULONGLONG maxLife = static_cast<ULONGLONG>(gCfg.gibLifetimeSec) * 1000ull;
    while (!gActiveGibs.empty() && now - gActiveGibs.front().spawnedAt >= maxLife) {
        EvictOldestGib();
    }

    // Periodic stale-state sweep.  No uid lookups (the Build-48 manager's
    // Find takes an object pointer, not a uid - sdmod's does not transfer);
    // entries die by age only, which is safe because a uid collision needs a
    // respawn within 90 s of the original sever.
    static ULONGLONG nextSweepAt = 0;
    if (now >= nextSweepAt) {
        nextSweepAt = now + 1000ull;
        AcquireSRWLockExclusive(&gDismemberLock);
        for (auto it = gDismemberMap.begin(); it != gDismemberMap.end();) {
            if (it->second.createdMs &&
                now - it->second.createdMs >= 90000ull) {
                it = gDismemberMap.erase(it);
            } else {
                ++it;
            }
        }
        gDismemberCount.store(gDismemberMap.size(), std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&gDismemberLock);

        AcquireSRWLockExclusive(&gHitLock);
        for (auto it = gLastHitMap.begin(); it != gLastHitMap.end();) {
            if (now - it->second.tickMs >= 5000ull)
                it = gLastHitMap.erase(it);
            else
                ++it;
        }
        ReleaseSRWLockExclusive(&gHitLock);
    }

    g_inFrame.store(false, std::memory_order_relaxed);
}

std::uint32_t SeveredVictims() {
    return static_cast<std::uint32_t>(gDismemberCount.load(std::memory_order_relaxed));
}
std::uint32_t GibsAlive() {
    return static_cast<std::uint32_t>(gActiveGibs.size());
}
std::uint32_t GibsSpawned() { return gGibsSpawned.load(std::memory_order_relaxed); }
bool GibsLoaded() { return gGibsResolved; }
bool BigMounted() { return gBigMounted; }

bool ResolveOnce() {
    if (g_resolved) return true;

    // Resolve engine entry points. All tw::k* values are link-time VAs;
    // Abs() rebases them onto the running image (ASLR) before use.
    gGetBoneIndex  = reinterpret_cast<GetBoneIndexFn>(Abs(tw::kGetBoneIndex));
    gGetPositionWS = reinterpret_cast<GetPositionWSFn>(Abs(tw::kGetPositionWS));
    gGetComponent  = reinterpret_cast<GetComponentFn>(Abs(tw::kGetComponentOfType));
    gGetComponentNext = reinterpret_cast<GetComponentNFn>(Abs(tw::kGetComponentNext));
    gFindSimObject = reinterpret_cast<FindSimFn>(Abs(tw::kSimObjectManagerFind));
    gFindPropSet   = reinterpret_cast<FindPropSetFn>(Abs(tw::kFindPropertySet));
    gNewLoadXml    = reinterpret_cast<NewLoadXmlFn>(Abs(tw::kNewLoadXML));
    gSpawnObject   = reinterpret_cast<SpawnObjectFn>(Abs(tw::kSpawnObject));
    gQueueDelete   = reinterpret_cast<QueueDeleteFn>(Abs(tw::kQueueDelete));
    gSetMotion     = reinterpret_cast<SetMotionFn>(Abs(tw::kSetMotionType));
    gSetVelocity   = reinterpret_cast<SetVec3Fn>(Abs(tw::kSetVelocity));
    gSetAngularVelocity = reinterpret_cast<SetVec3Fn>(Abs(tw::kSetAngularVelocity));
    gInflate       = reinterpret_cast<InflateFn>(Abs(tw::kInflateCandidate));
    gLoadBigFileIndex = reinterpret_cast<LoadBigIndexFn>(Abs(tw::kLoadBigFileIndex));
    gStringToSymbol = reinterpret_cast<StringToSymbolFn>(Abs(tw::kStringToSymbol));
    gSetHealthRaw   = reinterpret_cast<SetHealthRawFn>(Abs(tw::kSetHealth));

    // Spot-check every load-bearing entry against bytes extracted from the
    // real Build-48 exe so a mismatched build disables gore instead of
    // jumping into the wrong code.
    struct Spot { const char* name; std::uintptr_t va; unsigned char b[10]; };
    static const Spot kSpots[] = {
        {"GetBoneIndex",      0x1401F3890, {0x48,0x8B,0x41,0x08,0x45,0x33,0xC9,0x44,0x8B,0xD2}},
        {"GetPositionWS",     0x1401F6280, {0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x48,0x89,0x70}},
        {"SpawnObject",       0x14063DF30, {0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10}},
        {"QueueDelete",       0x1400A9680, {0x40,0x53,0x48,0x83,0xEC,0x30,0x48,0xC7,0x44,0x24}},
        {"NewLoadXML",        0x1402276D0, {0x40,0x55,0x56,0x57,0x48,0x83,0xEC,0x50,0x48,0xC7}},
        {"LoadBigFileIndex",  0x1402377D0, {0x88,0x54,0x24,0x10,0x55,0x56,0x57,0x48,0x81,0xEC}},
        {"StringToSymbol",    0x1401C34F0, {0x4C,0x8B,0xC1,0x48,0x85,0xC9,0x74,0x3B,0x0F,0xB6}},
        {"GetComponentOfType",0x1401C8AE0, {0x44,0x8B,0x49,0x60,0x44,0x8B,0xDA,0x45,0x85,0xC9}},
        {"SetMotionType",     0x1400C7220, {0x40,0x53,0x48,0x83,0xEC,0x50,0x48,0xC7,0x44,0x24}},
    };
    for (const auto& s : kSpots) {
        if (!LooksLikeFn(reinterpret_cast<const void*>(Abs(s.va)), s.b,
                         static_cast<int>(sizeof(s.b)))) {
            TW_Log("gore: %s prologue mismatch @%p - runtime disabled",
                   s.name, reinterpret_cast<const void*>(Abs(s.va)));
            return false;
        }
    }

    // Type uids.
    gUidAnim = 0;
    if (MemOK(reinterpret_cast<const void*>(Abs(tw::kUidAnimGlobal)), 4))
        gUidAnim = *reinterpret_cast<const std::uint32_t*>(Abs(tw::kUidAnimGlobal));

    gUidRigidBody = 0;
    if (gStringToSymbol) {
        gUidRigidBody = gStringToSymbol("default-component-RigidBody", -1);
    }
    if (!gUidRigidBody || gUidRigidBody == 0xFFFFFFFFu) {
        if (MemOK(reinterpret_cast<const void*>(Abs(tw::kRigidBodyUidCandidate)), 4))
            gUidRigidBody =
                *reinterpret_cast<const std::uint32_t*>(Abs(tw::kRigidBodyUidCandidate));
    }

    LoadConfig();
    InitBoneHashes();
    g_resolved = true;
    TW_Log("gore: runtime resolved (uidAnim=0x%08X uidRigidBody=0x%08X enabled=%d)",
           gUidAnim, gUidRigidBody, gCfg.enabled ? 1 : 0);
    return true;
}

bool Resolved() { return g_resolved; }

}  // namespace rt
}  // namespace gore
}  // namespace tw
