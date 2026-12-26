#include "replay_game.h"

#include <algorithm>
#include <cstring>
#include <span>

#include "addresses.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr uint32_t kInputBlockEnd = 1;
constexpr uint32_t kSlotMask = 0xFFF;
constexpr uint32_t kHashStart = 2166136261U, kHashPrime = 16777619U;  // FNV-1a

// docs/replays.md: the memory of a fighter that the computer plays. The first choice of a round uses it.
constexpr std::array<uint32_t, kUnsetValues> kUnset = {0x2B68, 0x2CE4, 0x2CFC, 0x2D00, 0x2D04, 0x2D08, 0x2D0C, 0x2D38};

// An input in the game's memory.
struct GameInput {
    uint32_t held, pressed, released, repeated, more;
};
static_assert(sizeof(GameInput) == addr::kInputSize);

auto Read32(uintptr_t address) -> uint32_t { return *AsPointer<const uint32_t*>(address); }
auto GameApp() -> uintptr_t { return Read32(Rva(addr::kGameAppPtr)); }

auto IndexOf(uintptr_t round) -> std::optional<size_t> {
    if (round == 0) { return std::nullopt; }
    for (size_t i = 0; i < ReplayRoundCount(); ++i) {
        if (ReplayRoundAddress(i) == round) { return i; }
    }
    return std::nullopt;
}

auto HigherCount(size_t index, uint32_t offset) -> uint32_t {
    const uintptr_t counts = ReplayRoundAddress(index) + offset;
    return std::max(Read32(counts), Read32(counts + sizeof(uint32_t)));
}

auto Bytes(uintptr_t address, size_t count) -> std::span<const uint8_t> { return {AsPointer<const uint8_t*>(address), count}; }
auto Hash(uint32_t hash, std::span<const uint8_t> bytes) -> uint32_t {
    for (const uint8_t byte : bytes) { hash = (hash ^ byte) * kHashPrime; }
    return hash;
}

}  // namespace

auto CurrentReplayMode() -> ReplayMode {
    const uintptr_t app = GameApp();
    return app != 0 ? static_cast<ReplayMode>(Read32(app + addr::kReplayMode)) : ReplayMode::kNone;
}

void SetReplayMode(ReplayMode mode, uint32_t screen_afterwards) {
    AsPointer<void(__stdcall*)(uint32_t, uint32_t)>(Rva(addr::kReplaySetMode))(static_cast<uint32_t>(mode), screen_afterwards);
}

void ClearReplayRounds() { AsPointer<void(__cdecl*)()>(Rva(addr::kReplayClear))(); }

auto ReplayRoundCount() -> size_t {
    const uintptr_t list = GameApp() + addr::kReplayRounds;
    return (Read32(list + sizeof(uint32_t)) - Read32(list)) / sizeof(uint32_t);
}

auto ReplayRoundAddress(size_t index) -> uintptr_t {
    return Read32(Read32(GameApp() + addr::kReplayRounds) + (index * sizeof(uint32_t)));
}

auto RoundBeingRecorded() -> std::optional<size_t> { return IndexOf(Read32(GameApp() + addr::kReplayRecording)); }
auto RoundBeingRead() -> std::optional<size_t> { return IndexOf(Read32(GameApp() + addr::kReplayReading)); }

auto RecordedInputs(size_t index) -> uint32_t { return HigherCount(index, addr::kRoundRecorded); }
auto InputsRead(size_t index) -> uint32_t { return HigherCount(index, addr::kRoundRead); }

auto CopyRound(size_t index) -> ReplayRound {
    ReplayRound copy;
    const uintptr_t round = ReplayRoundAddress(index);
    std::memcpy(copy.header.data(), AsPointer<const void*>(round + addr::kRoundHeader), copy.header.size());
    for (size_t player = 0; player < kReplayFighters; ++player) {
        std::vector<ReplayInput>& inputs = copy.inputs[player];
        inputs.reserve(Read32(round + addr::kRoundRecorded + (player * sizeof(uint32_t))));
        uint32_t block = Read32(round + addr::kRoundInputs + (player * sizeof(uint32_t)));
        for (; block > kInputBlockEnd; block = Read32(block)) {
            const auto* const data = AsPointer<const GameInput*>(Read32(block + addr::kInputBlockData));
            const uint32_t count = Read32(block + addr::kInputBlockCount);
            for (uint32_t i = 0; i < count; ++i) {
                const GameInput& input = data[i];
                // The game sets only this bit of the last number.
                inputs.push_back({
                    .held = input.held,
                    .pressed = input.pressed,
                    .released = input.released,
                    .repeated = input.repeated,
                    .more = (input.more & 1U) != 0,
                });
            }
        }
    }
    return copy;
}

auto GiveRound(const ReplayRound& round) -> bool {
    constexpr uint32_t kKind = 3;  // the only one that the game itself passes
    const auto new_round = AsPointer<int32_t(__stdcall*)(const void*, uint32_t)>(Rva(addr::kReplayNewRound));
    const auto add_input = AsPointer<bool(__stdcall*)(uint32_t, const void*, uint32_t)>(Rva(addr::kReplayAddInput));
    bool good = new_round(round.header.data(), kKind) >= 0;
    for (uint32_t player = 0; player < kReplayFighters; ++player) {
        for (const ReplayInput& input : round.inputs[player]) {
            const GameInput given = {
                .held = input.held,
                .pressed = input.pressed,
                .released = input.released,
                .repeated = input.repeated,
                .more = input.more ? 1U : 0U,
            };
            good = good && add_input(player, &given, 1);
        }
    }
    AsPointer<void(__cdecl*)()>(Rva(addr::kReplayFinishRound))();
    return good;
}

auto CurrentBattleMode() -> uintptr_t { return Read32(Rva(addr::kBattleModePtr)); }

auto CurrentBattleState() -> uint32_t {
    const uintptr_t mode = CurrentBattleMode();
    return mode != 0 ? Read32(mode + addr::kBattleState) : 0;
}

auto ReplayFighterObjects() -> std::array<uintptr_t, kReplayFighters> {
    const uintptr_t app = GameApp();
    const uintptr_t battle = app != 0 ? Read32(app + addr::kAppBattle) : 0;
    if (battle == 0) { return {}; }
    std::array<uintptr_t, kReplayFighters> fighters = {};
    for (size_t i = 0; i < kReplayFighters; ++i) {
        const uint32_t slot = Read32(battle + (i * addr::kBattlePlayerSize) + addr::kBattlePlayerFighter) & kSlotMask;
        if (slot == 0 || slot > addr::kObjectSlots) { return {}; }
        fighters[i] = Read32(Rva(addr::kObjectTable) + ((slot - 1) * sizeof(uint32_t)));
        if (fighters[i] == 0) { return {}; }
    }
    return fighters;
}

auto ReadUnsetMemory() -> std::optional<UnsetMemory> {
    const auto fighters = ReplayFighterObjects();
    if (fighters[0] == 0) { return std::nullopt; }
    UnsetMemory memory = {};
    for (size_t i = 0; i < kReplayFighters; ++i) {
        for (size_t j = 0; j < kUnset.size(); ++j) { memory[i][j] = Read32(fighters[i] + kUnset[j]); }
    }
    return memory;
}

void WriteUnsetMemory(const UnsetMemory& memory) {
    const auto fighters = ReplayFighterObjects();
    if (fighters[0] == 0) { return; }
    for (size_t i = 0; i < kReplayFighters; ++i) {
        for (size_t j = 0; j < kUnset.size(); ++j) { *AsPointer<uint32_t*>(fighters[i] + kUnset[j]) = memory[i][j]; }
    }
}

auto HashFight() -> uint32_t {
    uint32_t hash = Hash(kHashStart, Bytes(Rva(addr::kRngB) + addr::kRngState, addr::kRngStateSize));
    if (const uintptr_t mode = CurrentBattleMode(); mode != 0) {
        hash = Hash(hash, Bytes(mode + addr::kBattleRound, addr::kBattleRoundSize));
    }
    for (const uintptr_t fighter : ReplayFighterObjects()) {
        if (fighter == 0) { continue; }
        hash = Hash(hash, Bytes(fighter + addr::kObjectPosition, addr::kObjectPositionSize));
        hash = Hash(hash, Bytes(fighter + addr::kFighterGauges, addr::kFighterGaugesSize));
    }
    return hash;
}

}  // namespace bsr
