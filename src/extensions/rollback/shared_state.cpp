#include "shared_state.h"

#include <cstddef>

#include "addresses.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr uint32_t kStart = 2166136261u;

auto Read32(uintptr_t address) -> uint32_t { return *AsPointer<const uint32_t*>(address); }

auto Hash(uint32_t hash, const void* data, size_t bytes) -> uint32_t {
    auto* input = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; ++i) hash = (hash ^ input[i]) * 16777619u;
    return hash;
}
auto HashAt(uint32_t hash, uintptr_t address, size_t bytes) -> uint32_t {
    return Hash(hash, AsPointer<const void*>(address), bytes);
}

// The fight's random numbers, without the generator's vtable.
auto HashRng(uint32_t hash) -> uint32_t {
    return HashAt(hash, Rva(addr::kRngB) + addr::kRngState, addr::kRngStateSize);
}

auto HashRound(uint32_t hash) -> uint32_t {
    const uint32_t mode = Read32(Rva(addr::kBattleModePtr));
    return mode ? HashAt(hash, uintptr_t(mode) + addr::kBattleRound, 12) : hash;
}

}  // namespace

auto ReadSharedState() -> SharedState {
    SharedState state = {HashRng(kStart), HashRound(kStart), kStart};
    auto* table = AsPointer<const uint32_t*>(Rva(addr::kObjectTable));
    for (uint32_t i = 0; i < addr::kObjectSlots; ++i) {
        if (!table[i]) continue;
        // Not its slot or handle: they depend on what this copy of the game has shown before, for
        // example someone else's match. So the order can't matter either.
        const uint32_t cls = ToRva(Read32(table[i]));
        state.objects += HashAt(Hash(kStart, &cls, 4), uintptr_t(table[i]) + addr::kObjectPosition, 12);
    }
    return state;
}

auto RoundId(const SharedState& state, uint32_t tick) -> uint32_t {
    return Hash(Hash(state.rng, &state.round, 4), &tick, 4);
}

auto FightChecksum() -> uint32_t {
    uint32_t hash = HashRound(HashRng(kStart));
    const uint32_t app = Read32(Rva(addr::kGameAppPtr)), battle = app ? Read32(app + addr::kAppBattle) : 0;
    for (uint32_t player = 0; battle && player < 2; ++player) {
        const uint32_t slot = Read32(battle + addr::kBattlePlayerSize * player + addr::kBattlePlayerFighter) & 0xFFF;
        if (!slot || slot > addr::kObjectSlots) continue;
        const uintptr_t fighter = Read32(Rva(addr::kObjectTable) + 4 * (slot - 1));
        if (!fighter) continue;
        hash = HashAt(hash, fighter + addr::kObjectPosition, 12);
        hash = HashAt(hash, fighter + addr::kFighterGauges, 10);
    }
    return hash;
}

}  // namespace bsr
