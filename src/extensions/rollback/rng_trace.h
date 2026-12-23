#pragma once
#include <cstdint>

namespace bsr {

// Records every random number drawn on the game thread while the determinism test runs,
// so two runs can be compared draw by draw. The first draw that differs names the code
// that went a different way.
auto RngTraceInit() -> bool;

void RngTraceStart(bool replay);  // starts an empty recording for one run
void RngTraceStop();
void RngTraceTick(int tick, bool inside);  // which tick we are in, and whether it is running
void RngTraceCompare();                    // logs how the two runs differ

}  // namespace bsr
