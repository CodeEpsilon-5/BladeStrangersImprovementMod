#include "log.h"

#include <windows.h>

#include <array>
#include <cstdarg>
#include <cstdio>

namespace bsr {

constexpr size_t kLongestLine = 2048;

auto GameBase() -> uintptr_t {
    static auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    return base;
}

void Log(const char* fmt, ...) {
    std::array<char, kLongestLine> buf;
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf.data(), buf.size(), fmt, args);
    va_end(args);
    LogLine(buf.data());
}

}  // namespace bsr
