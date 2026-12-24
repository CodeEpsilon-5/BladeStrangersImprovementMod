#include "log.h"

#include <windows.h>

#include <array>
#include <cstdio>

namespace bsr {

static FILE* g_log = nullptr;
static bool g_console = false;
static CRITICAL_SECTION g_log_lock;

void LogInit(bool console) {
    InitializeCriticalSection(&g_log_lock);

    // Room for a folder of any length that Windows returns here, plus the file name.
    constexpr auto kFileName = std::to_array(L"bsrollback.log");
    std::array<wchar_t, MAX_PATH + kFileName.size()> path;
    GetModuleFileNameW(nullptr, path.data(), MAX_PATH);
    wchar_t* slash = wcsrchr(path.data(), L'\\');
    if (slash != nullptr) { *(slash + 1) = 0; }
    lstrcatW(path.data(), kFileName.data());
    g_log = _wfopen(path.data(), L"w");

    if (console && AllocConsole() != 0) {
        FILE* stream;
        freopen_s(&stream, "CONOUT$", "w", stdout);
        g_console = true;
    }
}

void LogLine(const char* text) {
    constexpr size_t kLongest = 2100;  // the longest that Log makes, and the time
    std::array<char, kLongest> buf;
    SYSTEMTIME time;
    GetLocalTime(&time);
    snprintf(buf.data(), buf.size(), "[%02d:%02d:%02d.%03d] %s", time.wHour, time.wMinute, time.wSecond,
             time.wMilliseconds, text);

    EnterCriticalSection(&g_log_lock);
    if (g_log != nullptr) {
        fputs(buf.data(), g_log);
        fputc('\n', g_log);
        fflush(g_log);
    }
    if (g_console) {
        fputs(buf.data(), stdout);
        fputc('\n', stdout);
    }
    OutputDebugStringA(buf.data());
    LeaveCriticalSection(&g_log_lock);
}

}  // namespace bsr
