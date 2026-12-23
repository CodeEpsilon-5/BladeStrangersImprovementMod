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
#include "pointer.h"
#include "rtti.h"
#include "state.h"

namespace bsr {
namespace {

auto IsNetworkClass(const char* class_name) -> bool {
    if (!class_name) return false;
    for (const char* part : {"RSessionManager@@", "matchmaking@rr@@", "RMatchmaker@@", "SessionWorkerThread@@",
                             "SessionGroup@@", "NetPlayStatus@@", "NetPlayManager@@", "RInvitationBox@@"})
        if (std::strstr(class_name, part)) return true;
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
    ForEachMainBlock([&](uintptr_t block, uint32_t size) { blocks[block] = size; });

    const uintptr_t net = *AsPointer<uint32_t*>(Rva(addr::kNetPtr));
    const uintptr_t common = *AsPointer<uint32_t*>(net);  // NetComData2: only the game thread writes it, in ticks
    std::vector<KeptBlock> kept;
    std::set<uintptr_t> seen = {net, common};
    std::vector<std::pair<uintptr_t, int>> todo;  // block, steps from the nearest network object
    auto look = [&](uintptr_t address, int steps) {
        auto block = blocks.upper_bound(address);
        if (block == blocks.begin()) return;
        --block;
        if (address - block->first + 4 > block->second || address % 4) return;
        const char* cls = ClassNameOfVtable(*AsPointer<uint32_t*>(address));
        if (address != block->first) {
            // Small objects like SteamP2PSession share a block with others of their kind.
            if (!IsNetworkClass(cls)) return;
            if (seen.insert(address).second) ++g_classes[cls];
            address = block->first;
            cls = nullptr;
            steps = 0;
        }
        if (seen.count(address)) return;
        if (IsNetworkClass(cls)) steps = 0;
        else if (cls || steps > 2) {  // another part of the game, or too far to be sure
            if (cls) ++g_others[cls];
            return;
        }
        seen.insert(address);
        todo.push_back({address, steps});
        if (cls) ++g_classes[cls];
        else ++g_plain;
    };
    for (auto& [block, size] : blocks)
        if (size >= 4 && IsNetworkClass(ClassNameOfVtable(*AsPointer<uint32_t*>(block)))) look(block, 0);
    look(*AsPointer<uint32_t*>(net + 4), 0);
    // The pool that the connections are made in: new ones may appear in it at any time.
    g_pool_blocks = 0;
    const uintptr_t shared = *AsPointer<uint32_t*>(Rva(addr::kNetSharedPtr));
    if (const uintptr_t pool = shared ? *AsPointer<uint32_t*>(shared + addr::kNetSessionPool) : 0) {
        if (!blocks.count(pool)) kept.push_back({pool, {{pool, addr::kPoolSize}}});
        look(pool, 0);
        for (uintptr_t block = *AsPointer<uint32_t*>(pool + addr::kPoolBlocks); block && g_pool_blocks < 64;
             block = *AsPointer<uint32_t*>(block)) {
            ++g_pool_blocks;
            if (!blocks.count(block)) Log("round: a block of the connection pool isn't known: %#x", unsigned(block));
            look(block, 0);
        }
    }
    while (!todo.empty() && kept.size() < 4096) {
        auto [block, steps] = todo.back();
        todo.pop_back();
        uint32_t size = blocks[block];
        kept.push_back({block, {{block, size}}});
        g_bytes += size;
        for (uint32_t i = 0; i < std::min(size, 0x10000u) / 4; ++i) look(AsPointer<uint32_t*>(block)[i], steps + 1);
    }
    // The buffer that a round is streamed to spectators from, if the game has already made it: too
    // big for the list above.
    if (const uintptr_t stream = *AsPointer<uint32_t*>(Rva(addr::kNetPlayManagerPtr)))
        if (const uintptr_t buffer = *AsPointer<uint32_t*>(stream + addr::kStreamBuffer); buffer && !seen.count(buffer))
            kept.push_back({buffer, {{buffer, addr::kStreamBufferHeader + addr::kStreamInputSize *
                                                  *AsPointer<uint32_t*>(stream + addr::kStreamBufferRoom)}}});
    // The session object itself, except for what a tick changes: a few flags and the devices
    // that the fighters read.
    KeptBlock session = {net, {{net, 0x1A}, {net + 0x1F, 1}, {net + 0x25, 3}, {net + 0x38, addr::kNetDevices - 0x38}}};
    uintptr_t after = net + addr::kNetDevices + 4 * addr::kNetDeviceSize;
    session.parts.push_back({after, uint32_t(net + addr::kNetObjectSize - after)});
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
