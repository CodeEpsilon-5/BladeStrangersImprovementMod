#include "sounds.h"

#include <windows.h>

#include <MinHook.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "addresses.h"
#include "log.h"

namespace bsr {
namespace {

// A voice is one channel (0x34 bytes, not in saved memory). While it plays, +4 is its
// RSoundData and +0x28 its state, which holds the XAudio voice (+0x10), gets XAudio's
// callbacks and has its own reference to the data (+4).
constexpr uint32_t kVoiceData = 0x04, kVoiceStarting = 0x01, kVoiceState = 0x28;
constexpr uint32_t kStateData = 0x04, kStateXAudio = 0x10;
// What belongs to the sound rather than to the channel (whose volumes are +0x14 and +0x18).
struct Part {
    uint32_t offset, size;
};
constexpr Part kSoundParts[] = {{0x02, 1}, {0x08, 0x0C}, {0x1C, 0x0C}, {0x2C, 8}};
constexpr uint32_t kHeldCount = 0x3C, kPlayingCount = 0x40;  // RSoundData
// Three words identify what a sound plays. The first is an object with the samples, which
// belongs to the sound bank and is shared by every RSoundData made from it.
constexpr uint32_t kContent = 0x0C;
constexpr int kLateTicks = 3;  // a corrected input may move a sound by a few ticks

uint32_t& Word(uintptr_t a) { return *reinterpret_cast<uint32_t*>(a); }

struct Started {
    uint32_t after_save = 0, tick = 0;
    uintptr_t data = 0;  // 0: nothing we know about
    uint32_t content[3] = {};
    bool loop = false;
};
Started g_started[addr::kSoundChannelCount];

struct Aside {
    uint8_t voice[0x34];
    uintptr_t state;      // 0 if the sound already ended by itself
    uintptr_t data;       // 0 if it doesn't exist any more
    uint32_t content[3];
    uint32_t tick;
    bool loop;
};
std::vector<Aside> g_aside;

uint32_t g_newest_save = 0;
uint32_t& (*g_tick_counter)() = nullptr;
struct {
    uint32_t aside, continued, ended, new_data, over, repeated;
} g_counts = {};

class Lock {
public:
    explicit Lock(uintptr_t cs) : cs_(reinterpret_cast<CRITICAL_SECTION*>(cs)) { EnterCriticalSection(cs_); }
    ~Lock() { LeaveCriticalSection(cs_); }
    Lock(const Lock&) = delete;

private:
    CRITICAL_SECTION* cs_;
};
uintptr_t Manager() { return Word(Rva(addr::kSoundManagerPtr)); }
uintptr_t SoundLock() { return Manager() + addr::kSoundManagerLockOffset; }
uintptr_t Channel(uint32_t i) { return Word(Manager() + addr::kSoundChannelsOffset + i * 4); }

void AddRefs(uintptr_t data, int n) {
    Lock lock(Rva(addr::kRefCountLock));
    int32_t& refs = reinterpret_cast<int32_t&>(Word(data + 4));
    // Never the last one: too many only leaks, too few deletes a sound that is in use.
    refs = n < 0 ? std::max<int32_t>(refs + n, 1) : refs + n;
}

// Drops the caller's reference the way the game does.
void Release(uintptr_t data) {
    bool last;
    {
        Lock lock(Rva(addr::kRefCountLock));
        last = --Word(data + 4) == 0;
    }
    if (last) reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(Word(Word(data)))(data, nullptr, 1);
}

void Remember(uint32_t channel, uintptr_t data, bool loop) {
    Started& s = g_started[channel];
    s = {g_newest_save, (*g_tick_counter)(), data, {}, loop};
    if (data) std::memcpy(s.content, reinterpret_cast<void*>(data + kContent), sizeof(s.content));
}

void End(Aside& a) {
    if (!a.state) return;
    using ComCall = void(WINAPI*)(uintptr_t self);
    if (uintptr_t xaudio = Word(a.state + kStateXAudio)) {
        reinterpret_cast<ComCall>(Word(Word(xaudio) + 0x48))(xaudio);  // DestroyVoice
        Word(a.state + kStateXAudio) = 0;
    }
    Word(a.state + kStateData) = 0;
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(Rva(addr::kVoiceStateDelete))(a.state, nullptr, 0);
    if (a.data) AddRefs(a.data, -2);
}

// Gives the running sound to this channel. The game's caller expects one reference less.
void Continue(Aside& a, uintptr_t voice, uintptr_t data) {
    reinterpret_cast<void(__fastcall*)(uintptr_t, void*, int)>(Rva(addr::kVoiceStop))(voice, nullptr, 0);
    AddRefs(data, 2 - 1);
    if (a.data) AddRefs(a.data, -2);
    for (const Part& p : kSoundParts)
        std::memcpy(reinterpret_cast<void*>(voice + p.offset), a.voice + p.offset, p.size);
    Word(a.state + kStateData) = uint32_t(data);
    Word(voice + kVoiceData) = uint32_t(data);
    Word(voice + kVoiceState) = uint32_t(a.state);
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

__attribute__((used, force_align_arg_pointer)) int __cdecl bsr_play_sound(uint32_t channel, uintptr_t data,
                                                                           uint32_t loop) {
    using namespace bsr;
    if (g_aside.empty() || channel >= addr::kSoundChannelCount || !data) return 0;
    Lock lock(SoundLock());
    uintptr_t voice = Channel(channel);
    if (!voice) return 0;
    const int tick = int((*g_tick_counter)());
    auto best = g_aside.end();
    int best_distance = kLateTicks + 1;
    for (auto a = g_aside.begin(); a != g_aside.end(); ++a) {
        int distance = std::abs(int(a->tick) - tick);
        if (distance >= best_distance || a->loop != ((loop & 0xFF) != 0) ||
            std::memcmp(a->content, reinterpret_cast<void*>(data + kContent), sizeof(a->content)) != 0)
            continue;
        best = a;
        best_distance = distance;
    }
    if (best == g_aside.end()) return 0;
    Remember(channel, data, best->loop);
    if (best->state) {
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
    if (!(played & 0xFF) || channel >= addr::kSoundChannelCount) return;
    Lock lock(SoundLock());
    if (uintptr_t voice = Channel(channel))
        Remember(channel, Word(voice + kVoiceData), (loop & 0xFF) != 0);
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

bool SoundsInit(uint32_t& (*tick_counter)()) {
    g_tick_counter = tick_counter;
    void* target = reinterpret_cast<void*>(Rva(addr::kPlaySound));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(&bsr_play_sound_hook), &bsr_play_sound_orig);
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("sounds: hook failed: %s", MH_StatusToString(s));
    return s == MH_OK;
}

void SoundsAfterSave(uint32_t number) { g_newest_save = number; }

void SoundsBeforeLoad(uint32_t target, bool (*was_saved)(uintptr_t)) {
    // Sounds still set aside by an earlier load: their data may not survive this one.
    std::erase_if(g_aside, [&](Aside& a) {
        if (!a.state) return false;
        if (!was_saved(a.content[0])) {
            End(a);
            ++g_counts.ended;
            return true;
        }
        if (a.data && !was_saved(a.data)) {
            a.data = 0;
            Word(a.state + kStateData) = 0;
        }
        return false;
    });
    for (uint32_t i = 0; i < addr::kSoundChannelCount; ++i) {
        Started s = g_started[i];
        if (!s.data || s.after_save < target) continue;
        g_started[i] = {};
        uintptr_t voice = Channel(i);
        if (!voice || *reinterpret_cast<uint8_t*>(voice + kVoiceStarting)) continue;
        Aside a = {};
        if (!Word(voice + kVoiceData)) {  // over already
            a.tick = s.tick;
            a.loop = s.loop;
            std::memcpy(a.content, s.content, sizeof(a.content));
            g_aside.push_back(a);
            ++g_counts.over;
            continue;
        }
        // The samples themselves are newer than the save: StopSoundsNewerThanSave ends it.
        if (Word(voice + kVoiceData) != s.data || !Word(voice + kVoiceState) || !was_saved(s.content[0])) continue;
        std::memcpy(a.voice, reinterpret_cast<void*>(voice), sizeof(a.voice));
        a.state = Word(voice + kVoiceState);
        a.data = s.data;
        a.tick = s.tick;
        a.loop = s.loop;
        std::memcpy(a.content, s.content, sizeof(a.content));
        if (!was_saved(s.data)) {  // about to become other memory: only the replay knows the new object
            a.data = 0;
            Word(a.state + kStateData) = 0;
            ++g_counts.new_data;
        }
        reinterpret_cast<void(__fastcall*)(uintptr_t)>(Rva(addr::kVoiceEndFades))(voice);
        for (const Part& p : kSoundParts) std::memset(reinterpret_cast<void*>(voice + p.offset), 0, p.size);
        Word(voice + kVoiceData) = 0;
        Word(voice + kVoiceState) = 0;
        g_aside.push_back(a);
        ++g_counts.aside;
    }
    g_newest_save = target;
}

void SoundsAfterRealTick() {
    if (g_aside.empty()) return;
    Lock lock(SoundLock());
    // The counter is still that of the tick that just ran. A sound from a later tick means
    // that the player went back by hand (F6) and time runs on from there.
    const int now = int((*g_tick_counter)());
    std::erase_if(g_aside, [&](Aside& a) {
        int age = now - int(a.tick);
        if (age >= 0 && age <= kLateTicks) return false;
        if (a.state) ++g_counts.ended;
        End(a);
        return true;
    });
}

void LogSounds() {
    Log("  sounds: %u set aside by loads (%u with data newer than the save), %u continued, %u ended; %u were already "
        "over, %u of them not repeated", g_counts.aside, g_counts.new_data, g_counts.continued, g_counts.ended,
        g_counts.over, g_counts.repeated);
    g_counts = {};
}

}  // namespace bsr
