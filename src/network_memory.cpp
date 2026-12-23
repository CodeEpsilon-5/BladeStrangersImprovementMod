#include "network_memory.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "addresses.h"
#include "log.h"
#include "rtti.h"
#include "state.h"

namespace bsr {
namespace {

bool IsNetworkClass(const char* c) {
    if (!c) return false;
    for (const char* part : {"RSessionManager@@", "matchmaking@rr@@", "RMatchmaker@@", "SessionWorkerThread@@",
                             "SessionGroup@@", "NetPlayStatus@@", "NetPlayManager@@", "RInvitationBox@@"})
        if (std::strstr(c, part)) return true;
    return false;
}

std::map<std::string, int> g_classes;
std::map<std::string, int> g_others;  // not network, but reached from there: these do go back
size_t g_plain = 0, g_bytes = 0, g_pool_blocks = 0;

}  // namespace

void NetworkMemoryProtect() {
    g_classes.clear();
    g_others.clear();
    g_plain = g_bytes = 0;
    std::map<uintptr_t, uint32_t> blocks;
    ForEachMainBlock([&](uintptr_t a, uint32_t size) { blocks[a] = size; });

    const uintptr_t n = *reinterpret_cast<uint32_t*>(Rva(addr::kNetPtr));
    const uintptr_t common = *reinterpret_cast<uint32_t*>(n);  // NetComData2: only the game thread writes it, in ticks
    std::vector<KeptBlock> kept;
    std::set<uintptr_t> seen = {n, common};
    std::vector<std::pair<uintptr_t, int>> todo;  // block, steps from the nearest network object
    auto look = [&](uintptr_t a, int steps) {
        auto it = blocks.upper_bound(a);
        if (it == blocks.begin()) return;
        --it;
        if (a - it->first + 4 > it->second || a % 4) return;
        const char* cls = ClassNameOfVtable(*reinterpret_cast<uint32_t*>(a));
        if (a != it->first) {
            // Small objects like SteamP2PSession share a block with others of their kind.
            if (!IsNetworkClass(cls)) return;
            if (seen.insert(a).second) ++g_classes[cls];
            a = it->first;
            cls = nullptr;
            steps = 0;
        }
        if (seen.count(a)) return;
        if (IsNetworkClass(cls)) steps = 0;
        else if (cls || steps > 2) {  // another part of the game, or too far to be sure
            if (cls) ++g_others[cls];
            return;
        }
        seen.insert(a);
        todo.push_back({a, steps});
        if (cls) ++g_classes[cls];
        else ++g_plain;
    };
    for (auto& [a, size] : blocks)
        if (size >= 4 && IsNetworkClass(ClassNameOfVtable(*reinterpret_cast<uint32_t*>(a)))) look(a, 0);
    look(*reinterpret_cast<uint32_t*>(n + 4), 0);
    // The pool that the connections are made in: new ones may appear in it at any time.
    g_pool_blocks = 0;
    const uintptr_t shared = *reinterpret_cast<uint32_t*>(Rva(addr::kNetSharedPtr));
    if (const uintptr_t pool = shared ? *reinterpret_cast<uint32_t*>(shared + addr::kNetSessionPool) : 0) {
        if (!blocks.count(pool)) kept.push_back({pool, {{pool, addr::kPoolSize}}});
        look(pool, 0);
        for (uintptr_t a = *reinterpret_cast<uint32_t*>(pool + addr::kPoolBlocks); a && g_pool_blocks < 64;
             a = *reinterpret_cast<uint32_t*>(a)) {
            ++g_pool_blocks;
            if (!blocks.count(a)) Log("round: a block of the connection pool isn't known: %#x", unsigned(a));
            look(a, 0);
        }
    }
    while (!todo.empty() && kept.size() < 4096) {
        auto [a, steps] = todo.back();
        todo.pop_back();
        uint32_t size = blocks[a];
        kept.push_back({a, {{a, size}}});
        g_bytes += size;
        for (uint32_t i = 0; i < std::min(size, 0x10000u) / 4; ++i) look(reinterpret_cast<uint32_t*>(a)[i], steps + 1);
    }
    // The buffer that a round is streamed to spectators from, if the game has already made it: too
    // big for the list above.
    if (const uintptr_t stream = *reinterpret_cast<uint32_t*>(Rva(addr::kNetPlayManagerPtr)))
        if (const uintptr_t buffer = *reinterpret_cast<uint32_t*>(stream + addr::kStreamBuffer); buffer && !seen.count(buffer))
            kept.push_back({buffer, {{buffer, addr::kStreamBufferHeader + addr::kStreamInputSize *
                                                  *reinterpret_cast<uint32_t*>(stream + addr::kStreamBufferRoom)}}});
    // The session object itself, except for what a tick changes: a few flags and the devices
    // that the fighters read.
    KeptBlock session = {n, {{n, 0x1A}, {n + 0x1F, 1}, {n + 0x25, 3}, {n + 0x38, addr::kNetDevices - 0x38}}};
    uintptr_t after = n + addr::kNetDevices + 4 * addr::kNetDeviceSize;
    session.parts.push_back({after, uint32_t(n + addr::kNetObjectSize - after)});
    kept.push_back(session);
    KeepBlocksLive(kept);
}

void NetworkMemoryRelease() { KeepBlocksLive({}); }

void NetworkMemoryLog() {
    auto text = [](const std::map<std::string, int>& classes) {
        std::string list;
        for (auto& [name, count] : classes) list += " " + name.substr(4) + "x" + std::to_string(count);
        return list;
    };
    std::string list = text(g_classes), others = text(g_others);
    Log("round:   network memory left alone: %zu KB in %zu plain blocks (%zu of the connection pool) and:%.900s",
        g_bytes / 1024, g_plain, g_pool_blocks, list.c_str());
    Log("round:   reached from there but not left alone:%.900s", others.c_str());
    LogOtherThreads();
}

}  // namespace bsr
