#include "sounds.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "addresses.h"
#include "hook.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr uint32_t kDestroyVoice = 0x48;  // in the vtable of an XAudio voice

// A voice is one channel (0x34 bytes, not in saved memory). While it plays, +4 is its
// RSoundData and +0x28 its state, which holds the XAudio voice (+0x10), gets XAudio's
// callbacks and has its own reference to the data (+4).
constexpr uint32_t kVoiceData = 0x04, kVoiceStarting = 0x01, kVoiceState = 0x28;
constexpr uint32_t kStateData = 0x04, kStateXAudio = 0x10;
// What belongs to the sound rather than to the channel (whose volumes are +0x14 and +0x18).
struct Part {
    uint32_t offset, size;
};
constexpr auto kSoundParts = std::to_array<Part>({{.offset = 0x02, .size = 1},
                                                  {.offset = 0x08, .size = 0x0C},
                                                  {.offset = 0x1C, .size = 0x0C},
                                                  {.offset = 0x2C, .size = 8}});
constexpr uint32_t kHeldCount = 0x3C, kPlayingCount = 0x40;  // RSoundData
// Three words identify what a sound plays. The first is an object with the samples, which
// belongs to the sound bank and is shared by every RSoundData made from it.
constexpr uint32_t kContent = 0x0C;
constexpr int kLateTicks = 3;  // a corrected input may move a sound by a few ticks

auto Word(uintptr_t address) -> uint32_t& { return *AsPointer<uint32_t*>(address); }

struct Started {
    uint32_t after_save = 0, tick = 0;
    uintptr_t data = 0;  // 0: nothing we know about
    std::array<uint32_t, 3> content = {};
    bool loop = false;
};
std::array<Started, addr::kSoundChannelCount> g_started;

struct Aside {
    std::array<uint8_t, addr::kVoiceSize> voice;
    uintptr_t state;      // 0 if the sound already ended by itself
    uintptr_t data;       // 0 if it doesn't exist any more
    std::array<uint32_t, 3> content;
    uint32_t tick;
    bool loop;
};
std::vector<Aside> g_aside;

uint32_t g_newest_save = 0;
uint32_t& (*g_tick_counter)() = nullptr;
struct {
    uint32_t aside, continued, ended, new_data, over, repeated, short_of_refs;
} g_counts = {};

class Lock {
public:
    explicit Lock(uintptr_t section) : cs_(AsPointer<CRITICAL_SECTION*>(section)) { EnterCriticalSection(cs_); }
    ~Lock() { LeaveCriticalSection(cs_); }
    Lock(const Lock&) = delete;

private:
    CRITICAL_SECTION* cs_;
};
auto Manager() -> uintptr_t { return Word(Rva(addr::kSoundManagerPtr)); }
auto SoundLock() -> uintptr_t { return Manager() + addr::kSoundManagerLockOffset; }
// Every voice once.
auto Voices() -> std::vector<uintptr_t> {
    std::vector<uintptr_t> voices;
    if (Manager() == 0) { return voices; }
    for (uint32_t i = 0; i < addr::kSoundVoiceCount; ++i) {
        if (uintptr_t voice = Word(Manager() + addr::kSoundVoicesOffset + (i * 4))) { voices.push_back(voice); }
    }
    std::ranges::sort(voices);
    const auto repeated = std::ranges::unique(voices);
    voices.erase(repeated.begin(), repeated.end());
    return voices;
}
auto Channel(uint32_t index) -> uintptr_t { return Word(Manager() + addr::kSoundChannelsOffset + (index * 4)); }

void AddRef(uintptr_t data) {
    Lock lock(Rva(addr::kRefCountLock));
    ++Word(data + 4);
}

// Drops the caller's reference the way the game does.
void Release(uintptr_t data) {
    bool last;
    {
        Lock lock(Rva(addr::kRefCountLock));
        last = --Word(data + 4) == 0;
    }
    if (last) { AsPointer<void(__fastcall*)(uintptr_t, void*, int)>(Word(Word(data)))(data, nullptr, 1); }
}

void Remember(uint32_t channel, uintptr_t data, bool loop) {
    Started& started = g_started[channel];
    started = {.after_save = g_newest_save, .tick = (*g_tick_counter)(), .data = data, .content = {}, .loop = loop};
    if (data != 0) { std::memcpy(started.content.data(), AsPointer<void*>(data + kContent), sizeof(started.content)); }
}

void End(Aside& aside) {
    if (aside.state == 0) { return; }
    using ComCall = void(WINAPI*)(uintptr_t self);
    if (uintptr_t xaudio = Word(aside.state + kStateXAudio)) {
        AsPointer<ComCall>(Word(Word(xaudio) + kDestroyVoice))(xaudio);
        Word(aside.state + kStateXAudio) = 0;
    }
    Word(aside.state + kStateData) = 0;
    AsPointer<void(__fastcall*)(uintptr_t, void*, int)>(Rva(addr::kVoiceStateDelete))(aside.state, nullptr, 0);
    if (aside.data != 0) { ReleaseSound(aside.data, 2); }
}

// Gives the running sound to this channel. The game's caller expects one reference less.
void Continue(Aside& aside, uintptr_t voice, uintptr_t data) {
    AsPointer<void(__fastcall*)(uintptr_t, void*, int)>(Rva(addr::kVoiceStop))(voice, nullptr, 0);
    AddRef(data);
    if (aside.data != 0) { ReleaseSound(aside.data, 2); }
    for (const Part& part : kSoundParts) {
        std::memcpy(AsPointer<void*>(voice + part.offset), aside.voice.data() + part.offset, part.size);
    }
    Word(aside.state + kStateData) = uint32_t(data);
    Word(voice + kVoiceData) = uint32_t(data);
    Word(voice + kVoiceState) = uint32_t(aside.state);
    Lock lock(Rva(addr::kSoundDataLock));
    ++Word(data + kHeldCount);
    ++Word(data + kPlayingCount);
}

}  // namespace
}  // namespace bsr

// 0x6F5D50 takes the volume in xmm3, which C++ can't express, so the hook is an asm stub:
// ask bsr_play_sound first, call the game's function if that says no, then report the result.
extern "C" {
void* bsr_play_sound_orig = nullptr;
void bsr_play_sound_hook();

__attribute__((used, force_align_arg_pointer)) auto __cdecl bsr_play_sound(uint32_t channel, uintptr_t data,
                                                                            uint32_t loop) -> int {
    using namespace bsr;
    if (g_aside.empty() || channel >= addr::kSoundChannelCount || data == 0) { return 0; }
    Lock lock(SoundLock());
    uintptr_t voice = Channel(channel);
    if (voice == 0) { return 0; }
    const int tick = int((*g_tick_counter)());
    auto best = g_aside.end();
    int best_distance = kLateTicks + 1;
    for (auto aside = g_aside.begin(); aside != g_aside.end(); ++aside) {
        int distance = std::abs(int(aside->tick) - tick);
        if (distance >= best_distance || aside->loop != (uint8_t(loop) != 0) ||
            std::memcmp(aside->content.data(), AsPointer<void*>(data + kContent), sizeof(aside->content)) != 0) {
            continue;
        }
        best = aside;
        best_distance = distance;
    }
    if (best == g_aside.end()) { return 0; }
    Remember(channel, data, best->loop);
    if (best->state != 0) {
        Continue(*best, voice, data);
        ++g_counts.continued;
    } else {  // the player has already heard all of it
        Release(data);
        ++g_counts.repeated;
    }
    g_aside.erase(best);
    return 1;
}

__attribute__((used, force_align_arg_pointer)) void __cdecl bsr_sound_played(uint32_t channel, uint32_t loop,
                                                                              uint32_t played) {
    using namespace bsr;
    if (uint8_t(played) == 0 || channel >= addr::kSoundChannelCount) { return; }
    Lock lock(SoundLock());
    if (uintptr_t voice = Channel(channel)) { Remember(channel, Word(voice + kVoiceData), uint8_t(loop) != 0); }
}
}

asm(R"(
    .text
    .globl _bsr_play_sound_hook
_bsr_play_sound_hook:
    subl $16, %esp
    movups %xmm3, (%esp)
    pushl %ecx
    pushl 32(%esp)
    pushl 32(%esp)
    pushl 32(%esp)
    call _bsr_play_sound
    addl $12, %esp
    popl %ecx
    movups (%esp), %xmm3
    addl $16, %esp
    testl %eax, %eax
    jne 1f
    pushl 16(%esp)
    pushl 16(%esp)
    pushl 16(%esp)
    pushl 16(%esp)
    call *_bsr_play_sound_orig
    pushl %eax
    pushl %eax
    pushl 20(%esp)
    pushl 16(%esp)
    call _bsr_sound_played
    addl $12, %esp
    popl %eax
1:
    ret $16
)");

namespace bsr {

auto SoundsInit(uint32_t& (*tick_counter)()) -> bool {
    g_tick_counter = tick_counter;
    return HookAddress(addr::kPlaySound, reinterpret_cast<void*>(&bsr_play_sound_hook), &bsr_play_sound_orig, "sounds");
}

void SoundsAfterSave(uint32_t number) { g_newest_save = number; }

auto SoundRefs() -> std::vector<uintptr_t> {
    std::vector<uintptr_t> refs;
    for (uintptr_t voice : Voices()) {
        if (uintptr_t data = Word(voice + kVoiceData)) { refs.push_back(data); }
        if (uintptr_t state = Word(voice + kVoiceState)) {
            if (uintptr_t data = Word(state + kStateData)) { refs.push_back(data); }
        }
    }
    for (const Aside& aside : g_aside) {
        if (aside.state != 0 && aside.data != 0) { refs.insert(refs.end(), 2, aside.data); }
    }
    return refs;
}

auto SoundStates() -> std::vector<uintptr_t> {
    std::vector<uintptr_t> states;
    for (uintptr_t voice : Voices()) {
        if (uintptr_t state = Word(voice + kVoiceState)) { states.push_back(state); }
    }
    for (const Aside& aside : g_aside) {
        if (aside.state != 0) { states.push_back(aside.state); }
    }
    return states;
}

void ReleaseSound(uintptr_t data, uint32_t n) {
    {
        Lock lock(Rva(addr::kRefCountLock));
        uint32_t& refs = Word(data + 4);
        if (refs > n) {
            refs -= n;
            return;
        }
        // Fewer than there should be: a sound that is never deleted is better than one deleted while in use.
        if (refs < n) {
            refs = std::max(refs, 1U);
            ++g_counts.short_of_refs;
            return;
        }
        refs = 1;
    }
    Release(data);
}

void SoundsBeforeLoad(uint32_t target, bool (*was_saved)(uintptr_t)) {
    // Sounds still set aside by an earlier load: their data may not survive this one.
    std::erase_if(g_aside, [&](Aside& aside) {
        if (!aside.state) { return false; }
        if (!was_saved(aside.content[0])) {
            End(aside);
            ++g_counts.ended;
            return true;
        }
        if (aside.data && !was_saved(aside.data)) {
            aside.data = 0;
            Word(aside.state + kStateData) = 0;
        }
        return false;
    });
    for (uint32_t i = 0; i < addr::kSoundChannelCount; ++i) {
        Started started = g_started[i];
        if (started.data == 0 || started.after_save < target) { continue; }
        g_started[i] = {};
        uintptr_t voice = Channel(i);
        if (voice == 0 || *AsPointer<uint8_t*>(voice + kVoiceStarting) != 0) { continue; }
        Aside aside = {};
        if (Word(voice + kVoiceData) == 0) {  // over already
            aside.tick = started.tick;
            aside.loop = started.loop;
            aside.content = started.content;
            g_aside.push_back(aside);
            ++g_counts.over;
            continue;
        }
        // The samples themselves are newer than the save: StopSoundsNewerThanSave ends it.
        if (Word(voice + kVoiceData) != started.data || Word(voice + kVoiceState) == 0 ||
            !was_saved(started.content[0])) {
            continue;
        }
        std::memcpy(aside.voice.data(), AsPointer<void*>(voice), sizeof(aside.voice));
        aside.state = Word(voice + kVoiceState);
        aside.data = started.data;
        aside.tick = started.tick;
        aside.loop = started.loop;
        aside.content = started.content;
        if (!was_saved(started.data)) {  // about to become other memory: only the replay knows the new object
            aside.data = 0;
            Word(aside.state + kStateData) = 0;
            ++g_counts.new_data;
        }
        AsPointer<void(__fastcall*)(uintptr_t)>(Rva(addr::kVoiceEndFades))(voice);
        for (const Part& part : kSoundParts) { std::memset(AsPointer<void*>(voice + part.offset), 0, part.size); }
        Word(voice + kVoiceData) = 0;
        Word(voice + kVoiceState) = 0;
        g_aside.push_back(aside);
        ++g_counts.aside;
    }
    g_newest_save = target;
}

void SoundsAfterRealTick() {
    if (g_aside.empty()) { return; }
    Lock lock(SoundLock());
    // The counter is still that of the tick that just ran. A sound from a later tick means
    // that the player went back by hand (F6) and time runs on from there.
    const int now = int((*g_tick_counter)());
    std::erase_if(g_aside, [&](Aside& aside) {
        int age = now - int(aside.tick);
        if (age >= 0 && age <= kLateTicks) { return false; }
        if (aside.state) { ++g_counts.ended; }
        End(aside);
        return true;
    });
}

void LogSounds() {
    Log("  sounds: %u set aside by loads (%u with data newer than the save), %u continued, %u ended; %u were already "
        "over, %u of them not repeated", g_counts.aside, g_counts.new_data, g_counts.continued, g_counts.ended,
        g_counts.over, g_counts.repeated);
    if (g_counts.short_of_refs != 0) { Log("  sounds: %u had FEWER references than expected", g_counts.short_of_refs); }
    g_counts = {};
}

}  // namespace bsr
