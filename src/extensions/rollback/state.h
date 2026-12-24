#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "copy_around.h"
// Saves and restores the game's state: .data (all globals), the Main heap, the small blocks
// of the Device Heap, and parts of WinMain's stack. See page_store.h for how many saves can
// be kept cheaply, and docs/findings.md for what is left out and why.
//
// Save and load run at a tick boundary, inside AroundTick, so the game thread is
// never in the middle of updating anything.
//
// Hotkeys (in game): F5 = save, F6 = load, F7 = determinism test (synctest.h), F4 = rollback
// stress test (stress.h), F8 = log heap stats.

enum class BsimSaveResult : uint8_t;  // bsim_extension.h

namespace bsr {

// For the crash logger: how the memory at `addr` differs from the last save, if it is part
// of the saved memory. Only reads memory; logs nothing for addresses outside it.
void LogDiffFromSave(const char* label, uint32_t addr);

// Call these only from AroundTick. SaveState adds a save and drops the oldest ones
// until `keep` are left. LoadState goes back to the save `back` saves ago (0 = the newest)
// and forgets the ones after it.
void SaveState(size_t keep);
// The same, but gives up and returns false if it would have to wait for the network thread.
auto TrySaveState(size_t keep) -> bool;
auto LastNetworkWaitMs() -> double;  // of the last save or load; part of LastSaveLoadMs
auto LoadState(size_t back) -> bool;
void SetVerbose(bool enabled);  // whether every save and load is logged (and checked, with checks=1)
auto LastSaveLoadMs() -> double;
// Where the last load spent its time.
struct LoadParts {
    double sounds = 0, find = 0, write = 0, graphics = 0;
    double locks = 0;  // part of write: finding the locks to leave alone
    int locks_checked = 0;
    double pages = 0, sound_counts = 0;  // parts of write too
};
// Finding changed pages, in the last save or load: the time to ask the system which pages were
// written, how many it named, and (saves only) how many really changed.
struct DirtyStats {
    double ask_ms = 0;
    size_t written = 0, changed = 0;
};
auto LastDirtyStats() -> DirtyStats;
auto LastLoadParts() -> LoadParts;   // how long the last one took, without the checks
auto NowMs() -> double;
void LogMemoryUse();  // the game's heaps, and what loads did to sound data since the last call
// Every C++ object (by its vtable) in the saved Main heap.
void ForEachSavedObject(const std::function<void(uintptr_t, const char* cls)>& visit);
// Whether saves include this address.
auto InSavedMemory(uintptr_t addr) -> bool;
// Every allocated block of the Main heap up to 256 KB.
void ForEachMainBlock(const std::function<void(uintptr_t, uint32_t size)>& visit);

void ForgetSaves();

// For extensions, offline: saves that only count for the round they were made in. Call them before
// AroundTick on the same thread, never from inside a tick. The saves are one chain, as in an online round, so a
// load drops all that are newer than its save.
auto SaveMatch() -> BsimSaveResult;
auto LoadMatch() -> BsimSaveResult;
auto SaveSlot(uint32_t place) -> BsimSaveResult;  // any number below UINT32_MAX
auto LoadSlot(uint32_t place) -> BsimSaveResult;

// For online rounds: memory that loads must leave alone, because other threads work with it.
// Each belongs to an allocated block; if that block is freed, its memory is ordinary again.
// While there are any, new engine memory of threads other than the game's comes from a heap
// that isn't saved. An empty list turns both off.
struct KeptBlock {
    uintptr_t block;
    std::vector<Range> parts;
};
void AllocateOutsideSaves(bool enabled);  // the same for the game's thread, for a moment
void KeepBlocksLive(const std::vector<KeptBlock>& blocks);
void LogOtherThreads();  // what they allocated and freed meanwhile

// The rollback's part of bsim_extension.h: runs instead of each tick of the game.
void AroundTick(uintptr_t app, void (*run_tick)());

// Returns whether everything that online rounds with rollback need is in place.
auto StateInit(const wchar_t* ini) -> bool;

}  // namespace bsr
