#include "lobby.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "log.h"
#include "online.h"
#include "version.h"

namespace bsr {
namespace {

constexpr char kKey[] = "bsrollback";  // the old name of the mod: older versions look for it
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
static_assert(sizeof(Callback) == 12);

std::mutex g_lock;  // callbacks may arrive on another thread
std::vector<uint64_t> g_entered;

void Entered(const void* data) {
    uint64_t lobby;
    memcpy(&lobby, data, sizeof(lobby));
    std::lock_guard hold(g_lock);
    std::erase(g_entered, lobby);
    g_entered.push_back(lobby);
}
void __thiscall RunCallResult(Callback*, void* data, bool failed, uint64_t) {
    if (!failed) Entered(data);
}
void __thiscall Run(Callback*, void* data) { Entered(data); }
int __thiscall Size(Callback*) { return 24; }  // sizeof(LobbyEnter_t)

const void* const kVtable[] = {reinterpret_cast<const void*>(&RunCallResult), reinterpret_cast<const void*>(&Run),
                               reinterpret_cast<const void*>(&Size)};
Callback g_callback = {kVtable, 0, kLobbyEnter};

Lobby g_lobby;

enum class Ready { kNo, kYes, kNever };

Ready Connect() {
    HMODULE dll = GetModuleHandleW(L"steam_api.dll");  // the game loads it when it first needs it
    if (!dll) return Ready::kNo;
    Steam& s = g_steam;
    bool ok = true;
    auto get = [&](auto& f, const char* name) {
        f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
        if (f) return;
        Log("lobby: steam_api.dll has no %s", name);
        ok = false;
    };
    get(s.user, "SteamAPI_GetHSteamUser");
    get(s.pipe, "SteamAPI_GetHSteamPipe");
    get(s.client, "SteamClient");
    get(s.get_user, "SteamAPI_ISteamClient_GetISteamUser");
    get(s.get_friends, "SteamAPI_ISteamClient_GetISteamFriends");
    get(s.get_matchmaking, "SteamAPI_ISteamClient_GetISteamMatchmaking");
    get(s.register_callback, "SteamAPI_RegisterCallback");
    get(s.self_id, "SteamAPI_ISteamUser_GetSteamID");
    get(s.name, "SteamAPI_ISteamFriends_GetFriendPersonaName");
    get(s.members, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
    get(s.member, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");
    get(s.get_data, "SteamAPI_ISteamMatchmaking_GetLobbyMemberData");
    get(s.set_data, "SteamAPI_ISteamMatchmaking_SetLobbyMemberData");
    if (!ok) return Ready::kNever;
    int user = s.user(), pipe = s.pipe();
    if (!user || !pipe) return Ready::kNo;  // the game hasn't started Steam yet
    Iface client = s.client();
    if (!client) return Ready::kNo;
    s.user_iface = s.get_user(client, user, pipe, "SteamUser019");
    s.friends = s.get_friends(client, user, pipe, "SteamFriends015");
    s.matchmaking = s.get_matchmaking(client, user, pipe, "SteamMatchMaking009");
    if (!s.user_iface || !s.friends || !s.matchmaking) {
        Log("lobby: Steam interfaces not available");
        return Ready::kNever;
    }
    s.register_callback(&g_callback, kLobbyEnter);
    Log("lobby: connected to Steam");
    return Ready::kYes;
}

void ReadModEntry(const char* text, LobbyPlayer& p) {
    if (!text || !*text) return;
    char* end = nullptr;
    long protocol = strtol(text, &end, 10);
    if (protocol <= 0 || protocol > 1000000 || *end != ':') return;
    p.protocol = static_cast<int>(protocol);
    // Another player wrote this: keep it short and plain.
    const char* c = end + 1;
    for (; *c && *c != ':' && p.version.size() < 16; ++c)
        if (*c > 32 && *c < 127) p.version += *c;
    p.rollback = strcmp(c, ":off") != 0;
}

// Empty if we aren't in that lobby (any more): Steam doesn't tell us when the game leaves one.
Lobby Read(uint64_t id) {
    const Steam& s = g_steam;
    Lobby l;
    uint64_t self = s.self_id(s.user_iface);
    int count = std::min(s.members(s.matchmaking, id), 250);
    bool in = false;
    for (int i = 0; i < count; ++i) {
        LobbyPlayer p;
        p.id = s.member(s.matchmaking, id, i);
        if (!p.id) continue;
        const char* name = s.name(s.friends, p.id);
        p.name = name ? name : "";
        p.self = p.id == self;
        in |= p.self;
        ReadModEntry(s.get_data(s.matchmaking, id, p.id, kKey), p);
        l.players.push_back(std::move(p));
    }
    if (!in) return {};
    l.id = id;
    for (LobbyPlayer& p : l.players) {
        if (!p.self) continue;
        const bool rollback = CurrentRollbackStart() != RollbackStart::kFailed;
        if (p.protocol != kProtocol || p.version != kModVersion || p.rollback != rollback) {
            char mine[32];
            snprintf(mine, sizeof(mine), "%d:%s%s", kProtocol, kModVersion, rollback ? "" : ":off");
            s.set_data(s.matchmaking, id, kKey, mine);
        }
        p.protocol = kProtocol;
        p.version = kModVersion;
        p.rollback = rollback;
    }
    return l;
}

}  // namespace

void LobbyUpdate() {
    static Ready ready = Ready::kNo;
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (now - last < 500 || ready == Ready::kNever) return;
    last = now;
    if (ready == Ready::kNo && (ready = Connect()) != Ready::kYes) return;

    std::vector<uint64_t> entered;
    {
        std::lock_guard hold(g_lock);
        entered = g_entered;
    }
    Lobby found;
    std::vector<uint64_t> gone;
    for (size_t i = entered.size(); i-- && !found.id;) {  // the newest one we are still in
        found = Read(entered[i]);
        if (!found.id) gone.push_back(entered[i]);
    }
    if (!gone.empty()) {
        std::lock_guard hold(g_lock);
        for (uint64_t id : gone) std::erase(g_entered, id);
    }
    if (found.id != g_lobby.id || found.players.size() != g_lobby.players.size()) {
        auto modded = std::count_if(found.players.begin(), found.players.end(), [](auto& p) { return p.protocol != 0; });
        if (found.id) Log("lobby: %zu players, %d with the mod", found.players.size(), int(modded));
        else Log("lobby: left");
    }
    g_lobby = std::move(found);
}

const Lobby& CurrentLobby() { return g_lobby; }

}  // namespace bsr
