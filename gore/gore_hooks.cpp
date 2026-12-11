// gore_hooks.cpp - Build-48 detours for the gore runtime (v2).
//
// API surface (gore_menu.h): SetMaster(bool) -> status string, plus the five
// feature getters/setters the menu rows drive.  SetMaster(true) resolves the
// runtime, byte-verifies all seven signatures, then patches the detours with
// every other thread suspended (v1's ThreadSet machinery, carried over).
//
// Detour bodies are thin forwards into tw::gore::rt (gore_tw.cpp), which
// holds the port of sdmod's dismemberment logic.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>

#include "gore_hooks.h"

#include "gore_core.h"
#include "gore_log.h"
#include "gore_signatures.h"
#include "gore_tw.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace tw {
namespace gore {

// ---------------------------------------------------------------------------
// Signatures live in gore_signatures.h (header-only, byte-audited by
// tests/test_signatures.py against the real executable).
// ---------------------------------------------------------------------------

namespace {

const HookSig* const kAllSigs[] = {
    &kSigCdcDrawSkinned, &kSigSkinDraw,     &kSigCdcRigid,    &kSigBulletDmg,
    &kSigHealthDmg,      &kSigSetHealth,    &kSigSpawnDecals,
};

struct LocalHook {
    unsigned char* target = nullptr;
    unsigned char original[24]{};
    std::size_t patchedSize = 0;
    void* trampoline = nullptr;
    bool installed = false;
};

LocalHook g_hooks[7]{};
char g_error[192]{};

void SetError(const char* msg) {
    snprintf(g_error, sizeof g_error, "%s", msg);
    TW_Log("%s", msg);
}

// ---------------------------------------------------------------------------
// ThreadSet: suspend every other thread of this process while a detour is
// written.  Carried over from gore v1.
// ---------------------------------------------------------------------------

struct ThreadSet {
    DWORD ownerPid = 0;
    HANDLE* handles = nullptr;
    DWORD* tids = nullptr;
    int count = 0;
    int capacity = 0;
    int failedIndex = -1;
    bool ok = false;
};

ThreadSet g_threads{};
CRITICAL_SECTION g_tsLock;
bool g_tsLockInit = false;

bool ThreadSetAdd(HANDLE threadHandle, DWORD tid) {
    if (g_threads.count >= g_threads.capacity) {
        const int cap = g_threads.capacity ? g_threads.capacity * 2 : 64;
        auto* nh = static_cast<HANDLE*>(HeapAlloc(
            GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof(HANDLE)));
        auto* nt = static_cast<DWORD*>(HeapAlloc(
            GetProcessHeap(), HEAP_ZERO_MEMORY, cap * sizeof(DWORD)));
        if (!nh || !nt) {
            if (nh) HeapFree(GetProcessHeap(), 0, nh);
            if (nt) HeapFree(GetProcessHeap(), 0, nt);
            return false;
        }
        if (g_threads.handles) {
            memcpy(nh, g_threads.handles, g_threads.count * sizeof(HANDLE));
            memcpy(nt, g_threads.tids, g_threads.count * sizeof(DWORD));
            HeapFree(GetProcessHeap(), 0, g_threads.handles);
            HeapFree(GetProcessHeap(), 0, g_threads.tids);
        }
        g_threads.handles = nh;
        g_threads.tids = nt;
        g_threads.capacity = cap;
    }
    g_threads.handles[g_threads.count] = threadHandle;
    g_threads.tids[g_threads.count] = tid;
    ++g_threads.count;
    return true;
}

bool ThreadSetSuspendAll() {
    const DWORD selfPid = GetCurrentProcessId();
    const DWORD selfTid = GetCurrentThreadId();
    g_threads.ownerPid = selfPid;
    g_threads.count = 0;
    g_threads.failedIndex = -1;
    g_threads.ok = true;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        g_threads.ok = false;
        SetError("gore: CreateToolhelp32Snapshot failed");
        return false;
    }
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != selfPid || te.th32ThreadID == selfTid)
                continue;
            HANDLE th = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
            if (!th) continue;
            if (SuspendThread(th) == static_cast<DWORD>(-1)) {
                CloseHandle(th);
                g_threads.ok = false;
                g_threads.failedIndex = g_threads.count;
                continue;
            }
            if (!ThreadSetAdd(th, te.th32ThreadID)) {
                ResumeThread(th);
                CloseHandle(th);
                g_threads.ok = false;
            }
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return g_threads.ok;
}

void ThreadSetResumeAll() {
    for (int i = 0; i < g_threads.count; ++i) {
        if (g_threads.handles[i]) {
            ResumeThread(g_threads.handles[i]);
            CloseHandle(g_threads.handles[i]);
            g_threads.handles[i] = nullptr;
        }
    }
    if (g_threads.handles) {
        HeapFree(GetProcessHeap(), 0, g_threads.handles);
        g_threads.handles = nullptr;
    }
    if (g_threads.tids) {
        HeapFree(GetProcessHeap(), 0, g_threads.tids);
        g_threads.tids = nullptr;
    }
    g_threads.count = 0;
    g_threads.capacity = 0;
}

// ---------------------------------------------------------------------------
// FF25 detour: 14-byte absolute jump at the target; the trampoline replays
// ALL `steal` displaced bytes (they are whole instructions, so the replay is
// valid) and jumps back to target+steal.  (gore v1 replayed a hard-coded 14
// bytes, which splits any prologue whose instruction boundary is past 14 -
// fixed here: steal comes from the signature.)
// ---------------------------------------------------------------------------

void* WriteJumpDetour(void* target, void* replacement, std::size_t steal,
                      bool* writeOk) {
    if (writeOk) *writeOk = false;
    if (!target || !replacement || steal < 14 || steal > 40) return nullptr;

    auto* trampoline = static_cast<unsigned char*>(VirtualAlloc(
        nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!trampoline) return nullptr;

    const auto* src = static_cast<const unsigned char*>(target);
    memcpy(trampoline, src, steal);
    trampoline[steal] = 0xFF;
    trampoline[steal + 1] = 0x25;
    *reinterpret_cast<std::uint32_t*>(trampoline + steal + 2) = 0;
    const auto back = reinterpret_cast<std::uint64_t>(src + steal);
    memcpy(trampoline + steal + 6, &back, 8);

    DWORD oldProtect = 0;
    if (!VirtualProtect(target, steal, PAGE_EXECUTE_READWRITE, &oldProtect))
        return nullptr;

    unsigned char patch[14];
    patch[0] = 0xFF;
    patch[1] = 0x25;
    *reinterpret_cast<std::uint32_t*>(patch + 2) = 0;
    const auto repl = reinterpret_cast<std::uint64_t>(replacement);
    memcpy(patch + 6, &repl, 8);
    memcpy(target, patch, 14);
    FlushInstructionCache(GetCurrentProcess(), target, steal);

    DWORD ignore = 0;
    VirtualProtect(target, steal, oldProtect, &ignore);
    if (writeOk) *writeOk = true;
    return trampoline;
}

// ---------------------------------------------------------------------------
// Detour bodies -> tw::gore::rt
// ---------------------------------------------------------------------------

void* g_cdcDrawSkinned = nullptr;
void* g_skinDraw = nullptr;
void* g_cdcRigid = nullptr;
void* g_bulletDmg = nullptr;
void* g_healthDmg = nullptr;
void* g_setHealth = nullptr;
void* g_spawnDecals = nullptr;

void CdcDrawSkinnedDetour(void* self, void* view, void* binding, void* rootMat,
                          void* pose, unsigned instanceUid) {
    rt::HookCdcSkinned(self, view, binding, rootMat, pose, instanceUid,
                       reinterpret_cast<rt::CdcSkinnedFn>(g_cdcDrawSkinned));
}

void SkinDrawDetour(void* skinning, void* params) {
    rt::HookSkinDraw(skinning, params,
                     reinterpret_cast<rt::SkinDrawFn>(g_skinDraw));
}

void CdcRigidDetour(void* self, void* view, void* binding, void* rootMat,
                    void* pose) {
    rt::HookCdcRigid(self, view, binding, rootMat, pose,
                     reinterpret_cast<rt::CdcRigidFn>(g_cdcRigid));
}

unsigned long long BulletDmgDetour(void* mgr, void* a2, void* a3, void* a4,
                                   unsigned long long a5) {
    return rt::HookBulletDmg(mgr, a2, a3, a4, a5,
                             reinterpret_cast<rt::BulletDmgFn>(g_bulletDmg));
}

unsigned long long HealthDmgDetour(void* self, int damage, void* attacker,
                                   void* hitRecord, unsigned long long maybeProj) {
    return rt::HookHealthDmg(self, damage, attacker, hitRecord, maybeProj,
                             reinterpret_cast<rt::HealthDmgFn>(g_healthDmg));
}

unsigned long long SetHealthDetour(void* self, float hp, void* a3, void* a4,
                                   unsigned long long a5) {
    // Kill-signal fallback probe: pure forwarder; kill detection lives in the
    // ApplyHealthDamage detour (sdmod never hooked SetHealth either).
    using Fn = unsigned long long (*)(void*, float, void*, void*, unsigned long long);
    return reinterpret_cast<Fn>(g_setHealth)(self, hp, a3, a4, a5);
}

unsigned long long SpawnDecalsDetour(void* self, int count) {
    using Fn = unsigned long long (*)(void*, int);
    return reinterpret_cast<Fn>(g_spawnDecals)(self, count);
}

// ---------------------------------------------------------------------------
// Signature verification (byte-for-byte against the loaded image)
// ---------------------------------------------------------------------------

bool VerifyAllSignaturesImpl() {
    auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    if (!base) {
        SetError("gore: GetModuleHandleW failed");
        return false;
    }
    for (const HookSig* sig : kAllSigs) {
        if (memcmp(base + sig->rva, sig->prologue, sig->steal) != 0) {
            char msg[192];
            snprintf(msg, sizeof msg,
                     "gore: signature mismatch for %s (rva 0x%llX) - wrong build?",
                     sig->name, static_cast<unsigned long long>(sig->rva));
            SetError(msg);
            return false;
        }
    }
    return true;
}

bool RestoreAll() {
    bool any = false;
    for (LocalHook& h : g_hooks) {
        if (h.installed && h.target && h.patchedSize) {
            DWORD oldProtect = 0;
            if (VirtualProtect(h.target, h.patchedSize, PAGE_EXECUTE_READWRITE,
                               &oldProtect)) {
                memcpy(h.target, h.original, h.patchedSize);
                DWORD ignore = 0;
                VirtualProtect(h.target, h.patchedSize, oldProtect, &ignore);
                FlushInstructionCache(GetCurrentProcess(), h.target,
                                      h.patchedSize);
                any = true;
            }
            h.installed = false;
        }
        if (h.trampoline) {
            VirtualFree(h.trampoline, 0, MEM_RELEASE);
            h.trampoline = nullptr;
        }
    }
    g_cdcDrawSkinned = nullptr;
    g_skinDraw = nullptr;
    g_cdcRigid = nullptr;
    g_bulletDmg = nullptr;
    g_healthDmg = nullptr;
    g_setHealth = nullptr;
    g_spawnDecals = nullptr;
    return any;
}

bool InstallAll() {
    if (!rt::Resolved() && !rt::ResolveOnce()) {
        SetError("gore: runtime resolve failed (prologue spot-check)");
        return false;
    }
    if (!VerifyAllSignaturesImpl()) return false;

    if (!g_tsLockInit) {
        InitializeCriticalSection(&g_tsLock);
        g_tsLockInit = true;
    }
    EnterCriticalSection(&g_tsLock);
    const bool suspended = ThreadSetSuspendAll();

    auto* base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    struct Plan {
        int idx; const HookSig* sig; void* detour; void** slot;
    };
    const Plan plans[] = {
        {0, &kSigCdcDrawSkinned, (void*)&CdcDrawSkinnedDetour, &g_cdcDrawSkinned},
        {1, &kSigSkinDraw,       (void*)&SkinDrawDetour,       &g_skinDraw},
        {2, &kSigCdcRigid,       (void*)&CdcRigidDetour,       &g_cdcRigid},
        {3, &kSigBulletDmg,      (void*)&BulletDmgDetour,      &g_bulletDmg},
        {4, &kSigHealthDmg,      (void*)&HealthDmgDetour,      &g_healthDmg},
        {5, &kSigSetHealth,      (void*)&SetHealthDetour,      &g_setHealth},
        {6, &kSigSpawnDecals,    (void*)&SpawnDecalsDetour,    &g_spawnDecals},
    };

    bool allOk = true;
    for (const Plan& p : plans) {
        LocalHook& h = g_hooks[p.idx];
        if (h.installed) continue;
        unsigned char* target = base + p.sig->rva;
        memcpy(h.original, target, p.sig->steal);
        h.patchedSize = p.sig->steal;
        DWORD oldProtect = 0;
        if (!VirtualProtect(target, p.sig->steal, PAGE_EXECUTE_READWRITE,
                            &oldProtect)) {
            char msg[160];
            snprintf(msg, sizeof msg, "gore: VirtualProtect failed on %s",
                     p.sig->name);
            SetError(msg);
            allOk = false;
            break;
        }
        bool ok = false;
        void* tramp = WriteJumpDetour(target, p.detour, p.sig->steal, &ok);
        DWORD ignore = 0;
        VirtualProtect(target, p.sig->steal, oldProtect, &ignore);
        if (!ok || !tramp) {
            char msg[160];
            snprintf(msg, sizeof msg, "gore: detour write failed on %s",
                     p.sig->name);
            SetError(msg);
            allOk = false;
            break;
        }
        h.target = target;
        h.trampoline = tramp;
        h.installed = true;
        *p.slot = tramp;
    }

    if (suspended) ThreadSetResumeAll();
    LeaveCriticalSection(&g_tsLock);

    if (!allOk) {
        RestoreAll();
        return false;
    }

    rt::SetDecalsTrampoline(
        reinterpret_cast<unsigned long long (*)(void*, int)>(g_spawnDecals));
    TW_Log("gore: 7 detours installed (skinned/skin/rigid/bullet/health/sethealth/decals)");
    return true;
}

int InstalledCount() {
    int n = 0;
    for (const LocalHook& h : g_hooks)
        if (h.installed) ++n;
    return n;
}

}  // namespace

// ---------------------------------------------------------------------------
// VerifyAllSignatures - declared in gore_signatures.h (namespace scope)
// ---------------------------------------------------------------------------

bool VerifyAllSignatures() { return VerifyAllSignaturesImpl(); }

// ---------------------------------------------------------------------------
// gore_menu.h runtime surface
// ---------------------------------------------------------------------------

std::string SetMaster(bool on) {
    const bool prev = State().master.exchange(on);
    if (on) {
        if (prev) return "Gore: already armed";
        if (InstallAll()) {
            State().master.store(true);
            return "Gore: hooks installed (" + std::to_string(InstalledCount()) +
                   "/7)";
        }
        State().master.store(false);
        return std::string("Gore: ") + (g_error[0] ? g_error : "install failed");
    }
    const bool had = RestoreAll();
    State().master.store(false);
    return had ? "Gore: hooks removed" : "Gore: not armed";
}

void SetDismember(bool on) { State().dismember.store(on); }
void SetBloodDecals(bool on) { State().bloodDecals.store(on); }
void SetScreenBlood(bool on) { State().screenBlood.store(on); }
void SetIntensity(float v) { State().intensity.store(ClampIntensity(v)); }

bool Master() { return State().master.load(); }
bool Dismember() { return State().dismember.load(); }
bool BloodDecals() { return State().bloodDecals.load(); }
bool ScreenBlood() { return State().screenBlood.load(); }
float Intensity() { return State().intensity.load(); }

// ---------------------------------------------------------------------------
// C ABI hotkey entry points (called by gore_proxy.c's watcher)
// ---------------------------------------------------------------------------

}  // namespace gore

extern "C" {

const char* GoreHotkeyMaster(void) {
    static char buf[128];
    const std::string status = gore::SetMaster(!gore::Master());
    snprintf(buf, sizeof buf, "%s", status.c_str());
    return buf;
}

void GoreHotkeyDismember(void) { gore::SetDismember(!gore::Dismember()); }
void GoreHotkeyBlood(void) { gore::SetBloodDecals(!gore::BloodDecals()); }

void GoreHotkeyIntensity(void) {
    static const float kSteps[] = {1.f, 2.f, 3.f, 4.f, 6.f, 8.f};
    const float cur = gore::Intensity();
    float next = kSteps[0];
    for (float s : kSteps) {
        if (s > cur + 0.01f) { next = s; break; }
        next = kSteps[0];
    }
    gore::SetIntensity(next);
}

void GoreHotkeyStatus(void) {
    TW_Log(
        "gore: status master=%d dismember=%d blood=%d intensity=%.1f "
        "severed=%u gibs=%u spawned=%u sets=%d big=%d",
        gore::Master() ? 1 : 0, gore::Dismember() ? 1 : 0,
        gore::BloodDecals() ? 1 : 0, gore::Intensity(),
        tw::gore::rt::SeveredVictims(), tw::gore::rt::GibsAlive(),
        tw::gore::rt::GibsSpawned(), tw::gore::rt::GibsLoaded() ? 1 : 0,
        tw::gore::rt::BigMounted() ? 1 : 0);
}

}  // extern "C"

}  // namespace tw
