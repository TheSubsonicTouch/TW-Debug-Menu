// gore_proxy.c - dinput8 proxy shell for the Build-48 gore build.
//
// The original dinput8.dll from TriadWars-Menu (1).zip is renamed to
// dinput8_48.dll and dropped next to this one; we forward the three dinput8
// exports to it (or to the System32 copy as a last resort) and provide the
// gore runtime's hotkey watcher.  All gore logic lives in the C++ objects
// linked into this same DLL (gore_tw.cpp / gore_hooks.cpp); this file is
// only the Windows shell.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

/* --- C entry points from gore_hooks.cpp (extern "C") --------------------- */

extern const char* GoreHotkeyMaster(void);      /* toggles master, returns status */
extern void GoreHotkeyDismember(void);
extern void GoreHotkeyBlood(void);
extern void GoreHotkeyIntensity(void);
extern void GoreHotkeyStatus(void);

/* --- logging (same file as the Build 48 menu) --------------------------- */

static void append_log(const char* fmt, ...) {
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(NULL, path, MAX_PATH)) return;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash) wcscpy(slash + 1, L"TW_MenuLog.txt");
    else wcscpy(path, L"TW_MenuLog.txt");

    HANDLE h = CreateFileW(path, FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[512];
    int n = _snprintf_s(line, sizeof line, _TRUNCATE,
                        "[%04u-%02u-%02u %02u:%02u:%02u] ",
                        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                        st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if (n > (int)sizeof line - 3) n = (int)sizeof line - 3;
    line[n++] = '\r';
    line[n++] = '\n';

    LARGE_INTEGER pos;
    pos.QuadPart = 0;
    SetFilePointerEx(h, pos, NULL, FILE_END);
    DWORD written = 0;
    WriteFile(h, line, (DWORD)n, &written, NULL);
    CloseHandle(h);
}

/* --- real dinput8 resolution -------------------------------------------- */

typedef HRESULT(WINAPI* PFN_DirectInput8Create)(HINSTANCE, DWORD, REFIID,
                                                void**, void*);
typedef HRESULT(WINAPI* PFN_DllCanUnloadNow)(void);
typedef HRESULT(WINAPI* PFN_DllGetClassObject)(REFCLSID, REFIID, void**);

static HMODULE g_real = NULL;
static PFN_DirectInput8Create pDirectInput8Create = NULL;
static PFN_DllCanUnloadNow pDllCanUnloadNow = NULL;
static PFN_DllGetClassObject pDllGetClassObject = NULL;

static HMODULE load_sibling_or_system(void) {
    wchar_t path[MAX_PATH];
    if (GetModuleFileNameW(NULL, path, MAX_PATH)) {
        wchar_t* slash = wcsrchr(path, L'\\');
        if (slash) {
            wcscpy(slash + 1, L"dinput8_48.dll");
            HMODULE h = LoadLibraryW(path);
            if (h) return h;
        }
    }
    return LoadLibraryW(L"C:\\Windows\\System32\\dinput8.dll");
}

static int ensure_real(void) {
    if (g_real) return 1;
    HMODULE h = load_sibling_or_system();
    if (!h) return 0;
    pDirectInput8Create = (PFN_DirectInput8Create)GetProcAddress(
        h, "DirectInput8Create");
    pDllCanUnloadNow =
        (PFN_DllCanUnloadNow)GetProcAddress(h, "DllCanUnloadNow");
    pDllGetClassObject =
        (PFN_DllGetClassObject)GetProcAddress(h, "DllGetClassObject");
    if (!pDirectInput8Create || !pDllCanUnloadNow || !pDllGetClassObject) {
        append_log("gore: dinput8_48.dll exports incomplete (p=%p c=%p g=%p)",
                   (void*)pDirectInput8Create, (void*)pDllCanUnloadNow,
                   (void*)pDllGetClassObject);
        return 0;
    }
    g_real = h;
    append_log("gore: forwarding dinput8 to dinput8_48.dll (Build-48 menu)");
    return 1;
}

HRESULT WINAPI DirectInput8Create(HINSTANCE hinst,
                                                        DWORD version,
                                                        REFIID riid,
                                                        void** out,
                                                        void* unk) {
    if (!ensure_real()) return 0x80004005L; /* E_FAIL */
    return pDirectInput8Create(hinst, version, riid, out, unk);
}

HRESULT WINAPI DllCanUnloadNow(void) {
    if (!ensure_real()) return 0x80004005L;
    return pDllCanUnloadNow();
}

HRESULT WINAPI DllGetClassObject(REFCLSID rclsid,
                                                       REFIID riid,
                                                       void** out) {
    if (!ensure_real()) return 0x80004005L;
    return pDllGetClassObject(rclsid, riid, out);
}

/* --- hotkey watcher (F6 master / F7 dismember / F8 blood / F9 intensity) - */

static int key_edge(int vk, int* prev) {
    const int down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const int edge = down && !*prev;
    *prev = down;
    return edge;
}

static DWORD WINAPI watcher_thread(LPVOID arg) {
    (void)arg;
    Sleep(1500);
    append_log("gore: watcher up (F5 status, F6 master, F7 dismember, F8 blood, F9 intensity)");
    int p5 = 0, p6 = 0, p7 = 0, p8 = 0, p9 = 0;
    for (;;) {
        if (key_edge(VK_F5, &p5)) {
            GoreHotkeyStatus();
        }
        if (key_edge(VK_F6, &p6)) {
            const char* s = GoreHotkeyMaster();
            append_log("gore: F6 -> %s", s ? s : "?");
        }
        if (key_edge(VK_F7, &p7)) {
            GoreHotkeyDismember();
            append_log("gore: F7 dismemberment toggled");
        }
        if (key_edge(VK_F8, &p8)) {
            GoreHotkeyBlood();
            append_log("gore: F8 blood decals toggled");
        }
        if (key_edge(VK_F9, &p9)) {
            GoreHotkeyIntensity();
            append_log("gore: F9 intensity cycled");
        }
        Sleep(60);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void* reserved) {
    (void)inst;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        HANDLE th = CreateThread(NULL, 0, watcher_thread, NULL, 0, NULL);
        if (th) CloseHandle(th);
    }
    return TRUE;
}
