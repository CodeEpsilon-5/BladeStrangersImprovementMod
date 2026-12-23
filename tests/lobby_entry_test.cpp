// What the players' mods tell each other in the lobby: between new versions, and with 0.4.3 to 0.4.9.
#include "lobby_entry.h"

#include <cstdio>

using namespace bsr;

int g_failed = 0;
#define CHECK(x) \
    do { if (!(x)) { printf("line %d: %s is wrong\n", __LINE__, #x); ++g_failed; } } while (0)

// How 0.4.3 to 0.4.9 read the entry, copied from their src/lobby.cpp.
struct OldPlayer {
    int protocol = 0;
    std::string version;
    bool rollback = true;
};
OldPlayer OldRead(const std::string& entry) {
    OldPlayer player;
    const char* text = entry.c_str();
    char* end = nullptr;
    long protocol = strtol(text, &end, 10);
    if (protocol <= 0 || protocol > 1000000 || *end != ':') return player;
    player.protocol = int(protocol);
    const char* p = end + 1;
    for (; *p && *p != ':' && player.version.size() < 16; ++p)
        if (*p > 32 && *p < 127) player.version += *p;
    player.rollback = std::string(p) != ":off";
    return player;
}

ModEntry Mod(const char* loader, int rematch, const char* rollback, int network, bool working = true) {
    ModEntry entry{loader, rematch, {}};
    if (rollback) entry.extensions.push_back({"rollback", rollback, network, working});
    return entry;
}

int main() {
    const ModEntry ours = Mod("0.5.0", 8, "0.5.1", 8);
    CHECK(WriteEntry(ours) == "loader=0.5.0 rematch=8 rollback=0.5.1/8");

    // New with new: everything arrives.
    for (const ModEntry& theirs : {ours, Mod("0.6.0", 9, "0.7.0", 10), Mod("0.5.0", 8, nullptr, 0), Mod("0.5.0", 8, "0.5.0", 8, false)}) {
        const ModEntry read = ReadEntries(WriteEntry(theirs), WriteOldEntry(theirs), ours);
        CHECK(WriteEntry(read) == WriteEntry(theirs));
    }

    // What old versions see of us: their number is 8.
    OldPlayer seen = OldRead(WriteOldEntry(ours));
    CHECK(seen.protocol == 8 && seen.version == "0.5.0" && seen.rollback);
    seen = OldRead(WriteOldEntry(Mod("0.5.0", 8, nullptr, 0)));  // DLL missing: rematches still work
    CHECK(seen.protocol == 8 && !seen.rollback);
    seen = OldRead(WriteOldEntry(Mod("0.6.0", 8, "0.6.0", 9)));  // incompatible rollback: neither, on both sides
    CHECK(seen.protocol == 9 && seen.rollback);
    CHECK(ReadEntries("", "8:0.4.9", Mod("0.6.0", 8, "0.6.0", 9)).rematch != 8);

    // What we see of old versions.
    ModEntry old = ReadEntries("", "8:0.4.9", ours);
    CHECK(old.version == "0.4.9" && old.rematch == 8 && old.Find("rollback")->network_version == 8 && old.Find("rollback")->working);
    old = ReadEntries("", "8:0.4.9:off", ours);
    CHECK(old.rematch == 8 && !old.Find("rollback")->working);
    old = ReadEntries("", "7:0.4.1", ours);
    CHECK(old.version == "0.4.1" && old.rematch == 0 && old.Find("rollback")->network_version == 7);

    // Nobody, and nonsense from other players.
    CHECK(ReadEntries("", "", ours).version.empty());
    for (const char* text : {"8", ":", "x:1", "-1:1", "99999999999:1", "8:", "8::off"}) CHECK(ReadEntries("", text, ours).version.empty());
    CHECK(ReadEntries("= == loader rollback=/ rollback=1/0 a=b/c rollback=1/-3", "", ours).version.empty());
    CHECK(ReadEntries("loader=" + std::string(500, 'x'), "", ours).version.size() == 16);
    std::string many = "loader=1";
    for (int i = 0; i < 1000; ++i) many += " e" + std::to_string(i) + "=1/1";
    CHECK(ReadEntries(many, "", ours).extensions.size() == 16);
    CHECK(ReadEntries("loader=\x01\xff%n1", "", ours).version == "%n1");

    puts(g_failed ? "FAILED" : "PASS");
    return g_failed != 0;
}
