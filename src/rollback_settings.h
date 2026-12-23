#pragma once
#include <atomic>

namespace bsr {

// What the player can change about the rollback. winmm.dll reads these from the ini, shows them in the menu
// and tells us (rollback_main.cpp). Read them from any thread, at any time.
struct RollbackSettings {
    static constexpr int kMaxInputDelay = 8, kMaxRollback = 7;

    std::atomic<bool> enabled{true};              // read when a round starts
    std::atomic<int> input_delay{2};              // ticks, 0..8, local to each player; may change mid-match
    std::atomic<int> max_rollback{kMaxRollback};  // ticks, 1..7; read when a round starts
};
extern RollbackSettings g_rollback_settings;

}  // namespace bsr
