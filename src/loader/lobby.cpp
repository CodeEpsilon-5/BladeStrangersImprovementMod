#include "lobby.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "extension_file.h"
#include "extensions.h"
#include "import.h"
#include "loader_version.h"
#include "log.h"

namespace bsr {
namespace {

constexpr int kMostMembers = 250;    // Steam's own limit
constexpr DWORD kUpdateMs = 500;
constexpr int kLobbyEnterSize = 24;  // sizeof(LobbyEnter_t)
constexpr size_t kCallbackSize = 12;

constexpr int kLobbyEnter = 504;  // LobbyEnter_t: also sent to the player who created the lobby

// The flat functions of the game's own steam_api.dll, and the interface versions the game uses.
using Iface = void*;
struct Steam {
    int(__cdecl* user)();
    int(__cdecl* pipe)();
    Iface(__cdecl* client)();
    Iface(__cdecl* get_user)(Iface, int user, int pipe, const char*);
    Iface(__cdecl* get_friends)(Iface, int user, int pipe, const char*);
    Iface(__cdecl* get_matchmaking)(Iface, int user, int pipe, const char*);
    void(__cdecl* register_callback)(void*, int);
    uint64_t(__cdecl* self_id)(Iface);
    const char*(__cdecl* name)(Iface, uint64_t);
    int(__cdecl* members)(Iface, uint64_t lobby);
    uint64_t(__cdecl* member)(Iface, uint64_t lobby, int);
    const char*(__cdecl* get_data)(Iface, uint64_t lobby, uint64_t player, const char* key);
    void(__cdecl* set_data)(Iface, uint64_t lobby, const char* key, const char* value);
    Iface user_iface, friends, matchmaking;
};
Steam g_steam = {};

// Steam's CCallbackBase, as MSVC lays it out (its two Run overloads are in reverse order).
struct Callback {
    const void* const* vtable;
    uint8_t flags;
    int id;
};
static_assert(sizeof(Callback) == kCallbackSize);

std::mutex g_lock;  // callbacks may arrive on another thread
std::vector<uint64_t> g_entered;

void Entered(const void* data) {
    uint64_t lobby;
    memcpy(&lobby, data, sizeof(lobby));
    std::lock_guard hold(g_lock);
    std::erase(g_entered, lobby);
    g_entered.push_back(lobby);
}
// Steam calls these as __thiscall. __fastcall is the same with something unused in edx, the second parameter.
void __fastcall RunCallResult(Callback* /*unused*/, void* /*edx*/, void* data, bool failed, uint64_t /*unused*/) {
    if (!failed) { Entered(data); }
}
void __fastcall Run(Callback* /*unused*/, void* /*edx*/, void* data) { Entered(data); }
auto __fastcall Size(Callback* /*unused*/, void* /*edx*/) -> int { return kLobbyEnterSize; }

const std::array<const void*, 3> kVtable = {reinterpret_cast<const void*>(&RunCallResult),
                                            reinterpret_cast<const void*>(&Run), reinterpret_cast<const void*>(&Size)};
Callback g_callback = {.vtable = kVtable.data(), .flags = 0, .id = kLobbyEnter};

Lobby g_lobby;

enum class Ready : uint8_t { kNo, kYes, kNever };

auto Connect() -> Ready {
    HMODULE dll = GetModuleHandleW(L"steam_api.dll");  // the game loads it when it first needs it
    if (dll == nullptr) { return Ready::kNo; }
    Steam& steam = g_steam;
    bool complete = true;
    auto get = [&](auto& function, const char* name) {
        function = ImportedFunction<std::remove_reference_t<decltype(function)>>(dll, name);
        if (function) { return; }
        Log("lobby: steam_api.dll has no %s", name);
        complete = false;
    };
    get(steam.user, "SteamAPI_GetHSteamUser");
    get(steam.pipe, "SteamAPI_GetHSteamPipe");
    get(steam.client, "SteamClient");
    get(steam.get_user, "SteamAPI_ISteamClient_GetISteamUser");
    get(steam.get_friends, "SteamAPI_ISteamClient_GetISteamFriends");
    get(steam.get_matchmaking, "SteamAPI_ISteamClient_GetISteamMatchmaking");
    get(steam.register_callback, "SteamAPI_RegisterCallback");
    get(steam.self_id, "SteamAPI_ISteamUser_GetSteamID");
    get(steam.name, "SteamAPI_ISteamFriends_GetFriendPersonaName");
    get(steam.members, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
    get(steam.member, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");
    get(steam.get_data, "SteamAPI_ISteamMatchmaking_GetLobbyMemberData");
    get(steam.set_data, "SteamAPI_ISteamMatchmaking_SetLobbyMemberData");
    if (!complete) { return Ready::kNever; }
    int user = steam.user();
    int pipe = steam.pipe();
    if (user == 0 || pipe == 0) {
        return Ready::kNo;  // the game hasn't started Steam yet
    }
    Iface client = steam.client();
    if (client == nullptr) { return Ready::kNo; }
    steam.user_iface = steam.get_user(client, user, pipe, "SteamUser019");
    steam.friends = steam.get_friends(client, user, pipe, "SteamFriends015");
    steam.matchmaking = steam.get_matchmaking(client, user, pipe, "SteamMatchMaking009");
    if (steam.user_iface == nullptr || steam.friends == nullptr || steam.matchmaking == nullptr) {
        Log("lobby: Steam interfaces not available");
        return Ready::kNever;
    }
    steam.register_callback(&g_callback, kLobbyEnter);
    Log("lobby: connected to Steam");
    return Ready::kYes;
}

auto OurEntry() -> ModEntry {
    ModEntry entry;
    entry.version = kLoaderVersion;
    entry.rematch = kRematchProtocol;
    for (const BsimDeclaration& extension : ActiveDeclarations()) {
        if (extension.network_version != 0) {
            entry.extensions.push_back({.id = std::string(extension_file::Text(extension.id)),
                                        .version = std::string(extension_file::Text(extension.version)),
                                        .network_version = extension.network_version,
                                        .working = true,
            });
        }
    }
    return entry;
}

// Writes one of our entries, if Steam doesn't have it like this yet.
void Publish(uint64_t lobby_id, uint64_t self, const char* key, const std::string& text) {
    const Steam& steam = g_steam;
    const char* now = steam.get_data(steam.matchmaking, lobby_id, self, key);
    if (now == nullptr || text != now) {
        steam.set_data(steam.matchmaking, lobby_id, key, text.c_str());
    }
}

// Empty if we aren't in that lobby (any more): Steam doesn't tell us when the game leaves one.
auto Read(uint64_t lobby_id) -> Lobby {
    const Steam& steam = g_steam;
    Lobby lobby;
    uint64_t self = steam.self_id(steam.user_iface);
    const ModEntry ours = OurEntry();
    int count = std::min(steam.members(steam.matchmaking, lobby_id), kMostMembers);
    bool present = false;
    for (int i = 0; i < count; ++i) {
        LobbyPlayer player;
        player.id = steam.member(steam.matchmaking, lobby_id, i);
        if (player.id == 0) { continue; }
        const char* name = steam.name(steam.friends, player.id);
        player.name = name != nullptr ? name : "";
        player.self = player.id == self;
        present |= player.self;
        if (player.self) {
            player.mod = ours;
        } else {
            const char* text = steam.get_data(steam.matchmaking, lobby_id, player.id, kLobbyKey);
            const std::string entry = text != nullptr ? text : "";  // Steam may reuse the memory on the next call
            const char* old_text = steam.get_data(steam.matchmaking, lobby_id, player.id, kOldLobbyKey);
            player.mod = ReadEntries(entry, old_text != nullptr ? old_text : "", ours);
        }
        lobby.players.push_back(std::move(player));
    }
    if (!present) { return {}; }
    lobby.id = lobby_id;
    if (CurrentRollbackState() != RollbackState::kNotYet) {
        Publish(lobby_id, self, kLobbyKey, WriteEntry(ours));
        Publish(lobby_id, self, kOldLobbyKey, WriteOldEntry(ours));
    }
    return lobby;
}

}  // namespace

void LobbyUpdate() {
    static Ready ready = Ready::kNo;
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (now - last < kUpdateMs || ready == Ready::kNever) { return; }
    last = now;
    if (ready == Ready::kNo) { ready = Connect(); }
    if (ready != Ready::kYes) { return; }

    std::vector<uint64_t> entered;
    {
        std::lock_guard hold(g_lock);
        entered = g_entered;
    }
    Lobby found;
    std::vector<uint64_t> gone;
    for (size_t i = entered.size(); (i--) != 0 && found.id == 0;) {  // the newest one we are still in
        found = Read(entered[i]);
        if (found.id == 0) { gone.push_back(entered[i]); }
    }
    if (!gone.empty()) {
        std::lock_guard hold(g_lock);
        for (uint64_t lobby_id : gone) { std::erase(g_entered, lobby_id); }
    }
    if (found.id != g_lobby.id || found.players.size() != g_lobby.players.size()) {
        auto modded = std::count_if(found.players.begin(), found.players.end(), [](auto& player) { return player.HasMod(); });
        if (found.id != 0) {
            Log("lobby: %zu players, %d with the mod", found.players.size(), int(modded));
        } else {
            Log("lobby: left");
        }
    }
    g_lobby = std::move(found);
}

auto CanRollBackWith(const LobbyPlayer& player) -> bool {
    const BsimDeclaration* ours = Rollback();
    const ExtensionEntry* theirs = player.mod.Find(kRollbackId);
    return ours != nullptr && theirs != nullptr && theirs->working && theirs->network_version == ours->network_version;
}

auto InLobby() -> bool {
    const std::scoped_lock hold(g_lock);
    return !g_entered.empty();
}

auto CurrentLobby() -> const Lobby& { return g_lobby; }

}  // namespace bsr
