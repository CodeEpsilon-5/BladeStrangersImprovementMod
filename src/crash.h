#pragma once
namespace bsr {
// Logs where the game crashes (exception address as an RVA, the faulting memory
// address, and likely return addresses from the stack). Doesn't change the outcome.
void CrashLogInit();
}
