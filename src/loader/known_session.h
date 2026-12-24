#pragma once
#include <cstdint>

#include "addresses.h"
#include "pointer.h"

namespace bsr {

// Whether the match or room that a connection event is about is still in NetPlayManager's list.
// The caller holds the locks of the list.
inline auto KnowsSession(uintptr_t manager, uintptr_t event) -> bool {
    const uint64_t wanted = *AsPointer<uint64_t*>(event + addr::kEventSessionId);
    const uint32_t count = *AsPointer<uint32_t*>(manager + addr::kSessionCount);
    for (uint32_t i = 0; i < count; ++i) {
        const uintptr_t entry = AsPointer<uint32_t*>(manager + addr::kSessionList)[i];
        const uintptr_t session = *AsPointer<uint32_t*>(entry + 4);
        if (session != 0 && *AsPointer<uint64_t*>(session + addr::kSessionId) == wanted) { return true; }
    }
    return false;
}

}  // namespace bsr
