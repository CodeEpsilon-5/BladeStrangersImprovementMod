// A Steam with one lobby: we, and players with different versions of the mod.
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

#define API extern "C" __declspec(dllexport)
namespace {
struct Player { uint64_t id; const char* name; const char* entry; const char* old_entry; };
constexpr uint64_t kLobby = 77, kSelf = 1;
constexpr Player kPlayers[] = {
    {1, "We", nullptr, nullptr},
    {2, "Same version", "loader=0.5.0 rematch=8 rollback=0.5.0/8", "8:0.5.0"},
    {3, "Other versions, compatible", "loader=0.7.0 rematch=8 rollback=0.6.2/8", "8:0.7.0"},
    {4, "Newer rollback", "loader=0.7.0 rematch=8 rollback=0.9.0/9", "9:0.7.0"},
    {5, "Rollback missing", "loader=0.5.0 rematch=8", "8:0.5.0:off"},
    {6, "Version 0.4.9", "", "8:0.4.9"},
    {7, "Version 0.4.9, failed", "", "8:0.4.9:off"},
    {8, "Without the mod", "", ""},
};
std::map<std::string, std::string> g_ours;
struct Callback { void* const* vtable; } *g_callback = nullptr;
int g_iface;
bool g_left = false;
}  // namespace
API int SteamAPI_GetHSteamUser() { return 1; }
API int SteamAPI_GetHSteamPipe() { return 1; }
API void* SteamClient() { return &g_iface; }
API void* SteamAPI_ISteamClient_GetISteamUser(void*, int, int, const char*) { return &g_iface; }
API void* SteamAPI_ISteamClient_GetISteamFriends(void*, int, int, const char*) { return &g_iface; }
API void* SteamAPI_ISteamClient_GetISteamMatchmaking(void*, int, int, const char*) { return &g_iface; }
API void SteamAPI_RegisterCallback(void* callback, int) { g_callback = static_cast<Callback*>(callback); }
API uint64_t SteamAPI_ISteamUser_GetSteamID(void*) { return kSelf; }
API const char* SteamAPI_ISteamFriends_GetFriendPersonaName(void*, uint64_t id) { return kPlayers[id - 1].name; }
API int SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(void*, uint64_t lobby) { return lobby == kLobby && !g_left ? 8 : 0; }
API uint64_t SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex(void*, uint64_t, int i) { return kPlayers[i].id; }
API const char* SteamAPI_ISteamMatchmaking_GetLobbyMemberData(void*, uint64_t, uint64_t id, const char* key) {
    static char shared[256];  // like Steam's, the next call may overwrite it
    const std::string text = id == kSelf ? g_ours[key] : !strcmp(key, "bsim") ? kPlayers[id - 1].entry : kPlayers[id - 1].old_entry;
    strncpy(shared, text.c_str(), sizeof(shared) - 1);
    return shared;
}
API void SteamAPI_ISteamMatchmaking_SetLobbyMemberData(void*, uint64_t, const char* key, const char* value) { g_ours[key] = value; }
API void TestEnterLobby() {
    uint64_t entered[3] = {kLobby};
    reinterpret_cast<void(__thiscall*)(void*, void*)>(g_callback->vtable[1])(g_callback, entered);
}
API void TestLeaveLobby() { g_left = true; }
API const char* TestOurEntry(const char* key) { return g_ours[key].c_str(); }
