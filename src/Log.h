// MPC Track Mixer - optional debug log: set TRACKMIXER_LOG=<file> before starting the player.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#pragma once
#include <windows.h>
#include <cstdarg>
#include <cstdio>

inline void TmLog(const wchar_t* fmt, ...)
{
    static wchar_t path[MAX_PATH] = { 0 };
    static int state = 0; // 0 unknown, 1 on, 2 off
    if (state == 0) state = GetEnvironmentVariableW(L"TRACKMIXER_LOG", path, MAX_PATH) ? 1 : 2;
    if (state != 1) return;
    wchar_t line[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(line, _TRUNCATE, fmt, ap);
    va_end(ap);
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"a, ccs=UTF-8") == 0 && f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fwprintf(f, L"%02d:%02d:%02d.%03d [%5lu] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, GetCurrentThreadId(), line);
        fclose(f);
    }
}
