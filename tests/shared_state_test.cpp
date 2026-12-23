// Two PCs in the same match, with the game and its heaps at different addresses. What the players
// compare must be equal, and must notice every difference that matters. All other memory is noise that
// differs between the two, so hashing anything that isn't shared fails.
//   g++ -m32 -std=c++20 -Isrc/shared -Isrc/extensions/rollback tests/shared_state_test.cpp src/extensions/rollback/shared_state.cpp -o test && ./test
#include "shared_state.h"

#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "addresses.h"
#include "log.h"

static uintptr_t g_base = 0;
uintptr_t bsr::GameBase() { return g_base; }

using namespace bsr;

int g_failed = 0;
#define CHECK(x) \
    if (!(x)) ++g_failed, printf("line %d: %s\n", __LINE__, #x)

struct Pc {
    std::mt19937 noise;
    std::vector<uint32_t> image, mode, app, battle;
    std::vector<std::vector<uint32_t>> objects;
    uint32_t fighter_slots[2];

    std::vector<uint32_t> Noise(size_t bytes) {
        std::vector<uint32_t> v(bytes / 4 + 1);
        for (uint32_t& x : v) x = noise();
        return v;
    }
    static uint32_t At(const std::vector<uint32_t>& v) { return uint32_t(uintptr_t(v.data())); }
    uint8_t* Image(uint32_t rva) { return reinterpret_cast<uint8_t*>(image.data()) + rva; }
    static void Put(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }

    // The slots are used in another order on each PC.
    Pc(uint32_t seed, uint32_t first_slot, uint32_t step) : noise(seed) {
        image = Noise(0x640000);
        mode = Noise(0x200);
        app = Noise(0x1000);
        battle = Noise(addr::kBattlePlayerSize * 2 + 0xA000);
        const uint32_t base = At(image);
        std::mt19937 shared(7);
        Put(Image(addr::kRngB), base + 0x5647F0);  // the vtable, as in the game
        for (uint32_t i = 0; i < 4; ++i) Put(Image(addr::kRngB) + 4 + 4 * i, shared());
        Put(Image(addr::kBattleModePtr), At(mode));
        for (uint32_t i = 0; i < 3; ++i) mode[addr::kBattleRound / 4 + i] = shared();
        Put(Image(addr::kGameAppPtr), At(app));
        app[addr::kAppBattle / 4] = At(battle);
        for (uint32_t i = 0; i < addr::kObjectSlots; ++i) Put(Image(addr::kObjectTable) + 4 * i, 0);
        for (uint32_t i = 0; i < 40; ++i) {
            objects.push_back(Noise(0x2000));
            auto* o = reinterpret_cast<uint8_t*>(objects.back().data());
            Put(o, base + 0x560000 + (i % 5) * 0x40);
            for (uint32_t k = 0; k < 3; ++k) Put(o + addr::kObjectPosition + 4 * k, shared());
            for (uint32_t k = 0; k < 5; ++k) {
                const uint16_t gauge = uint16_t(shared());
                std::memcpy(o + addr::kFighterGauges + 2 * k, &gauge, 2);
            }
            const uint32_t slot = first_slot + i * step;
            Put(Image(addr::kObjectTable) + 4 * slot, At(objects.back()));
            if (i < 2) {
                fighter_slots[i] = slot;
                auto* b = reinterpret_cast<uint8_t*>(battle.data());
                Put(b + addr::kBattlePlayerSize * i + addr::kBattlePlayerFighter, (noise() & 0xFFF) << 12 | (slot + 1));
            }
        }
    }
    struct Seen {
        uint32_t rng, round, objects, id, fight;
        bool operator==(const Seen&) const = default;
    };
    Seen Look() {
        g_base = uintptr_t(image.data());
        const SharedState s = ReadSharedState();
        return {s.rng, s.round, s.objects, RoundId(s, 86), FightChecksum()};
    }
};

int main() {
    Pc a(1, 3, 1), b(2, 900, uint32_t(-7));
    CHECK(a.image.data() != b.image.data());
    const Pc::Seen same = a.Look();
    CHECK(same == b.Look());

    for (uint32_t i = 0; i < 4; ++i) {  // each word of the random numbers
        uint8_t* p = b.Image(addr::kRngB) + 4 + 4 * i;
        *p ^= 1;
        const Pc::Seen seen = b.Look();
        CHECK(seen.rng != same.rng && seen.id != same.id && seen.fight != same.fight);
        *p ^= 1;
    }
    b.mode[addr::kBattleRound / 4 + 2] ^= 1;
    CHECK(b.Look().round != same.round && b.Look().id != same.id && b.Look().fight != same.fight);
    b.mode[addr::kBattleRound / 4 + 2] ^= 1;
    for (uint32_t f = 0; f < 2; ++f) {
        auto* o = reinterpret_cast<uint8_t*>(b.objects[f].data());
        o[addr::kFighterGauges] ^= 1;
        CHECK(b.Look().fight != same.fight);
        o[addr::kFighterGauges] ^= 1;
        o[addr::kObjectPosition] ^= 1;
        CHECK(b.Look().fight != same.fight && b.Look().objects != same.objects);
        o[addr::kObjectPosition] ^= 1;
    }
    CHECK(same == b.Look());
    puts(g_failed ? "FAIL" : "PASS");
    return g_failed != 0;
}
