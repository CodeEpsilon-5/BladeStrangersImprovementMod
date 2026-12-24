#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "lobby_entry.h"

namespace bsr {

// Who in the Steam lobby has this mod. Every copy of the mod writes what it has (lobby_entry.h) into its
// player's own lobby member data, which Steam shares with everyone in the lobby. Players
// without the mod simply have no such entry. Uses the Steam API only, no game addresses.
struct LobbyPlayer {
    uint64_t id = 0;
    std::string name;
    bool self = false;
    ModEntry mod;
    [[nodiscard]] auto HasMod() const -> bool { return !mod.version.empty(); }
};
struct Lobby {
    uint64_t id = 0;  // 0 = not in a lobby
    std::vector<LobbyPlayer> players;
};

// Whether rollback works on both PCs, with the same network version.
auto CanRollBackWith(const LobbyPlayer& player) -> bool;

// Call once per drawn frame, on the game thread. Does real work twice a second.
void LobbyUpdate();
// Whether we are in a lobby. True at once when Steam says so, and false up to half a second after we left.
// Any thread.
auto InLobby() -> bool;
// As of the last LobbyUpdate. Same thread only.
auto CurrentLobby() -> const Lobby&;

}  // namespace bsr
