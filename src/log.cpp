#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <iterator>

namespace bsr {

static FILE* g_log = nullptr;
static bool g_console = false;
static CRITICAL_SECTION g_log_lock;

auto GameBase() -> uintptr_t {
    static uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    return base;
}

void LogInit(bool console) {
    InitializeCriticalSection(&g_log_lock);

    // Room for a folder of any length that Windows returns here, plus the file name.
    constexpr wchar_t kFileName[] = L"bsrollback.log";
    wchar_t path[MAX_PATH + std::size(kFileName)];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash) *(slash + 1) = 0;
    lstrcatW(path, kFileName);
    g_log = _wfopen(path, L"w");

    if (console && AllocConsole()) {
        FILE* stream;
        freopen_s(&stream, "CONOUT$", "w", stdout);
        g_console = true;
    }
}

void Log(const char* fmt, ...) {
    char buf[2048];
    SYSTEMTIME time;
    GetLocalTime(&time);
    int length = snprintf(buf, sizeof(buf), "[%02d:%02d:%02d.%03d] ", time.wHour, time.wMinute, time.wSecond,
                          time.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf + length, sizeof(buf) - length, fmt, args);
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
