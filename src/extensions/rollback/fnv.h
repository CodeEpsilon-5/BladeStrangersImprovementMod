#pragma once
#include <cstdint>

namespace bsr {

// The FNV-1a hash: start with kFnvStart, and for each value hash = (hash ^ value) * kFnvPrime.
constexpr uint32_t kFnvStart = 2166136261U, kFnvPrime = 16777619U;

}  // namespace bsr
