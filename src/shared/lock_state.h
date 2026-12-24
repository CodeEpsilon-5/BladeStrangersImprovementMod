#pragma once
#include <cstdint>

namespace bsr {

// Tells whether some bytes are a CRITICAL_SECTION, in any state it can be in. Knows nothing about
// Windows or the game, so tests/lock_state_test.cpp can check it.
struct LockFields {
    uintptr_t debug;  // 0 or -1 = none
    int32_t count;    // LockCount
    int32_t recursion;
    uintptr_t owner;  // thread id, 0 = nobody
};

// LockCount is -1 for a free lock everywhere, but the rest differs.
enum class LockStyle : uint8_t {
    // Wine, and Windows before Server 2003 SP1: one more for the owner, each repeat and each waiter.
    kCountsUp,
    // Windows: always negative. Bit 0 = free, bit 1 = no waiter is being woken, and the other bits
    // are the ones' complement of the number of waiters. So a held lock is -2, with a waiter -6.
    kFlags,
};

constexpr uint32_t kMostThreadId = 0xFFFF;
constexpr int32_t kMostLockUses = 1000;  // waiters or repeats; more than that is other data

inline auto LockStyleOf(int32_t count_while_held) -> LockStyle {
    return count_while_held < 0 ? LockStyle::kFlags : LockStyle::kCountsUp;
}

inline auto IsLock(const LockFields& fields, LockStyle style) -> bool {
    const bool free = fields.recursion == 0 && fields.owner == 0;
    if (fields.count == -1) { return free; }
    if (fields.recursion < 0 || fields.recursion > kMostLockUses || (fields.owner & 3) != 0) { return false; }
    if (style == LockStyle::kFlags) {
        if (fields.count >= 0 || fields.count < -4 * (kMostLockUses + 1)) { return false; }
        if ((fields.count & 1) != 0) {
            return free;  // free, but there are waiters
        }
    } else if (fields.count < 0 || fields.count > kMostLockUses || fields.owner > kMostThreadId) {
        return false;
    }
    if (fields.recursion > 0 && fields.owner != 0) { return true; }
    return fields.debug != 0;  // being taken or released right now
}

inline auto IsHeldLock(const LockFields& fields, LockStyle style) -> bool {
    return IsLock(fields, style) && fields.recursion > 0 && fields.owner != 0;
}

}  // namespace bsr
