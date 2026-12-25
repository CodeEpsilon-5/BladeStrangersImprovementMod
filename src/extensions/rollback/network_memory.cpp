#include "network_memory.h"

#include <algorithm>
#include <array>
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
#include "units.h"

namespace bsr {
namespace {

constexpr size_t kMostPoolBlocks = 64, kMostKept = 4096;
constexpr uint32_t kMostScanned = 0x10000;  // bytes of one block

// From `begin` up to but not including `end`.
struct FieldRange {
    uint32_t begin, end;
};
// The start of the session object, except for a few flags that a tick changes.
constexpr auto kSessionFields = std::to_array<FieldRange>({{.begin = 0, .end = 0x1A},
                                                           {.begin = 0x1F, .end = 0x20},
                                                           {.begin = 0x25, .end = 0x28},
                                                           {.begin = 0x38, .end = addr::kNetDevices}});

auto IsNetworkClass(const char* class_name) -> bool {
    if (class_name == nullptr) { return false; }
    constexpr std::array<const char*, 8> kParts = {"RSessionManager@@",     "matchmaking@rr@@", "RMatchmaker@@",
                                                   "SessionWorkerThread@@", "SessionGroup@@",   "NetPlayStatus@@",
                                                   "NetPlayManager@@",      "RInvitationBox@@"};
    return std::ranges::any_of(kParts, [&](const char* part) { return std::strstr(class_name, part) != nullptr; });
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
    const uintptr_t common = *AsPointer<uint32_t*>(net);  // NetComData2: ticks write its fields, so they go back
    std::vector<KeptBlock> kept;
    std::set<uintptr_t> seen = {net, common};
    std::vector<std::pair<uintptr_t, int>> todo;  // block, steps from the nearest network object
    auto look = [&](uintptr_t address, int steps) {
        auto block = blocks.upper_bound(address);
        if (block == blocks.begin()) { return; }
        --block;
        if (address - block->first + 4 > block->second || address % 4) { return; }
        const char* cls = ClassNameOfVtable(*AsPointer<uint32_t*>(address));
        if (address != block->first) {
            // Small objects like SteamP2PSession share a block with others of their kind.
            if (!IsNetworkClass(cls)) { return; }
            if (seen.insert(address).second) { ++g_classes[cls]; }
            address = block->first;
            cls = nullptr;
            steps = 0;
        }
        if (seen.contains(address)) { return; }
        if (IsNetworkClass(cls)) {
            steps = 0;
        } else if (cls || steps > 2) {  // another part of the game, or too far to be sure
            if (cls) { ++g_others[cls]; }
            return;
        }
        seen.insert(address);
        todo.emplace_back(address, steps);
        if (cls) {
            ++g_classes[cls];
        } else {
            ++g_plain;
        }
    };
    for (auto& [block, size] : blocks) {
        if (size >= 4 && IsNetworkClass(ClassNameOfVtable(*AsPointer<uint32_t*>(block)))) { look(block, 0); }
    }
    look(*AsPointer<uint32_t*>(net + 4), 0);
    // The pool that the connections are made in: new ones may appear in it at any time.
    g_pool_blocks = 0;
    const uintptr_t shared = *AsPointer<uint32_t*>(Rva(addr::kNetSharedPtr));
    if (const uintptr_t pool = shared != 0 ? *AsPointer<uint32_t*>(shared + addr::kNetSessionPool) : 0) {
        if (!blocks.contains(pool)) { kept.push_back({pool, {{.addr = pool, .size = addr::kPoolSize}}}); }
        look(pool, 0);
        for (uintptr_t block = *AsPointer<uint32_t*>(pool + addr::kPoolBlocks);
             block != 0 && g_pool_blocks < kMostPoolBlocks; block = *AsPointer<uint32_t*>(block)) {
            ++g_pool_blocks;
            if (!blocks.contains(block)) {
                Log("round: a block of the connection pool isn't known: %#x", unsigned(block));
            }
            look(block, 0);
        }
    }
    while (!todo.empty() && kept.size() < kMostKept) {
        auto [block, steps] = todo.back();
        todo.pop_back();
        uint32_t size = blocks[block];
        kept.push_back({block, {{.addr = block, .size = size}}});
        g_bytes += size;
        for (uint32_t i = 0; i < std::min(size, kMostScanned) / 4; ++i) {
            look(AsPointer<uint32_t*>(block)[i], steps + 1);
        }
    }
    // The buffer that a round is streamed to spectators from, if the game has already made it: too
    // big for the list above.
    if (const uintptr_t stream = *AsPointer<uint32_t*>(Rva(addr::kNetPlayManagerPtr))) {
        if (const uintptr_t buffer = *AsPointer<uint32_t*>(stream + addr::kStreamBuffer);
            buffer != 0 && !seen.contains(buffer)) {
            kept.push_back(
                {buffer,
                 {{.addr = buffer,
                   .size = addr::kStreamBufferHeader +
                           (addr::kStreamInputSize * *AsPointer<uint32_t*>(stream + addr::kStreamBufferRoom))}}});
        }
    }
    // Of NetComData2, only the reference count. The thread that receives packets holds a reference during each one,
    // so a load in between would leave the count one too low. The object would then be deleted after the match,
    // while the room screen still needs it.
    if (common != 0) {
        kept.push_back({.block = common, .parts = {{.addr = common, .size = addr::kObjectHeaderSize}}});
    }
    // The session object itself, except for what a tick changes: a few flags and the devices
    // that the fighters read.
    KeptBlock session = {.block = net, .parts = {}};
    for (const auto& [begin, end] : kSessionFields) { session.parts.push_back({net + begin, end - begin}); }
    uintptr_t after = net + addr::kNetDevices + (4 * addr::kNetDeviceSize);
    session.parts.push_back({after, uint32_t(net + addr::kNetObjectSize - after)});
    kept.push_back(session);
    KeepBlocksLive(kept);
}

void NetworkMemoryRelease() { KeepBlocksLive({}); }

void NetworkMemoryLog() {
    auto text = [](const std::map<std::string, int>& classes) {
        std::string list;
        for (const auto& [name, count] : classes) { list += " " + name.substr(4) + "x" + std::to_string(count); }
        return list;
    };
    std::string list = text(g_classes);
    std::string others = text(g_others);
    Log("round:   network memory left alone: %zu KB in %zu plain blocks (%zu of the connection pool) and:%.900s",
        g_bytes / kKilobyte, g_plain, g_pool_blocks, list.c_str());
    Log("round:   reached from there but not left alone:%.900s", others.c_str());
    LogOtherThreads();
}

}  // namespace bsr
