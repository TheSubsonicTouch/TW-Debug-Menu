// tw_unlock_all_proxy.c - companion module for the Triad Wars offline build.
// No menu C++ sources were found in the checked release archives.
// This companion chains ahead of the compiled Build 48 menu:
//
//   TriadWars.exe --imports--> dinput8.dll   (THIS proxy)
//     |-- forwards DirectInput8Create / DllCanUnloadNow / DllGetClassObject
//     |   to dinput8_48.dll (the user's renamed Build 48 Debug Menu) so the
//     |   stock menu keeps working untouched,
//     |   falling back to the SYSTEM dinput8.dll when dinput8_48.dll is absent
//     |   (the game still starts, only the menu is missing),
//     \-- arms a watcher thread with two extra hotkeys:
//           F8  - Unlock All: run LocalServer\unlock_all.py. That script
//                 writes the fully-unlocked profile (UnlockBag.All plus items/
//                 levels) and touches handlers.py so the local server re-reads
//                 it. Works with the STOCK local server - no server changes.
//           F9  - Unstuck: send one Enter keypress into the game. For the
//                 "press Enter / Continue to" boards and dialogs whose input
//                 is dead; F10 (the menu's own panic reset) still exists.
//
// No game memory is written and nothing is hooked - the only effect on the
// process is the DirectInput forwarder and a background thread polling F8/F9.
// Build with:
//   python3 -m ziglang cc -target x86_64-windows-gnu -shared -O2 \
//       tw_unlock_all_proxy.c tw_unlock_all_proxy.def -o dinput8.dll -lkernel32 -luser32

#include <windows.h>

typedef HRESULT (WINAPI *PFN_DirectInput8Create)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
typedef HRESULT (WINAPI *PFN_DllCanUnloadNow)(void);
typedef HRESULT (WINAPI *PFN_DllGetClassObject)(REFCLSID, REFIID, LPVOID *);

static HMODULE g_real;            /* dinput8_48.dll, else the system dinput8.dll */
static int g_real_is_build48;
static PFN_DirectInput8Create g_create;
static PFN_DllCanUnloadNow g_canunload;
static PFN_DllGetClassObject g_getclassobj;
static volatile LONG g_init;

static void utf8_append(char *dst, size_t *used, size_t cap, const char *src) {
    while (*src && *used < cap - 1) dst[(*used)++] = *src++;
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
    char t[16];
    wsprintfA(t, "%02u:%02u:%02u ", st.wHour, st.wMinute, st.wSecond);
    utf8_append(line, &used, sizeof line, t);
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
            slash[1] = L'\0';
            wchar_t attempt[MAX_PATH];
            wcsncpy(attempt, self, MAX_PATH);
            attempt[MAX_PATH - 1] = L'\0';
            wcscat(attempt, L"dinput8_48.dll");   /* after the slash */
            HMODULE h = LoadLibraryW(attempt);
            if (h) {
                g_real_is_build48 = 1;
                return h;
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
        append_log("UnlockAll proxy: could not load dinput8_48.dll or the system dinput8.dll");
        return;
    }
    g_create = (PFN_DirectInput8Create)GetProcAddress(h, "DirectInput8Create");
    g_canunload = (PFN_DllCanUnloadNow)GetProcAddress(h, "DllCanUnloadNow");
    g_getclassobj = (PFN_DllGetClassObject)GetProcAddress(h, "DllGetClassObject");
    g_real = h;
    InterlockedExchange(&g_init, 1);
    if (!g_create) {
        append_log("UnlockAll proxy: real dinput8 has no DirectInput8Create");
        return;
    }
    append_log(g_real_is_build48
        ? "UnlockAll proxy: chained to the Build 48 Debug Menu (dinput8_48.dll) - F8 = Unlock All, F9 = Unstuck (Enter)"
        : "UnlockAll proxy: dinput8_48.dll not found - the game will run with the SYSTEM DirectInput (no Debug Menu)");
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

/* ------------------------------------------------------------------ *
 * game folder helper                                                  *
 * ------------------------------------------------------------------ */

static void game_folder_w(wchar_t *out, size_t cap) {
    GetModuleFileNameW(NULL, out, (DWORD)cap);
    wchar_t *slash = wcsrchr(out, L'\\');
    if (slash) *slash = L'\0';
}

/* ------------------------------------------------------------------ *
 * F8: unlock all (runs LocalServer\\unlock_all.py)                    *
 * ------------------------------------------------------------------ */

static void request_unlock(void) {
    wchar_t dir[MAX_PATH];
    game_folder_w(dir, MAX_PATH);

    wchar_t script[MAX_PATH];
    wcsncpy(script, dir, MAX_PATH);
    script[MAX_PATH - 1] = L'\0';
    wcscat(script, L"\\LocalServer\\unlock_all.py");
    script[MAX_PATH - 1] = L'\0';
    if (GetFileAttributesW(script) == INVALID_FILE_ATTRIBUTES) {
        append_log("UnlockAll: F8 pressed but LocalServer\\unlock_all.py is missing - run install_unlock_all.py first");
        return;
    }

    wchar_t params[MAX_PATH + 32];
    wcsncpy(params, L"\"", MAX_PATH + 32);
    wcscat(params, script);
    wcscat(params, L"\"");

    /* pythonw.exe keeps the console hidden; fall back to python.exe */
    const wchar_t *interpreters[] = { L"pythonw.exe", L"python.exe", L"py.exe" };
    int started = 0;
    for (int i = 0; i < 3 && !started; ++i) {
        wchar_t cmd[MAX_PATH + 40];
        wcsncpy(cmd, interpreters[i], MAX_PATH + 40);
        wcscat(cmd, L" ");
        wcscat(cmd, params);
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof si);
        si.cb = sizeof si;
        ZeroMemory(&pi, sizeof pi);
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE,
                           CREATE_NO_WINDOW | DETACHED_PROCESS,
                           NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            started = 1;
        }
    }
    append_log(started
        ? "UnlockAll: F8 - unlock requested (LocalServer\\unlock_all.py runs against the profile; the change lands on the game's next request to the local server - quit to menu or restart to see it)"
        : "UnlockAll: F8 - could not start Python. Install Python 3 and tick 'Add python to PATH', or run 'python LocalServer\\unlock_all.py' by hand");
}

/* ------------------------------------------------------------------ *
 * F9: unstuck - press Enter for the game                             *
 * ------------------------------------------------------------------ */

static void send_enter(void) {
    INPUT in[2];
    ZeroMemory(in, sizeof in);
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_RETURN;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = VK_RETURN;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));

    /* belt and braces: also post the message pair to the foreground window */
    HWND fg = GetForegroundWindow();
    if (fg) {
        PostMessageW(fg, WM_KEYDOWN, VK_RETURN, 0x001C0001);
        PostMessageW(fg, WM_KEYUP, VK_RETURN, 0xC01C0001);
    }
    append_log("UnlockAll: F9 - sent Enter (force-continue)");
}

/* ------------------------------------------------------------------ *
 * watcher thread                                                      *
 * ------------------------------------------------------------------ */

static DWORD WINAPI watcher(LPVOID unused) {
    (void)unused;
    Sleep(1500);                                 /* let the process finish loading */
    int f8_was_down = 0, f9_was_down = 0;
    ULONGLONG f9_last = 0;
    for (;;) {
        int f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
        int f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
        HWND foreground = GetForegroundWindow();
        DWORD pid = 0;
        if (foreground) GetWindowThreadProcessId(foreground, &pid);
        int active = pid == GetCurrentProcessId();
        if (active && f8 && !f8_was_down) request_unlock();
        if (active && f9 && !f9_was_down) {
            ULONGLONG now = GetTickCount64();
            if (now - f9_last > 150) { send_enter(); f9_last = now; }
        }
        f8_was_down = f8;
        f9_was_down = f9;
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
