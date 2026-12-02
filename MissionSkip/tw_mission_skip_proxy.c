// tw_mission_skip_proxy.c - companion "Mission Skip" module for the Triad Wars
// offline build. Build 48 of the Debug Menu (dinput8.dll) cannot be extended
// because its source was never published, so this tiny DLL chains ahead of it:
//
//   TriadWars.exe --imports--> dinput8.dll   (THIS proxy)
//     |-- forwards DirectInput8Create / DllCanUnloadNow / DllGetClassObject
//     |   to dinput8_48.dll (the user's renamed Build 48 Debug Menu) so the
//     |   stock menu keeps working untouched,
//     |   falling back to the SYSTEM dinput8.dll when dinput8_48.dll is absent
//     |   (the game still starts, only the menu is missing),
//     \-- arms a watcher thread: press F11 anywhere in the game to request a
//         mission skip. The request is a flag file (LocalServer\mission_skip.request)
//         which the local server consumes on the very next request from the game
//         (or that `python MissionSkip\mission_skip.py --skip` applies to the
//         save offline). The skip is applied to the save blob and shows up the
//         next time the game loads it.
//
// No game memory is written and nothing is hooked - the only effect on the
// process is the DirectInput forwarder and a background thread polling F11.
// Build with:  zig cc -target x86_64-windows-gnu -shared -O2 tw_mission_skip_proxy.c tw_mission_skip_proxy.def -o dinput8.dll -lkernel32 -luser32

#include <windows.h>

typedef HRESULT (WINAPI *PFN_DirectInput8Create)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
typedef HRESULT (WINAPI *PFN_DllCanUnloadNow)(void);
typedef HRESULT (WINAPI *PFN_DllGetClassObject)(REFCLSID, REFIID, LPVOID *);
typedef HRESULT (WINAPI *PFN_TW_RealDirectInput8Create)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);

static HMODULE g_real;            /* dinput8_48.dll, else the system dinput8.dll */
static int g_real_is_build48;     /* 1 when chained to the Build 48 menu */
static PFN_DirectInput8Create g_create;
static PFN_DllCanUnloadNow g_canunload;
static PFN_DllGetClassObject g_getclassobj;
static PFN_TW_RealDirectInput8Create g_realcreate;
static volatile LONG g_init;      /* 0 = not finished, 1 = done */

static void utf8_append(char *dst, size_t *used, size_t cap, const char *src) {
    while (*src && *used < cap - 1) dst[(*used)++] = *src++;
    dst[*used] = '\0';
}

static void u32_append(char *dst, size_t *used, size_t cap, unsigned v) {
    char tmp[12];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v && n < 11) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n && *used < cap - 1) dst[(*used)++] = tmp[--n];
    dst[*used] = '\0';
}

static void append_log(const char *msg) {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    wchar_t *slash = wcsrchr(path, L'\\');
    if (!slash) return;
    *slash = L'\0';
    wcscat(path, L"\\TW_MenuLog.txt");

    char line[512];
    size_t used = 0;
    SYSTEMTIME st;
    GetLocalTime(&st);
    unsigned nums[3] = { st.wHour, st.wMinute, st.wSecond };
    for (int i = 0; i < 3; ++i) {
        if (nums[i] < 10) utf8_append(line, &used, sizeof line, "0");
        u32_append(line, &used, sizeof line, nums[i]);
        if (i < 2) utf8_append(line, &used, sizeof line, ":");
    }
    utf8_append(line, &used, sizeof line, " ");
    utf8_append(line, &used, sizeof line, msg);
    utf8_append(line, &used, sizeof line, "\r\n");

    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, line, (DWORD)used, &written, NULL);
    CloseHandle(h);
}

static HMODULE sibling_or_system(void) {
    wchar_t self[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH);
    if (n && n < MAX_PATH) {
        wchar_t *slash = wcsrchr(self, L'\\');
        if (slash) {
            wchar_t attempt[MAX_PATH];
            wcsncpy(attempt, self, MAX_PATH);
            attempt[MAX_PATH - 1] = L'\0';
            wchar_t *end = attempt + wcslen(attempt);
            if ((size_t)(end - attempt) + wcslen(L"dinput8_48.dll") < MAX_PATH) {
                wcscat(attempt, L"dinput8_48.dll");   /* after the slash */
                HMODULE h = LoadLibraryW(attempt);
                if (h) {
                    g_real_is_build48 = 1;
                    return h;
                }
            }
        }
    }
    wchar_t sysdir[MAX_PATH];
    if (GetSystemDirectoryW(sysdir, MAX_PATH)) {
        wcscat(sysdir, L"\\dinput8.dll");
        HMODULE h = LoadLibraryW(sysdir);
        if (h) {
            g_real_is_build48 = 0;
            return h;
        }
    }
    return NULL;
}

static void ensure_real(void) {
    if (g_init) return;
    HMODULE h = sibling_or_system();
    if (!h) {
        append_log("MissionSkip proxy: could not load dinput8_48.dll or the system dinput8.dll");
        return;                       /* g_init stays 0: a later call may retry */
    }
    g_create = (PFN_DirectInput8Create)GetProcAddress(h, "DirectInput8Create");
    g_canunload = (PFN_DllCanUnloadNow)GetProcAddress(h, "DllCanUnloadNow");
    g_getclassobj = (PFN_DllGetClassObject)GetProcAddress(h, "DllGetClassObject");
    g_realcreate = (PFN_TW_RealDirectInput8Create)GetProcAddress(h, "TW_RealDirectInput8Create");
    g_real = h;
    InterlockedExchange(&g_init, 1);
    if (!g_create) {
        append_log("MissionSkip proxy: real dinput8 has no DirectInput8Create");
        return;
    }
    append_log(g_real_is_build48
        ? "MissionSkip proxy: chained to the Build 48 Debug Menu (dinput8_48.dll) - press F11 in game to skip the prologue, tutorials and the current mission"
        : "MissionSkip proxy: dinput8_48.dll not found - the game will run with the SYSTEM DirectInput (no Debug Menu)");
}

/* ------------------------------------------------------------------ *
 * exported DirectInput thunks                                        *
 * ------------------------------------------------------------------ */

HRESULT WINAPI DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid, LPVOID *out, LPUNKNOWN outer) {
    ensure_real();
    if (!g_create) return E_FAIL;
    return g_create(inst, ver, iid, out, outer);
}

HRESULT WINAPI DllCanUnloadNow(void) {
    ensure_real();
    return g_canunload ? g_canunload() : S_FALSE;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID *out) {
    ensure_real();
    return g_getclassobj ? g_getclassobj(clsid, iid, out)
                         : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI TW_RealDirectInput8Create(HINSTANCE inst, DWORD ver, REFIID iid, LPVOID *out, LPUNKNOWN outer) {
    ensure_real();
    if (g_realcreate) return g_realcreate(inst, ver, iid, out, outer);
    if (g_create) return g_create(inst, ver, iid, out, outer);
    return E_FAIL;
}

/* ------------------------------------------------------------------ *
 * F11 watcher: ask the local server (or the offline tool) to skip   *
 * ------------------------------------------------------------------ */

static void game_folder_w(wchar_t *out, size_t cap) {
    GetModuleFileNameW(NULL, out, (DWORD)cap);
    wchar_t *slash = wcsrchr(out, L'\\');
    if (slash) *slash = L'\0';
}

static void write_request(void) {
    wchar_t dir[MAX_PATH];
    game_folder_w(dir, MAX_PATH);

    wchar_t path[MAX_PATH];
    wcsncpy(path, dir, MAX_PATH);
    path[MAX_PATH - 1] = L'\0';
    wcscat(path, L"\\LocalServer");
    path[MAX_PATH - 1] = L'\0';
    CreateDirectoryW(path, NULL);               /* fine if it already exists */
    wcscat(path, L"\\mission_skip.request");
    path[MAX_PATH - 1] = L'\0';

    char body[128];
    size_t used = 0;
    SYSTEMTIME st;
    GetSystemTime(&st);
    utf8_append(body, &used, sizeof body, "{\"request\":\"skip\",\"mode\":\"all\",\"utc\":\"");
    {
        char t[32];
        size_t u = 0;
        unsigned yy = st.wYear;
        t[u++] = (char)('0' + (yy / 1000) % 10);
        t[u++] = (char)('0' + (yy / 100) % 10);
        t[u++] = (char)('0' + (yy / 10) % 10);
        t[u++] = (char)('0' + yy % 10);
        t[u++] = '-';
        if (st.wMonth < 10) t[u++] = '0';
        u32_append(t, &u, sizeof t, st.wMonth);
        t[u++] = '-';
        if (st.wDay < 10) t[u++] = '0';
        u32_append(t, &u, sizeof t, st.wDay);
        t[u++] = 'T';
        if (st.wHour < 10) t[u++] = '0';
        u32_append(t, &u, sizeof t, st.wHour);
        t[u++] = ':';
        if (st.wMinute < 10) t[u++] = '0';
        u32_append(t, &u, sizeof t, st.wMinute);
        t[u++] = ':';
        if (st.wSecond < 10) t[u++] = '0';
        u32_append(t, &u, sizeof t, st.wSecond);
        t[u++] = 'Z';
        t[u] = '\0';
        utf8_append(body, &used, sizeof body, t);
    }
    utf8_append(body, &used, sizeof body, "\"}\r\n");

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        append_log("MissionSkip: could not write LocalServer\\mission_skip.request");
        return;
    }
    DWORD written = 0;
    WriteFile(h, body, (DWORD)used, &written, NULL);
    CloseHandle(h);
    append_log("MissionSkip: skip requested (F11) - the prologue, tutorials and the current mission will read as completed when the save is next loaded (quit to menu or restart).");
}

static DWORD WINAPI watcher(LPVOID unused) {
    (void)unused;
    Sleep(1500);                                 /* let the process finish loading */
    int was_down = 0;
    for (;;) {
        int down = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
        if (down && !was_down) write_request();
        was_down = down;
        Sleep(60);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        HANDLE t = CreateThread(NULL, 0, watcher, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
