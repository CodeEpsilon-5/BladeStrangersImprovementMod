#include "fighters.h"

#include <algorithm>

#include "addresses.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr uint32_t kSlotMask = 0xFFF, kGenerationShift = 12;

template <typename Value>
auto Read(uintptr_t address) -> Value {
    return *AsPointer<const Value*>(address);
}

auto CurrentBattle() -> uintptr_t {
    const auto app = Read<uint32_t>(Rva(addr::kGameAppPtr));
    return app != 0 ? Read<uint32_t>(app + addr::kAppBattle) : 0;
}

}  // namespace

auto ObjectFromHandle(uint32_t handle) -> uintptr_t {
    const uint32_t slot = handle & kSlotMask;
    if (slot == 0 || slot > addr::kObjectSlots) { return 0; }
    const uintptr_t entry = Rva(addr::kObjectTable) + (size_t{slot - 1} * sizeof(uint32_t));
    const auto generation = Read<uint32_t>(entry + (size_t{addr::kObjectSlots} * sizeof(uint32_t)));
    return generation == handle >> kGenerationShift ? Read<uint32_t>(entry) : 0;
}

auto HandleOf(uintptr_t object) -> uint32_t { return Read<uint32_t>(object + addr::kObjectHandle); }
auto OwnerOf(uintptr_t object) -> uint32_t { return Read<uint32_t>(object + addr::kObjectOwner); }

auto InSceneFreeze(uintptr_t object) -> bool {
    if ((Read<uint8_t>(object + addr::kNeverStops) & addr::kNeverStopsBit) != 0) { return false; }
    return std::ranges::any_of(addr::kStopTimers,
                               [&](uint32_t timer) -> bool { return Read<int16_t>(object + timer) > 0; });
}
auto IsFrozen(uintptr_t object) -> bool { return Read<int16_t>(object + addr::kHitstop) > 0 || InSceneFreeze(object); }

auto CurrentFighters() -> std::array<uintptr_t, kFighterCount> {
    const auto mode = Read<uint32_t>(Rva(addr::kBattleModePtr));
    const uintptr_t battle = CurrentBattle();
    if (mode == 0 || battle == 0 || Read<uint32_t>(mode + addr::kBattleState) < addr::kBattleIntro) { return {}; }
    std::array<uintptr_t, kFighterCount> fighters = {};
    for (size_t i = 0; i < kFighterCount; ++i) {
        const uintptr_t player = battle + (i * addr::kBattlePlayerSize);
        fighters[i] = ObjectFromHandle(Read<uint32_t>(player + addr::kBattlePlayerFighter));
        if (fighters[i] == 0) { return {}; }
    }
    return fighters;
}

auto InTrainingMode() -> bool {
    const uintptr_t battle = CurrentBattle();
    return battle != 0 && Read<uint32_t>(battle + addr::kBattleKind) == addr::kBattleKindTraining;
}

auto InReplay() -> bool {
    constexpr uint32_t kPlayingBack = 2;
    const auto app = Read<uint32_t>(Rva(addr::kGameAppPtr));
    return app != 0 && Read<uint32_t>(app + addr::kReplayMode) == kPlayingBack;
}

auto ClockOf(uintptr_t fighter) -> uint16_t { return Read<uint16_t>(fighter + addr::kFighterClock); }

}  // namespace bsr
