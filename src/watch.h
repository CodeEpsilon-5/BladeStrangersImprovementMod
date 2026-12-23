#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace bsr {

// Hardware write watchpoints on the game thread: names the code that writes to up to four
// 4-byte fields during the determinism test. Diagnostic only.
struct WatchTarget {
    uintptr_t addr;
    std::string name;
};

auto WatchInit() -> bool;
void WatchStart(const std::vector<WatchTarget>& targets);  // call on the game thread
void WatchRun(int run);  // 0 = first run, 1 = replay, -1 = ignore writes (while loading)
void WatchTick(int tick, bool inside);
void WatchStopAndReport();

}  // namespace bsr
