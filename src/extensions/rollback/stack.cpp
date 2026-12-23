#include "stack.h"

#include <windows.h>

#include <cstdio>

#include "log.h"
#include "pointer.h"

namespace bsr {

void WalkStack(uint32_t ebp, uint32_t (&out)[kCallers]) {
    auto* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
    uint32_t top = uint32_t(uintptr_t(tib->StackBase));
    uint32_t low = uint32_t(uintptr_t(&tib));  // anything older than this function is above it
    int count = 0;
    for (int steps = 0; steps < 32 && count < kCallers; ++steps) {
        if ((ebp & 3) || ebp < low || ebp > top - 8) break;
        auto* frame = AsPointer<const uint32_t*>(ebp);
        uint32_t rva = frame[1] - uint32_t(GameBase());
        if (rva >= 0x1000 && rva < 0x44E000) out[count++] = rva;
        if (frame[0] <= ebp) break;
        ebp = frame[0];
    }
    while (count < kCallers) out[count++] = 0;
}

auto StackText(const uint32_t (&callers)[kCallers]) -> std::string {
    std::string text;
    char buf[16];
    for (uint32_t caller : callers) {
        if (!caller) break;
        snprintf(buf, sizeof(buf), text.empty() ? "%#x" : " < %#x", caller);
        text += buf;
    }
    return text.empty() ? "(no game code on the stack)" : text;
}

}  // namespace bsr
