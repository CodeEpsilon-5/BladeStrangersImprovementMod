#pragma once
#include <windows.h>

#include "lock_state.h"

namespace bsr {

inline auto FieldsOf(const CRITICAL_SECTION& section) -> LockFields {
    return {reinterpret_cast<uintptr_t>(section.DebugInfo), int32_t(section.LockCount), int32_t(section.RecursionCount),
            reinterpret_cast<uintptr_t>(section.OwningThread)};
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
