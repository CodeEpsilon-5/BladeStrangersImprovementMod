// What a load leaves alone during an online round. The game's thread for received packets takes a reference to
// NetComData2 and gives it back. A load in between must not turn the count back, or the object is deleted while
// the room still uses it (a crash after a match in 0.5.0). Its other fields belong to the ticks and must go back.
//   g++ -m32 -std=c++20 -Isrc/shared -Isrc/extensions/rollback tests/network_memory_test.cpp src/extensions/rollback/network_memory.cpp -o test && ./test
#include "network_memory.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

#include "addresses.h"
#include "log.h"
#include "rtti.h"
#include "state.h"

namespace {

int g_failed = 0;
#define CHECK(x) \
    if (!(x)) ++g_failed, printf("line %d: %s\n", __LINE__, #x)

std::vector<uint32_t> g_image(0x620000 / 4);
std::map<uintptr_t, uint32_t> g_blocks;
std::vector<bsr::KeptBlock> g_kept;

uintptr_t Address(const std::vector<uint32_t>& memory) { return reinterpret_cast<uintptr_t>(memory.data()); }

// A save and a load of one block, the way state.cpp does it: everything except for what is kept.
std::vector<uint32_t> Save(const std::vector<uint32_t>& block) { return block; }
void Load(std::vector<uint32_t>& block, const std::vector<uint32_t>& saved) {
    for (size_t i = 0; i < block.size(); ++i) {
        const uintptr_t address = Address(block) + i * 4;
        bool kept = false;
        for (const auto& entry : g_kept) {
            for (const auto& part : entry.parts) { kept |= address >= part.addr && address < part.addr + part.size; }
        }
        if (!kept) { block[i] = saved[i]; }
    }
}

}  // namespace

// What network_memory.cpp needs from the rest of the mod.
namespace bsr {
uintptr_t GameBase() { return Address(g_image); }
void Log(const char*, ...) {}
auto ClassNameOfVtable(uintptr_t) -> const char* { return nullptr; }
void ForEachMainBlock(const std::function<void(uintptr_t, uint32_t)>& visit) {
    for (const auto& [block, size] : g_blocks) { visit(block, size); }
}
void KeepBlocksLive(const std::vector<KeptBlock>& blocks) { g_kept = blocks; }
void LogOtherThreads() {}
}  // namespace bsr

int main() {
    using namespace bsr;
    constexpr size_t kCount = 1, kState = addr::kNetState / 4, kRequest = addr::kNetRequest / 4;
    std::vector<uint32_t> net(addr::kNetObjectSize / 4), common(0xA8 / 4), status(0x5B8 / 4);
    for (const auto* block : {&net, &common, &status}) { g_blocks[Address(*block)] = uint32_t(block->size() * 4); }
    net[0] = uint32_t(Address(common));
    net[1] = uint32_t(Address(status));
    g_image[addr::kNetPtr / 4] = uint32_t(Address(net));

    common[kCount] = status[kCount] = 2;  // the match and the room's entry
    common[kState] = 35;
    NetworkMemoryProtect();

    // A packet arrives, and a load happens before the thread is done with it.
    const auto saved = Save(common), saved_status = Save(status);
    ++common[kCount];
    ++status[kCount];
    common[kState] = 36;
    common[kRequest] = 0x11;  // a tick that is taken back had ended the round
    Load(common, saved);
    Load(status, saved_status);
    --common[kCount];
    --status[kCount];
    CHECK(common[kCount] == 2);
    CHECK(status[kCount] == 2);
    CHECK(common[kState] == 35);
    CHECK(common[kRequest] == 0);

    // The other way around: saved while the thread had a reference.
    ++common[kCount];
    const auto saved_during = Save(common);
    --common[kCount];
    Load(common, saved_during);
    CHECK(common[kCount] == 2);

    NetworkMemoryRelease();
    CHECK(g_kept.empty());

    // No match any more.
    net[0] = net[1] = 0;
    NetworkMemoryProtect();
    for (const auto& entry : g_kept) { CHECK(entry.block != 0); }

    if (g_failed == 0) { puts("ok"); }
    return g_failed != 0;
}
