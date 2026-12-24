#pragma once
#include <array>
#include <cstdint>
#include <string>

namespace bsr {

constexpr size_t kCallers = 6;

// Follows saved ebp links from `ebp` and stores the return addresses (as RVAs, 0 = none).
// Only for the current thread. Functions that don't keep a frame pointer are skipped.
void WalkStack(uint32_t ebp, std::array<uint32_t, kCallers>& out);

auto StackText(const std::array<uint32_t, kCallers>& callers) -> std::string;

}  // namespace bsr
