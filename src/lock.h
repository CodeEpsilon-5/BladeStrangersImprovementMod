#pragma once
#include <windows.h>

#include "lock_state.h"

namespace bsr {

inline LockFields FieldsOf(const CRITICAL_SECTION& c) {
    return {reinterpret_cast<uintptr_t>(c.DebugInfo), int32_t(c.LockCount), int32_t(c.RecursionCount),
            reinterpret_cast<uintptr_t>(c.OwningThread)};
}

// How the system we run on counts, found by holding a lock.
inline LockStyle ThisLockStyle() {
    CRITICAL_SECTION test;
    InitializeCriticalSection(&test);
    EnterCriticalSection(&test);
    const LockStyle style = LockStyleOf(test.LockCount);
    LeaveCriticalSection(&test);
    DeleteCriticalSection(&test);
    return style;
}

}  // namespace bsr
