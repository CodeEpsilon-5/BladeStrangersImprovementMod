#include "match_session.h"

#include <windows.h>

#include "addresses.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

template <class T>
auto At(uintptr_t address) -> T& { return *AsPointer<T*>(address); }

}  // namespace

auto OnlineSession() -> bool {
    const uintptr_t net = At<uint32_t>(Rva(addr::kNetPtr));
    return net != 0 && At<uint8_t>(net + addr::kNetSession) != 0;
}

auto CurrentMatchSession() -> std::optional<MatchSession> {
    const uintptr_t net = At<uint32_t>(Rva(addr::kNetPtr));
    if (net == 0 || At<uint8_t>(net + addr::kNetSession) == 0) { return {}; }
    const uintptr_t session = At<uint32_t>(net + 4);
    if (session == 0) { return {}; }
    MatchSession match;
    match.self = At<uint64_t>(session + addr::kSessionSelf);
    // The network thread changes the list when someone leaves.
    auto* lock = &At<CRITICAL_SECTION>(session + addr::kSessionLock);
    EnterCriticalSection(lock);
    for (uint32_t i = 0; i < addr::kMemberCount; ++i) {
        const uintptr_t member = session + addr::kSessionMembers + (addr::kMemberSize * i);
        const uint64_t steam_id = At<uint64_t>(member);
        if (steam_id == 0 || steam_id == At<uint64_t>(Rva(addr::kNoSteamId)) ||
            (At<uint32_t>(member + addr::kMemberFlags) & addr::kMemberGone) != 0) {
            continue;
        }
        const uint8_t player = At<uint8_t>(member + addr::kMemberPlayer);
        const uint8_t role = At<uint8_t>(member + addr::kMemberRole) & 3;
        if (role == addr::kRoleSpectator) { ++match.spectators; }
        if (role != addr::kRoleFighter || player > 1) { continue; }
        match.fighters[player] = steam_id;
        if (steam_id == match.self) { match.local_player = player; }
    }
    LeaveCriticalSection(lock);
    return match;
}

}  // namespace bsr
