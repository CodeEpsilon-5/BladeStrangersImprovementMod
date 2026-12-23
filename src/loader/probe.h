#pragma once
// Probes: hook any function in game.exe by RVA and count how often it is called,
// from where, and with which `this` pointer (ecx). Works without knowing the
// function's arguments or calling convention, which is what step 1 needs:
// a function the battle runs once per frame shows up as ~60 calls per second.
#include <cstdint>

namespace bsr {

constexpr int kMaxProbes = 16;

void ProbeInit();
// Installs a probe. Returns false if the slot is used or MinHook refused.
auto ProbeAdd(const char* name, uint32_t rva) -> bool;
// Writes calls/second, top callers and top `this` values to the log, then resets.
void ProbeReport();

}  // namespace bsr
