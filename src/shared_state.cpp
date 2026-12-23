#include "shared_state.h"

#include <cstddef>

#include "addresses.h"
#include "log.h"

namespace bsr {
namespace {

constexpr uint32_t kStart = 2166136261u;

uint32_t Read32(uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); }

uint32_t Hash(uint32_t h, const void* data, size_t bytes) {
    auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}
uint32_t HashAt(uint32_t h, uintptr_t a, size_t bytes) { return Hash(h, reinterpret_cast<const void*>(a), bytes); }

// The fight's random numbers, without the generator's vtable.
uint32_t HashRng(uint32_t h) { return HashAt(h, Rva(addr::kRngB) + addr::kRngState, addr::kRngStateSize); }

uint32_t HashRound(uint32_t h) {
    const uint32_t mode = Read32(Rva(addr::kBattleModePtr));
    return mode ? HashAt(h, uintptr_t(mode) + addr::kBattleRound, 12) : h;
}

}  // namespace

SharedState ReadSharedState() {
    SharedState s = {HashRng(kStart), HashRound(kStart), kStart};
    auto* table = reinterpret_cast<const uint32_t*>(Rva(addr::kObjectTable));
    for (uint32_t i = 0; i < addr::kObjectSlots; ++i) {
        if (!table[i]) continue;
        // Not its slot or handle: they depend on what this copy of the game has shown before, for
        // example someone else's match. So the order can't matter either.
        const uint32_t cls = ToRva(Read32(table[i]));
        s.objects += HashAt(Hash(kStart, &cls, 4), uintptr_t(table[i]) + addr::kObjectPosition, 12);
    }
    return s;
}

uint32_t RoundId(const SharedState& state, uint32_t tick) {
    return Hash(Hash(state.rng, &state.round, 4), &tick, 4);
}

uint32_t FightChecksum() {
    uint32_t h = HashRound(HashRng(kStart));
    const uint32_t app = Read32(Rva(addr::kGameAppPtr)), battle = app ? Read32(app + addr::kAppBattle) : 0;
    for (uint32_t p = 0; battle && p < 2; ++p) {
        const uint32_t slot = Read32(battle + addr::kBattlePlayerSize * p + addr::kBattlePlayerFighter) & 0xFFF;
        if (!slot || slot > addr::kObjectSlots) continue;
        const uintptr_t fighter = Read32(Rva(addr::kObjectTable) + 4 * (slot - 1));
        if (!fighter) continue;
        h = HashAt(h, fighter + addr::kObjectPosition, 12);
        h = HashAt(h, fighter + addr::kFighterGauges, 10);
    }
    return h;
}

}  // namespace bsr
