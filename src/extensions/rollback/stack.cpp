#include "stack.h"

#include <windows.h>

#include <array>
#include <cstdio>

#include "addresses.h"
#include "log.h"
#include "pointer.h"

namespace bsr {

constexpr int kMostFrames = 32;
constexpr uint32_t kFrameSize = 8;  // the caller's ebp and the return address
constexpr size_t kAddressSize = 16;   // as text

void WalkStack(uint32_t ebp, std::array<uint32_t, kCallers>& out) {
    auto* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
    auto top = uint32_t(uintptr_t(tib->StackBase));
    auto low = uint32_t(uintptr_t(&tib));  // anything older than this function is above it
    size_t count = 0;
    for (int steps = 0; steps < kMostFrames && count < kCallers; ++steps) {
        if ((ebp & 3) != 0 || ebp < low || ebp > top - kFrameSize) { break; }
        const auto* frame = AsPointer<const uint32_t*>(ebp);
        uint32_t rva = frame[1] - uint32_t(GameBase());
        if (rva >= addr::kCodeBegin && rva < addr::kCodeEnd) { out[count++] = rva; }
        if (frame[0] <= ebp) { break; }
        ebp = frame[0];
    }
    while (count < kCallers) { out[count++] = 0; }
}

auto StackText(const std::array<uint32_t, kCallers>& callers) -> std::string {
    std::string text;
    std::array<char, kAddressSize> buf;
    for (uint32_t caller : callers) {
        if (caller == 0) { break; }
        snprintf(buf.data(), buf.size(), text.empty() ? "%#x" : " < %#x", caller);
        text += buf.data();
    }
    return text.empty() ? "(no game code on the stack)" : text;
}

}  // namespace bsr
