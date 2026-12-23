#pragma once
#include <cstdint>

namespace bsr {

// The only place that turns an address into a pointer. The game's addresses are numbers to us: its
// functions and globals are offsets into game.exe, and its objects are found by reading those.
template <typename Pointer>
auto AsPointer(uintptr_t address) -> Pointer {
    // The one cast that can't be avoided. The owner has allowed this exception, for this line only.
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    return reinterpret_cast<Pointer>(address);
}

}  // namespace bsr
