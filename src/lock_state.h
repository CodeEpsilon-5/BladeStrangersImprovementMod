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
enum class LockStyle {
    // Wine, and Windows before Server 2003 SP1: one more for the owner, each repeat and each waiter.
    kCountsUp,
    // Windows: always negative. Bit 0 = free, bit 1 = no waiter is being woken, and the other bits
    // are the ones' complement of the number of waiters. So a held lock is -2, with a waiter -6.
    kFlags,
};

constexpr int32_t kMostLockUses = 1000;  // waiters or repeats; more than that is other data

inline LockStyle LockStyleOf(int32_t count_while_held) {
    return count_while_held < 0 ? LockStyle::kFlags : LockStyle::kCountsUp;
}

inline bool IsLock(const LockFields& f, LockStyle style) {
    const bool free = f.recursion == 0 && f.owner == 0;
    if (f.count == -1) return free;
    if (f.recursion < 0 || f.recursion > kMostLockUses || (f.owner & 3)) return false;
    if (style == LockStyle::kFlags) {
        if (f.count >= 0 || f.count < -4 * (kMostLockUses + 1)) return false;
        if (f.count & 1) return free;  // free, but there are waiters
    } else if (f.count < 0 || f.count > kMostLockUses || f.owner > 0xFFFF) {
        return false;
    }
    if (f.recursion > 0 && f.owner != 0) return true;
    return f.debug != 0;  // being taken or released right now
}

inline bool IsHeldLock(const LockFields& f, LockStyle style) {
    return IsLock(f, style) && f.recursion > 0 && f.owner != 0;
}

}  // namespace bsr
