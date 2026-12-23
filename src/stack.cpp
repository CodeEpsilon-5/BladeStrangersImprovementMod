#include "stack.h"

#include <windows.h>

#include <cstdio>

#include "log.h"

namespace bsr {

void WalkStack(uint32_t ebp, uint32_t (&out)[kCallers]) {
    auto* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
    uint32_t top = uint32_t(uintptr_t(tib->StackBase));
    uint32_t low = uint32_t(uintptr_t(&tib));  // anything older than this function is above it
    int n = 0;
    for (int steps = 0; steps < 32 && n < kCallers; ++steps) {
        if ((ebp & 3) || ebp < low || ebp > top - 8) break;
        auto* frame = reinterpret_cast<const uint32_t*>(ebp);
        uint32_t rva = frame[1] - uint32_t(GameBase());
        if (rva >= 0x1000 && rva < 0x44E000) out[n++] = rva;
        if (frame[0] <= ebp) break;
        ebp = frame[0];
    }
    while (n < kCallers) out[n++] = 0;
}

std::string StackText(const uint32_t (&callers)[kCallers]) {
    std::string s;
    char buf[16];
    for (uint32_t c : callers) {
        if (!c) break;
        snprintf(buf, sizeof(buf), s.empty() ? "%#x" : " < %#x", c);
        s += buf;
    }
    return s.empty() ? "(no game code on the stack)" : s;
}

}  // namespace bsr
