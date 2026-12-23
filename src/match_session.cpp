#include "match_session.h"

#include <windows.h>

#include "addresses.h"
#include "log.h"

namespace bsr {
namespace {

template <class T>
T& At(uintptr_t a) { return *reinterpret_cast<T*>(a); }

}  // namespace

std::optional<MatchSession> CurrentMatchSession() {
    const uintptr_t n = At<uint32_t>(Rva(addr::kNetPtr));
    if (!n || !At<uint8_t>(n + addr::kNetSession)) return {};
    const uintptr_t session = At<uint32_t>(n + 4);
    if (!session) return {};
    MatchSession m;
    m.self = At<uint64_t>(session + addr::kSessionSelf);
    // The network thread changes the list when someone leaves.
    auto* lock = &At<CRITICAL_SECTION>(session + addr::kSessionLock);
    EnterCriticalSection(lock);
    for (uint32_t i = 0; i < addr::kMemberCount; ++i) {
        const uintptr_t member = session + addr::kSessionMembers + addr::kMemberSize * i;
        const uint64_t id = At<uint64_t>(member);
        if (!id || id == At<uint64_t>(Rva(addr::kNoSteamId)) || At<uint32_t>(member + addr::kMemberFlags) & addr::kMemberGone)
            continue;
        const uint8_t player = At<uint8_t>(member + addr::kMemberPlayer), role = At<uint8_t>(member + addr::kMemberRole) & 3;
        if (role == addr::kRoleSpectator) ++m.spectators;
        if (role != addr::kRoleFighter || player > 1) continue;
        m.fighters[player] = id;
        if (id == m.self) m.local_player = player;
    }
    LeaveCriticalSection(lock);
    return m;
}

}  // namespace bsr
