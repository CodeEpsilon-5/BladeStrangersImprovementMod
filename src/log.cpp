#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace bsr {

static FILE* g_log = nullptr;
static bool g_console = false;
static CRITICAL_SECTION g_log_lock;

uintptr_t GameBase() {
    static uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    return base;
}

void LogInit(bool console) {
    InitializeCriticalSection(&g_log_lock);

    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash) *(slash + 1) = 0;
    lstrcatW(path, L"bsrollback.log");
    g_log = _wfopen(path, L"w");

    if (console && AllocConsole()) {
        FILE* f;
        freopen_s(&f, "CONOUT$", "w", stdout);
        g_console = true;
    }
}

void Log(const char* fmt, ...) {
    char buf[2048];
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = snprintf(buf, sizeof(buf), "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond,
                     t.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf + n, sizeof(buf) - n, fmt, args);
    va_end(args);

    EnterCriticalSection(&g_log_lock);
    if (g_log) {
        fputs(buf, g_log);
        fputc('\n', g_log);
        fflush(g_log);
    }
    if (g_console) {
        fputs(buf, stdout);
        fputc('\n', stdout);
    }
    OutputDebugStringA(buf);
    LeaveCriticalSection(&g_log_lock);
}

}  // namespace bsr
