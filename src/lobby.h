#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace bsr {

// Who in the Steam lobby has this mod. Every copy of the mod puts "protocol:version" into its
// player's own lobby member data, which Steam shares with everyone in the lobby. Players
// without the mod simply have no such entry. Uses the Steam API only, no game addresses.
struct LobbyPlayer {
    uint64_t id = 0;
    std::string name;
    bool self = false;
    int protocol = 0;     // 0 = doesn't have the mod
    std::string version;  // of the mod
};
struct Lobby {
    uint64_t id = 0;  // 0 = not in a lobby
    std::vector<LobbyPlayer> players;
};

// Call once per drawn frame, on the game thread. Does real work twice a second.
void LobbyUpdate();
// As of the last LobbyUpdate. Same thread only.
const Lobby& CurrentLobby();

}  // namespace bsr
