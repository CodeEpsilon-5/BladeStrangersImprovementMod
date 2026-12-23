#include "voices.h"

#include <windows.h>

#include <MinHook.h>

#include <algorithm>

#include "addresses.h"
#include "log.h"
#include "rtti.h"

namespace bsr {
namespace {

// RSoundData: +0x3C voices holding it, +0x40 voices playing it, +0x44 most allowed at once.
constexpr uint32_t kHeld = 0x3C, kPlaying = 0x40;

uint32_t g_corrected = 0;  // counts lowered since the game started

uint32_t& Word(uintptr_t a) { return *reinterpret_cast<uint32_t*>(a); }

bool IsSoundData(uintptr_t obj) {
    return obj >= 0x10000 && !(obj & 3) && Readable(obj, 0x48) && Word(obj) == Rva(addr::kSoundDataVtable);
}

uintptr_t SlotData(uint32_t i) { return Word(Rva(addr::kVoiceSlots) + i * addr::kVoiceSlotSize); }

constexpr uint32_t kLineWaitTicks = 120;
LineWait g_wait;
bool g_fixed_wait = false;
uint32_t& (*g_tick_counter)() = nullptr;
using LinePlayingFn = int(__fastcall*)(uint32_t fighter, void*);
LinePlayingFn g_orig_line_playing = nullptr;
int __fastcall LinePlayingHook(uint32_t fighter, void* edx) {
    uint32_t now = (*g_tick_counter)();
    if (now - g_wait.last > 1) g_wait.start = now;  // not asked on the previous tick: a new wait
    g_wait.last = now;
    if (!g_fixed_wait) return g_orig_line_playing(fighter, edx);
    return now - g_wait.start < kLineWaitTicks;
}

}  // namespace

bool LineWaitInit(uint32_t& (*tick_counter)()) {
    g_tick_counter = tick_counter;
    void* target = reinterpret_cast<void*>(Rva(addr::kLinePlaying));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(&LinePlayingHook),
                                reinterpret_cast<void**>(&g_orig_line_playing));
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("voices: hook failed: %s", MH_StatusToString(s));
    return s == MH_OK;
}
void FixedLineWait(bool on) { g_fixed_wait = on; }
LineWait& CurrentLineWait() { return g_wait; }

std::vector<uintptr_t> PlayingSounds() {
    std::vector<uintptr_t> out;
    uintptr_t mgr = Word(Rva(addr::kSoundManagerPtr));
    if (!mgr) return out;
    for (uint32_t i = 0; i < addr::kSoundVoiceCount; ++i) {
        uintptr_t voice = Word(mgr + addr::kSoundVoicesOffset + i * 4);
        if (!voice || !Readable(voice, 8)) continue;
        if (uintptr_t data = Word(voice + 4)) out.push_back(data);
    }
    return out;
}

std::vector<uintptr_t> FixPlayCounts(const std::vector<uintptr_t>& at_save, bool (*restored)(uintptr_t)) {
    std::vector<uintptr_t> playing = PlayingSounds();
    // Only these can have a wrong count: anything else was silent at the save and is now.
    std::vector<uintptr_t> check = at_save;
    check.insert(check.end(), playing.begin(), playing.end());
    for (uint32_t i = 0; i < addr::kVoiceSlotCount; ++i) check.push_back(SlotData(i));
    std::sort(check.begin(), check.end());
    check.erase(std::unique(check.begin(), check.end()), check.end());

    std::vector<uintptr_t> changed;
    for (uintptr_t obj : check) {
        if (!restored(obj) || !IsSoundData(obj)) continue;
        uint32_t n = uint32_t(std::count(playing.begin(), playing.end(), obj));
        if (Word(obj + kPlaying) == n && Word(obj + kHeld) == n) continue;
        if (Word(obj + kPlaying) > n) ++g_corrected;
        Word(obj + kPlaying) = n;
        Word(obj + kHeld) = n;
        changed.push_back(obj);
    }
    return changed;
}

void LogVoiceSlots() {
    std::vector<uintptr_t> playing = PlayingSounds();
    uint32_t used = 0, stuck = 0;
    for (uint32_t i = 0; i < addr::kVoiceSlotCount; ++i) {
        uintptr_t data = SlotData(i);
        if (!data) continue;
        ++used;
        if (IsSoundData(data) && Word(data + kPlaying) &&
            std::find(playing.begin(), playing.end(), data) == playing.end())
            ++stuck;
    }
    Log("voices: %u of %u line slots used, %u stuck; %zu sounds playing; %u play counts corrected so far", used,
        addr::kVoiceSlotCount, stuck, playing.size(), g_corrected);
}

}  // namespace bsr
