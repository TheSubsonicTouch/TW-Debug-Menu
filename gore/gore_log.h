// gore_log.h - one log function for the gore runtime and hooks: appends to
// TW_MenuLog.txt next to the game exe (same file the Build 48 menu and the
// proxy use).  Header-only so every translation unit shares one definition.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace tw {

inline void TW_Log(const char* fmt, ...) {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) return;
    *slash = L'\0';
    wcscat(path, L"\\TW_MenuLog.txt");

    char line[640];
    size_t used = 0;
    SYSTEMTIME st;
    GetLocalTime(&st);
    used += snprintf(line + used, sizeof line - used, "%02u:%02u:%02u ",
                     st.wHour, st.wMinute, st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    used += vsnprintf(line + used, sizeof line - used - 3, fmt, ap);
    va_end(ap);
    if (used >= sizeof line - 3) used = sizeof line - 4;
    line[used++] = '\r';
    line[used++] = '\n';
    line[used] = '\0';

    HANDLE h = CreateFileW(path, FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, line, (DWORD)used, &written, nullptr);
    CloseHandle(h);
}

}  // namespace tw
