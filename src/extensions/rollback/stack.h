#pragma once
#include <cstdint>
#include <string>

namespace bsr {

constexpr int kCallers = 6;

// Follows saved ebp links from `ebp` and stores the return addresses (as RVAs, 0 = none).
// Only for the current thread. Functions that don't keep a frame pointer are skipped.
void WalkStack(uint32_t ebp, uint32_t (&out)[kCallers]);

auto StackText(const uint32_t (&callers)[kCallers]) -> std::string;

}  // namespace bsr
