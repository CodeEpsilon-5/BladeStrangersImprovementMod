#pragma once
#include <windows.h>

#include "lock_state.h"

namespace bsr {

inline auto FieldsOf(const CRITICAL_SECTION& section) -> LockFields {
    return {.debug = reinterpret_cast<uintptr_t>(section.DebugInfo),
            .count = int32_t(section.LockCount),
            .recursion = int32_t(section.RecursionCount),
            .owner = reinterpret_cast<uintptr_t>(section.OwningThread)};
}

// How the system we run on counts, found by holding a lock.
inline auto ThisLockStyle() -> LockStyle {
    CRITICAL_SECTION test;
    InitializeCriticalSection(&test);
    EnterCriticalSection(&test);
    const LockStyle style = LockStyleOf(test.LockCount);
    LeaveCriticalSection(&test);
    DeleteCriticalSection(&test);
    return style;
}

}  // namespace bsr
