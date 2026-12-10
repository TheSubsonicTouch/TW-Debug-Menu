// gore_hooks.cpp - the gore pack's runtime half: locate the three game
// functions, patch them, and do the gore when they fire.
//
// Safety, in order:
//
//   1. Nothing is patched until the bytes are checked. Each target is found
//      by its RVA hint and, failing that, by its own log string (find the
//      string, find the RIP-relative LEA that names it, take the containing
//      function from .pdata). Both paths end at the same test: the function's
//      opening bytes must equal the sequence gore_signatures.h captured from
//      the real TriadWars.exe. A different build answers "unavailable".
//   2. The jump is FF 25 [rip+0] + a 64-bit absolute address - never a rel32
//      across modules (the freecam build-4 lesson).
//   3. Every other thread is suspended for the write, and the write is
//      skipped and retried if any thread's RIP is inside the patched bytes.
//   4. Turning the pack off puts the game's own bytes back, read back and
//      verified while the threads are still stopped.
//
// What each hook does with the game:
//
//   ApplyHealthDamage  every point of damage enters here; with the
//                      dismemberment toggle on, the damage fed to the game is
//                      scaled by intensity. The game derives its own severity
//                      (0/1/2) from that number, so the amplified hit lands
//                      in its heaviest reaction bucket - that is the
//                      dismemberment amplifier, and it is what makes kills
//                      violent without inventing data the game does not have.
//   SetHealth          the exact moment someone dies (dead flag at +0x78,
//                      then UFG::EvtEntityDied is posted). A death while the
//                      pack is armed posts a strong screen splatter.
//   SpawnDecals        the game's decal spawner; with blood decals on it is
//                      called extra times per hit, which is the game's own
//                      blood/wound decals laid down thicker - the blood-pool
//                      half of the port.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>

#include "gore_hooks.h"

#include "gore_core.h"
#include "gore_menu.h"
#include "gore_signatures.h"
#include "log.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace tw {
namespace gore {

namespace {

// --- module view ----------------------------------------------------------

struct Section {
    std::uint8_t* va;
    std::size_t size;
    bool executable;
    bool readable;
};

struct ModuleView {
    std::uint8_t* base = nullptr;
    std::vector<Section> sections;
    const RUNTIME_FUNCTION* pdata = nullptr;
    std::size_t pdataCount = 0;
    bool built = false;
};

ModuleView g_view;

bool BuildView() {
    if (g_view.built) return true;
    auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    if (!base) return false;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        Section s;
        s.va = base + sec[i].VirtualAddress;
        s.size = sec[i].Misc.VirtualSize;
        const DWORD ch = sec[i].Characteristics;
        s.executable = (ch & IMAGE_SCN_MEM_EXECUTE) != 0;
        s.readable = (ch & IMAGE_SCN_MEM_READ) != 0;
        if (s.size) g_view.sections.push_back(s);
    }

    const auto& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dd.VirtualAddress && dd.Size) {
        g_view.pdata = reinterpret_cast<const RUNTIME_FUNCTION*>(base + dd.VirtualAddress);
        g_view.pdataCount = dd.Size / sizeof(RUNTIME_FUNCTION);
    }

    g_view.base = base;
    g_view.built = true;
    return true;
}

// Function start containing rva, from .pdata (sorted by BeginAddress).
std::uint32_t FuncStartOf(std::uint32_t rva) {
    std::size_t lo = 0, hi = g_view.pdataCount;
    while (lo < hi) {
        const std::size_t mid = (lo + hi) / 2;
        if (g_view.pdata[mid].BeginAddress <= rva) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return 0;
    const RUNTIME_FUNCTION& f = g_view.pdata[lo - 1];
    if (rva >= f.BeginAddress && rva < f.EndAddress) return f.BeginAddress;
    return 0;
}

bool BytesMatch(const void* at, const void* want, std::size_t n) {
    return std::memcmp(at, want, n) == 0;
}

// --- string + LEA scan ------------------------------------------------------

const std::uint8_t* FindString(const char* needle, std::size_t len) {
    for (const Section& s : g_view.sections) {
        if (!s.readable || s.executable) continue;   // strings live in data
        if (s.size < len) continue;
        for (std::size_t i = 0; i + len <= s.size; ++i) {
            if (s.va[i] != static_cast<std::uint8_t>(needle[0])) continue;
            if (std::memcmp(s.va + i, needle, len) == 0) return s.va + i;
        }
    }
    return nullptr;
}

// Every RIP-relative LEA whose target is `target`, as instruction starts.
std::vector<std::uint8_t*> LeaRefsTo(const std::uint8_t* target) {
    std::vector<std::uint8_t*> out;
    for (const Section& s : g_view.sections) {
        if (!s.executable || s.size < 8) continue;
        for (std::size_t j = 1; j + 6 <= s.size; ++j) {
            const std::uint8_t b = s.va[j];
            if (b != 0x8D) continue;
            const std::uint8_t rex = s.va[j - 1];
            if ((rex & 0xF0) != 0x40) continue;
            const std::uint8_t modrm = s.va[j + 1];
            if ((modrm & 0xC7) != 0x05) continue;
            std::int32_t disp;
            std::memcpy(&disp, s.va + j + 2, 4);
            const std::uint8_t* end = s.va + j + 6;
            if (end + disp == target) out.push_back(s.va + j - 1);
        }
    }
    return out;
}

bool BodyReferences(std::uint32_t funcStartRva, std::uint32_t funcEndRva,
                    const std::uint8_t* needle) {
    for (std::uint8_t* ref : LeaRefsTo(needle)) {
        const std::uint32_t rva = static_cast<std::uint32_t>(ref - g_view.base);
        if (rva >= funcStartRva && rva < funcEndRva) return true;
    }
    return false;
}

// --- locating --------------------------------------------------------------

// Accepts a candidate only when: prologue bytes match, the function's own
// needle is referenced from inside it, and (if set) the cross needle too.
std::uint8_t* AcceptCandidate(std::uint32_t startRva, const Signature& sig) {
    if (!g_view.pdata) return nullptr;
    // find the end from .pdata
    std::size_t lo = 0, hi = g_view.pdataCount;
    while (lo < hi) {
        const std::size_t mid = (lo + hi) / 2;
        if (g_view.pdata[mid].BeginAddress <= startRva) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0) return nullptr;
    const RUNTIME_FUNCTION& f = g_view.pdata[lo - 1];
    if (f.BeginAddress != startRva || f.EndAddress <= f.BeginAddress) return nullptr;

    std::uint8_t* at = g_view.base + startRva;
    if (!BytesMatch(at, sig.prologue, sig.prologueLen)) return nullptr;

    const std::uint8_t* needle = FindString(sig.needle, std::strlen(sig.needle));
    if (!needle || !BodyReferences(f.BeginAddress, f.EndAddress, needle)) return nullptr;

    if (sig.crossNeedle) {
        const std::uint8_t* cross = FindString(sig.crossNeedle, std::strlen(sig.crossNeedle));
        if (!cross || !BodyReferences(f.BeginAddress, f.EndAddress, cross)) return nullptr;
    }
    return at;
}

std::uint8_t* Locate(const Signature& sig) {
    if (!BuildView()) return nullptr;

    // 1. the recorded RVA for this build
    if (sig.rvaHint) {
        if (std::uint8_t* at = AcceptCandidate(sig.rvaHint, sig)) {
            TW_Log("Gore: %s found at recorded RVA 0x%X", sig.name, sig.rvaHint);
            return at;
        }
        TW_Log("Gore: %s bytes at RVA 0x%X do not match this build", sig.name, sig.rvaHint);
    }

    // 2. the function's own log string -> LEA -> containing function
    const std::uint8_t* needle = FindString(sig.needle, std::strlen(sig.needle));
    if (!needle) {
        TW_Log("Gore: string %s not present - wrong game build", sig.needle);
        return nullptr;
    }
    std::uint8_t* best = nullptr;
    std::size_t bestSize = 0;
    for (std::uint8_t* ref : LeaRefsTo(needle)) {
        const std::uint32_t rva = static_cast<std::uint32_t>(ref - g_view.base);
        const std::uint32_t start = FuncStartOf(rva);
        if (!start) continue;
        // name-registration thunks reference the same strings and are tiny;
        // the implementation is the largest candidate that passes the checks.
        std::size_t size = 0;
        for (std::size_t i = 0; i < g_view.pdataCount; ++i)
            if (g_view.pdata[i].BeginAddress == start) { size = g_view.pdata[i].EndAddress - start; break; }
        if (size < 0x80) continue;
        std::uint8_t* at = AcceptCandidate(start, sig);
        if (at && size > bestSize) { best = at; bestSize = size; }
    }
    if (best)
        TW_Log("Gore: %s found by string scan at %p", sig.name, static_cast<void*>(best));
    else
        TW_Log("Gore: %s not found by string scan", sig.name);
    return best;
}

// --- trampoline + patching (the freecam way) --------------------------------

struct ThreadSet {
    HANDLE handles[512];
    int count;
};

void SuspendOthers(ThreadSet& set) {
    set.count = 0;
    const DWORD self = GetCurrentThreadId();
    const DWORD pid = GetCurrentProcessId();

    DWORD ids[512];
    int idCount = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te;
        te.dwSize = sizeof te;
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
                if (idCount >= 512) break;
                ids[idCount++] = te.th32ThreadID;
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    }

    for (int i = 0; i < idCount && set.count < 512; ++i) {
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                              FALSE, ids[i]);
        if (!h) continue;
        if (SuspendThread(h) == static_cast<DWORD>(-1)) { CloseHandle(h); continue; }
        set.handles[set.count++] = h;
    }
}

void ResumeAll(ThreadSet& set) {
    for (int i = 0; i < set.count; ++i) {
        ResumeThread(set.handles[i]);
        CloseHandle(set.handles[i]);
    }
    set.count = 0;
}

bool AnyThreadInside(const ThreadSet& set, uintptr_t lo, uintptr_t hi) {
    for (int i = 0; i < set.count; ++i) {
        CONTEXT ctx;
        std::memset(&ctx, 0, sizeof ctx);
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (!GetThreadContext(set.handles[i], &ctx)) continue;
        const uintptr_t rip = static_cast<uintptr_t>(ctx.Rip);
        if (rip >= lo && rip < hi) return true;
    }
    return false;
}

void WriteAbsoluteJump(std::uint8_t* at, void* dest) {
    at[0] = 0xFF;
    at[1] = 0x25;
    const std::uint32_t zero = 0;
    std::memcpy(at + 2, &zero, 4);
    std::memcpy(at + 6, &dest, 8);
}

// Stolen bytes must be position independent: a rel8/rel32 inside them would
// land somewhere else once copied. The generator already proved this at build
// time; check again at runtime, cheap and exact.
bool StealIsRelocatable(const std::uint8_t* p, std::uint32_t n) {
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::uint8_t c = p[i];
        if (c == 0xE8 || c == 0xE9 || c == 0xEB) return false;
        if (c == 0x0F && i + 1 < n && (p[i + 1] & 0xF0) == 0x80) return false;
    }
    return true;
}

struct Hook {
    const Signature* sig = nullptr;
    std::uint8_t* target = nullptr;      // game function entry
    std::uint8_t* trampoline = nullptr;  // our copy: stolen bytes + jump back
    void* detour = nullptr;
    std::uint8_t original[32];
    std::uint32_t steal = 0;
    bool installed = false;
};

Hook g_hooks[kSignatureCount];
std::mutex g_masterMutex;

// Bound by name in BindDetours so the detours never depend on array order.
Hook* g_hApply = nullptr;
Hook* g_hSet = nullptr;
Hook* g_hDecals = nullptr;

constexpr std::size_t kJumpBytes = 14;   // ff 25 00 00 00 00 + 8-byte address

bool BuildTrampoline(Hook& h) {
    if (h.trampoline) return true;
    void* copy = VirtualAlloc(nullptr, 0x100, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!copy) {
        TW_Log("Gore: could not allocate a trampoline for %s", h.sig->name);
        return false;
    }
    auto* c = static_cast<std::uint8_t*>(copy);
    std::memcpy(c, h.target, h.steal);
    WriteAbsoluteJump(c + h.steal, h.target + h.steal);
    FlushInstructionCache(GetCurrentProcess(), copy, h.steal + kJumpBytes);
    h.trampoline = c;
    return true;
}

bool InstallHook(Hook& h) {
    if (h.installed) return true;
    if (!h.target) return false;

    // Re-verify right before patching: the bytes are the contract.
    if (!BytesMatch(h.target, h.sig->prologue, h.sig->prologueLen)) {
        TW_Log("Gore: %s no longer matches at %p; not hooking it",
               h.sig->name, static_cast<void*>(h.target));
        return false;
    }
    if (h.steal < kJumpBytes || !StealIsRelocatable(h.target, h.steal)) {
        TW_Log("Gore: %s cannot be redirected safely; not hooking it", h.sig->name);
        return false;
    }
    if (!BuildTrampoline(h)) return false;

    std::memcpy(h.original, h.target, h.steal);

    bool patched = false;
    for (int attempt = 0; attempt < 100 && !patched; ++attempt) {
        ThreadSet others;
        SuspendOthers(others);
        if (AnyThreadInside(others,
                            reinterpret_cast<uintptr_t>(h.target),
                            reinterpret_cast<uintptr_t>(h.target) + h.steal)) {
            ResumeAll(others);
            Sleep(1);
            continue;
        }

        DWORD old = 0;
        if (!VirtualProtect(h.target, h.steal, PAGE_EXECUTE_READWRITE, &old)) {
            ResumeAll(others);
            TW_Log("Gore: could not unlock %s for writing", h.sig->name);
            return false;
        }
        WriteAbsoluteJump(h.target, h.detour);
        std::memset(h.target + kJumpBytes, 0xCC, h.steal - kJumpBytes);

        // Read the patch back while everything is still stopped.
        bool written = BytesMatch(h.target, "\xFF\x25\x00\x00\x00\x00", 6);
        void* there = nullptr;
        if (written) std::memcpy(&there, h.target + 6, 8);
        if (!written || there != h.detour) {
            std::memcpy(h.target, h.original, h.steal);
            written = false;
        }

        VirtualProtect(h.target, h.steal, old, &old);
        FlushInstructionCache(GetCurrentProcess(), h.target, h.steal);
        ResumeAll(others);

        if (!written) {
            TW_Log("Gore: %s did not take the patch; original put back", h.sig->name);
            return false;
        }
        patched = true;
    }
    if (!patched) {
        TW_Log("Gore: %s could not be patched; leaving it alone", h.sig->name);
        return false;
    }

    h.installed = true;
    TW_Log("Gore: hooked %s at %p (original at %p)", h.sig->name,
           static_cast<void*>(h.target), static_cast<void*>(h.trampoline));
    return true;
}

bool RemoveHook(Hook& h) {
    if (!h.installed) return true;

    bool ok = false;
    for (int attempt = 0; attempt < 100 && !ok; ++attempt) {
        ThreadSet others;
        SuspendOthers(others);
        if (AnyThreadInside(others,
                            reinterpret_cast<uintptr_t>(h.target),
                            reinterpret_cast<uintptr_t>(h.target) + h.steal)) {
            ResumeAll(others);
            Sleep(1);
            continue;
        }
        DWORD old = 0;
        if (VirtualProtect(h.target, h.steal, PAGE_EXECUTE_READWRITE, &old)) {
            std::memcpy(h.target, h.original, h.steal);
            VirtualProtect(h.target, h.steal, old, &old);
            FlushInstructionCache(GetCurrentProcess(), h.target, h.steal);
            ok = BytesMatch(h.target, h.original, h.steal);
        }
        ResumeAll(others);
    }
    h.installed = false;
    TW_Log(ok ? "Gore: %s is back to the game's own code" : "Gore: could not restore %s",
           h.sig->name);
    return ok;
}

// --- the detours ------------------------------------------------------------

using ApplyHealthDamageFn = unsigned long long (*)(void*, int, void*, void*, unsigned long long);
using SetHealthFn = unsigned long long (*)(void*, int, void*);
using SpawnDecalsFn = unsigned long long (*)(void*, int);

// The dead flag inside HealthComponent (+0x78): set by SetHealth when health
// reaches zero. Read around the original call so a heal never counts.
constexpr std::size_t kDeadFlagOff = 0x78;

bool Readable(const void* p, std::size_t n) {
    if (!p) return false;
    const auto* b = static_cast<const std::uint8_t*>(p);
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(b, &mbi, sizeof mbi) != sizeof mbi) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const DWORD prot = mbi.Protect & 0xFF;
    const bool okProt = prot == PAGE_READONLY || prot == PAGE_READWRITE ||
                        prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READ ||
                        prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
    if (!okProt) return false;
    // If the range crosses a page boundary, the last byte must be readable too.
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

unsigned long long detourApplyHealthDamage(void* self, int damage, void* a3, void* a4,
                                           unsigned long long a5) {
    GoreState& st = State();
    if (st.master.load(std::memory_order_relaxed) &&
        st.dismember.load(std::memory_order_relaxed) && damage > 0) {
        const float intensity = st.intensity.load(std::memory_order_relaxed);
        const int amplified = AmplifiedDamage(damage, intensity);
        st.hits.fetch_add(1, std::memory_order_relaxed);
        if (amplified != damage) damage = amplified;
        // A big hit while the pack is on leaves a light screen splash, the
        // way Dinky's screen debris answers violence near the camera.
        if (st.screenBlood.load(std::memory_order_relaxed) && damage >= 75)
            PostSplatter(Now(), 0.6f, false);
    }
    auto tramp = reinterpret_cast<ApplyHealthDamageFn>(g_hApply->trampoline);
    return tramp(self, damage, a3, a4, a5);
}

unsigned long long detourSetHealth(void* self, int newHealth, void* killer) {
    unsigned char deadBefore = 0;
    if (Readable(static_cast<const std::uint8_t*>(self) + kDeadFlagOff, 1))
        deadBefore = *(static_cast<std::uint8_t*>(self) + kDeadFlagOff);

    auto tramp = reinterpret_cast<SetHealthFn>(g_hSet->trampoline);
    const unsigned long long r = tramp(self, newHealth, killer);

    GoreState& st = State();
    if (st.master.load(std::memory_order_relaxed) && self &&
        Readable(static_cast<const std::uint8_t*>(self) + kDeadFlagOff, 1)) {
        const unsigned char deadAfter = *(static_cast<std::uint8_t*>(self) + kDeadFlagOff);
        if (deadAfter && !deadBefore) {
            st.deaths.fetch_add(1, std::memory_order_relaxed);
            if (st.screenBlood.load(std::memory_order_relaxed)) {
                const float k = ClampIntensity(st.intensity.load(std::memory_order_relaxed));
                PostSplatter(Now(), k > 4.0f ? 4.0f : k, true);
            }
        }
    }
    return r;
}

unsigned long long detourSpawnDecals(void* self, int n) {
    auto tramp = reinterpret_cast<SpawnDecalsFn>(g_hDecals->trampoline);
    unsigned long long r = tramp(self, n);
    GoreState& st = State();
    if (self && st.master.load(std::memory_order_relaxed) &&
        st.bloodDecals.load(std::memory_order_relaxed)) {
        const int extras = ExtraDecalSpawns(st.intensity.load(std::memory_order_relaxed));
        for (int i = 0; i < extras; ++i) r = tramp(self, n);
        st.decalExtras.fetch_add(static_cast<std::uint32_t>(extras),
                                 std::memory_order_relaxed);
    }
    return r;
}

void BindDetours() {
    for (std::size_t i = 0; i < kSignatureCount; ++i) {
        Hook& h = g_hooks[i];
        h.sig = &kSignatures[i];
        h.steal = kSignatures[i].stealLen;
        const std::string n = kSignatures[i].name;
        if (n == "ApplyHealthDamage") {
            h.detour = reinterpret_cast<void*>(&detourApplyHealthDamage);
            g_hApply = &h;
        } else if (n == "SetHealth") {
            h.detour = reinterpret_cast<void*>(&detourSetHealth);
            g_hSet = &h;
        } else if (n == "SpawnDecals") {
            h.detour = reinterpret_cast<void*>(&detourSpawnDecals);
            g_hDecals = &h;
        }
    }
}

int InstalledCount() {
    int n = 0;
    for (std::size_t i = 0; i < kSignatureCount; ++i)
        if (g_hooks[i].installed) ++n;
    return n;
}

std::string InstalledStatus() {
    char buf[64];
    std::snprintf(buf, sizeof buf, "Gore: hooks installed (%d/%d)",
                  InstalledCount(), static_cast<int>(kSignatureCount));
    return buf;
}

}  // namespace

// --- public surface (gore_menu.h) ------------------------------------------

std::string SetMaster(bool on) {
    std::lock_guard<std::mutex> lock(g_masterMutex);
    GoreState& st = State();

    if (!on) {
        if (!st.master.load()) return "Gore: already off";
        for (Hook& h : g_hooks) RemoveHook(h);
        st.master.store(false);
        return "Gore: original code restored";
    }

    if (st.master.load()) return InstalledStatus();

    static bool bindOnce = false;
    if (!bindOnce) {
        BindDetours();
        if (!g_hApply || !g_hSet || !g_hDecals) {
            return "Gore: internal error - signatures incomplete";
        }
        bindOnce = true;
    }

    // Locate every target first; patch only what is found.
    for (std::size_t i = 0; i < kSignatureCount; ++i) {
        if (!g_hooks[i].target) g_hooks[i].target = Locate(kSignatures[i]);
    }

    int found = 0, hooked = 0;
    for (std::size_t i = 0; i < kSignatureCount; ++i) {
        if (!g_hooks[i].target) continue;
        ++found;
        if (InstallHook(g_hooks[i])) ++hooked;
    }

    if (hooked == 0) {
        st.master.store(false);
        return found == 0
                   ? std::string("Gore: signature mismatch - unavailable")
                   : std::string("Gore: hooks refused - nothing patched");
    }
    st.master.store(true);
    TW_Log("Gore: pack armed (%d/%d hooks)", hooked, found);
    return InstalledStatus();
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

}  // namespace gore
}  // namespace tw
