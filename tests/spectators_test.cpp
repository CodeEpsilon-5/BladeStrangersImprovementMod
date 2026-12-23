// Runs src/extensions/rollback/spectators.cpp against the game's own code for recorded rounds and for the stream to
// spectators, taken from a decrypted game.exe (tools/unpack_steamstub31_x86.py). A fake fight
// records inputs, gets rolled back all the time, and records other ones. Checks that the stream
// ends up with exactly the inputs that count, and never sends one that could still change.
// Needs 32-bit Linux libraries: tests/spectators_test.sh <decrypted game.exe>.
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <asm/ldt.h>
#include <setjmp.h>
#include <signal.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <random>
#include <vector>

#include "../src/shared/addresses.h"
#include "../src/loader/known_session.h"
#include "../src/shared/log.h"
#include "../src/shared/match_session.h"
#include "../src/extensions/rollback/spectators.h"
#include "../src/extensions/rollback/state.h"

using namespace bsr;

namespace {

constexpr uintptr_t kBase = 0x400000;
constexpr uint32_t kDataStart = 0x5BC000, kDataEnd = 0x620000;  // the part of .data that matters here
bool g_verbose = false, g_outside = false;
int g_failures = 0;

template <class T>
T& At(uintptr_t a) { return *reinterpret_cast<T*>(a); }
uint32_t Address(const void* p) { return uint32_t(reinterpret_cast<uintptr_t>(p)); }
#define CHECK(x) \
    do { if (!(x)) { printf("line %d: %s is wrong\n", __LINE__, #x); if (++g_failures > 10) exit(1); } } while (0)

// --- What the game needs from Windows and from its engine.
__attribute__((stdcall)) void DoNothing(void*) {}
__attribute__((stdcall)) uint32_t Time() { return 1; }
void Missing() { puts("the game called an import that this test lacks"); abort(); }

// The saved heap: one arena, so a load can turn all of it back, its bookkeeping included.
uint8_t* g_arena;
constexpr uint32_t kArena = 24 << 20;
uint32_t& Used() { return At<uint32_t>(Address(g_arena)); }
std::map<uint32_t, uint32_t> g_outside_blocks;
__attribute__((thiscall)) void* HeapAlloc(void*, uint32_t size, uint32_t) {
    if (g_outside) {
        void* p = calloc(1, size + 16);
        g_outside_blocks[Address(p)] = size;
        return p;
    }
    void* p = g_arena + Used();
    Used() += (size + 15) & ~15u;
    if (Used() > kArena) { puts("arena full"); exit(1); }
    return p;
}
__attribute__((thiscall)) void HeapFree(void*, void* p) {
    if (g_outside_blocks.erase(Address(p))) free(p);
    else CHECK(p >= g_arena && p < g_arena + kArena);
}
__attribute__((thiscall)) bool HeapReady(void*) { return true; }
void* g_heap_vtable[] = {nullptr, reinterpret_cast<void*>(&HeapAlloc), reinterpret_cast<void*>(&HeapFree), nullptr,
                         nullptr, nullptr, reinterpret_cast<void*>(&HeapReady)};
void* g_heap[] = {g_heap_vtable};

// --- The game's objects. Only app and .data are part of the saves.
alignas(16) uint8_t g_app[0x1000], g_stream[0xA00], g_session[0x600], g_net[0x100], g_shared[0x40], g_worker[0x200],
    g_battle[0x300], g_match[0x20], g_match_object[0x1100];
uint32_t g_rounds[16], g_group[2], g_heaps[8];

void LoadGame(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    std::vector<uint8_t> file(16 << 20);
    file.resize(fread(file.data(), 1, file.size(), f));
    fclose(f);
    const uint8_t* pe = file.data() + At<uint32_t>(Address(file.data() + 0x3C));
    const uint32_t size = At<uint32_t>(Address(pe + 0x50));
    void* p = mmap(reinterpret_cast<void*>(kBase), size, PROT_READ | PROT_WRITE | PROT_EXEC,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != reinterpret_cast<void*>(kBase)) { perror("mmap"); exit(1); }
    const uint8_t* section = pe + 24 + At<uint16_t>(Address(pe + 20));
    for (int i = At<uint16_t>(Address(pe + 6)); i--; section += 40) {
        const auto* s = reinterpret_cast<const uint32_t*>(section);
        if (s[5] + s[4] <= file.size()) memcpy(reinterpret_cast<void*>(kBase + s[3]), file.data() + s[5], s[4]);
    }
    for (uint32_t slot = 0x44E000; slot < 0x44E500; slot += 4) At<uint32_t>(kBase + slot) = Address(reinterpret_cast<void*>(&Missing));
    for (uint32_t slot : {addr::kIatEnterCriticalSection, addr::kIatLeaveCriticalSection})
        At<uint32_t>(kBase + slot) = Address(reinterpret_cast<void*>(&DoNothing));
    At<uint32_t>(kBase + addr::kIatTimeGetTime) = Address(reinterpret_cast<void*>(&Time));

    // The game's functions keep their exception handlers in fs:[0].
    static uint32_t teb[1024];
    user_desc d = {};
    d.entry_number = unsigned(-1);
    d.base_addr = Address(teb);
    d.limit = sizeof(teb);
    d.seg_32bit = d.useable = 1;
    if (syscall(SYS_set_thread_area, &d)) { perror("set_thread_area"); exit(1); }
    asm volatile("movw %w0, %%fs" : : "r"(d.entry_number * 8 + 3));
}

void NewSession() {
    for (auto* m : {g_app, g_stream}) memset(m, 0, m == g_app ? sizeof(g_app) : sizeof(g_stream));
    Used() = 16;
    g_heaps[0] = 1;
    g_heaps[1] = g_heaps[2] = Address(g_heap);
    At<uint32_t>(kBase + addr::kHeapManagerPtr) = Address(g_heaps);
    // The pool of RMemBlock objects.
    uint32_t* pool = reinterpret_cast<uint32_t*>(kBase + 0x61DF68);
    memset(pool, 0, 0x40);
    pool[6] = 1, pool[8] = 1, pool[9] = 8, pool[10] = 0x18, pool[11] = 16, pool[14] = 8;
    At<uint32_t>(kBase + addr::kGameAppPtr) = Address(g_app);
    At<uint32_t>(kBase + addr::kNetPlayManagerPtr) = Address(g_stream);
    At<uint32_t>(kBase + addr::kNetPtr) = Address(g_net);
    At<uint32_t>(kBase + addr::kNetSharedPtr) = Address(g_shared);
    At<uint32_t>(kBase + addr::kBattleModePtr) = Address(g_battle);
    At<uint32_t>(Address(g_shared + 4)) = Address(g_worker);
    At<uint32_t>(Address(g_app + 0xC1C)) = At<uint32_t>(Address(g_app + 0xC20)) = Address(g_rounds);
    At<uint32_t>(Address(g_app + 0xC24)) = Address(g_rounds + 16);
    At<uint32_t>(Address(g_app + 0xC14)) = 1;
    At<uint32_t>(Address(g_app + addr::kMatchPointer)) = Address(g_match_object);
    At<uint32_t>(Address(g_match_object + 4)) = 1000;
    At<uint32_t>(Address(g_session + 4)) = 1000;
    g_group[0] = Address(g_session);
    At<uint32_t>(Address(g_stream + addr::kStreamSession)) = Address(g_group);
    for (int i = 0; i < 9; ++i) {
        uint32_t* list = reinterpret_cast<uint32_t*>(g_stream + 0x484 + 0x74 * i);
        list[0] = list[1] = 1;
    }
    uint32_t* list = reinterpret_cast<uint32_t*>(g_stream + 0x894);
    list[0] = list[1] = 1;
    reinterpret_cast<void(__attribute__((fastcall))*)(void*)>(kBase + 0x1A6FB0)(g_stream);
}

struct Entry {
    uint32_t data[5];
    bool operator==(const Entry&) const = default;
};
struct Save {
    std::vector<uint8_t> data, arena, app;
    int tick;
};
std::deque<Save> g_saves;
void MakeSave(int tick) {
    auto copy = [](const void* p, size_t n) { return std::vector<uint8_t>((const uint8_t*)p, (const uint8_t*)p + n); };
    g_saves.push_back({copy(reinterpret_cast<void*>(kBase + kDataStart), kDataEnd - kDataStart), copy(g_arena, Used()),
                       copy(g_app, sizeof(g_app)), tick});
    if (g_saves.size() > 8) g_saves.pop_front();
}
uint32_t g_kept = 0;  // a buffer in saved memory that loads leave alone, see NetworkMemoryProtect
constexpr uint32_t kKeptSize = addr::kStreamBufferHeader + 16384 * addr::kStreamInputSize;
void LoadSave() {
    std::vector<uint8_t> kept(kKeptSize);
    if (g_kept) memcpy(kept.data(), reinterpret_cast<void*>(uintptr_t(g_kept)), kKeptSize);
    const Save& s = g_saves.back();
    memcpy(reinterpret_cast<void*>(kBase + kDataStart), s.data.data(), s.data.size());
    memset(g_arena + s.arena.size(), 0xEE, Used() - s.arena.size());
    memcpy(g_arena, s.arena.data(), s.arena.size());
    // Like LoadFrame in state.cpp: only pointers into the saved heap go back.
    auto saved = [](uint32_t a) { return a - Address(g_arena) < kArena; };
    for (uint32_t i = 0; i < sizeof(g_app); i += 4) {
        const uint32_t was = At<uint32_t>(Address(s.app.data() + i));
        if (uint32_t& now = At<uint32_t>(Address(g_app + i)); saved(now) || saved(was)) now = was;
    }
    if (g_kept) memcpy(reinterpret_cast<void*>(uintptr_t(g_kept)), kept.data(), kept.size());
}

std::mt19937 g_random;
int Random(int n) { return int(g_random() % unsigned(n)); }

const uint8_t* Buffer() { return reinterpret_cast<const uint8_t*>(uintptr_t(At<uint32_t>(Address(g_stream + 0x8E8)))); }
uint32_t State() { return At<uint32_t>(Address(g_stream + addr::kStreamState)); }
uint32_t SentCount() { return *reinterpret_cast<uint32_t*>(uintptr_t(At<uint32_t>(Address(g_stream + addr::kStreamSent)))); }
void NativeStep() {
    ++At<uint32_t>(Address(g_session + 4));
    reinterpret_cast<void(__attribute__((thiscall))*)(void*, void*)>(kBase + addr::kStreamStep)(g_stream, g_session);
}

// One round: `native` ticks before rollback starts, inputs recorded from tick `first` on.
void PlayRound(int index, int native, int first, int length) {
    uint8_t header[0x58] = {};
    header[4] = 1;
    int round = reinterpret_cast<int(__attribute__((stdcall))*)(void*, uint32_t)>(kBase + 0x097BF0)(header, 3);
    CHECK(round == index);
    reinterpret_cast<void(__attribute__((thiscall))*)(void*, int)>(kBase + 0x1A7090)(g_stream, round);
    std::vector<Entry> truth[2];
    auto play = [&](int tick) {
        if (tick < first) return;
        for (int p = 0; p < 2; ++p) {
            Entry e = {{uint32_t(g_random()), uint32_t(tick), uint32_t(p), uint32_t(index), 0}};
            truth[p].resize(size_t(tick - first));
            truth[p].push_back(e);
            CHECK(reinterpret_cast<bool(__attribute__((stdcall))*)(int, void*, int)>(kBase + 0x097E80)(p, &e, 0));
        }
    };
    int tick = 0;
    for (; tick < native; ++tick) NativeStep(), play(tick);

    g_saves.clear();
    g_kept = Address(Buffer());
    if (!(g_kept - Address(g_arena) < kArena)) g_kept = 0;
    MakeSave(tick - 1);
    SpectatorsRoundStart();
    std::vector<RecordedInputs> recorded(size_t(native + length + 1));
    const int start = tick;
    constexpr int kFinal = 11;
    for (; tick < start + length; ++tick) {
        if (tick > start + kFinal && Random(3) == 0) {
            const int back = 1 + Random(8), to = tick - back;  // the last tick that stays
            while (g_saves.size() > 1 && g_saves.back().tick > to) g_saves.pop_back();
            LoadSave();
            // Up to `to` the same inputs again, then other ones.
            for (int t = g_saves.back().tick + 1; t < tick; ++t) {
                if (t <= to && t >= first) {
                    for (int p = 0; p < 2; ++p)
                        reinterpret_cast<bool(__attribute__((stdcall))*)(int, void*, int)>(kBase + 0x097E80)(
                            p, &truth[p][size_t(t - first)], 0);
                } else {
                    play(t);
                }
                recorded[size_t(t)] = RecordedSoFar();
            }
        }
        play(tick);
        recorded[size_t(tick)] = RecordedSoFar();
        CHECK(int(recorded[size_t(tick)].count[0]) == std::max(0, tick - first + 1));
        if (tick % 3 == 0) MakeSave(tick);
        const bool sending = State() >= 3;
        if (tick - kFinal >= start) SpectatorsSend(recorded[size_t(tick - kFinal)]);
        if (tick - kFinal >= first && tick - kFinal >= start && sending)
            CHECK(int(SentCount()) == tick - kFinal - first + 1);
    }
    CHECK(State() == (length > 300 ? 4u : 3u));
    // Before it goes back to the game's netcode, often right after a load.
    while (g_saves.size() > 1 && g_saves.back().tick >= tick - 5) g_saves.pop_back();
    LoadSave();
    for (int t = g_saves.back().tick + 1; t < tick; ++t)
        for (int p = 0; p < 2; ++p)
            reinterpret_cast<bool(__attribute__((stdcall))*)(int, void*, int)>(kBase + 0x097E80)(p, &truth[p][size_t(t - first)], 0);
    SpectatorsRoundEnd();
    for (int i = 0; i < 20; ++i, ++tick) NativeStep(), play(tick);
    reinterpret_cast<void (*)()>(kBase + 0x098020)();  // stop recording
    reinterpret_cast<void(__attribute__((fastcall))*)(void*)>(kBase + 0x1A70E0)(g_stream);  // and streaming
    const uint32_t* count = reinterpret_cast<uint32_t*>(uintptr_t(At<uint32_t>(Address(g_stream + addr::kStreamSent))));
    const uint8_t* buffer = Buffer();
    NativeStep();
    CHECK(State() == 0);
    CHECK(*count == truth[0].size());
    CHECK(At<uint32_t>(Address(buffer + 0x10)) == truth[0].size());
    const auto* sent = reinterpret_cast<const Entry*>(uintptr_t(At<uint32_t>(Address(buffer + 0xC))));
    int wrong = 0;
    for (size_t i = 0; i < truth[0].size(); ++i)
        for (int p = 0; p < 2; ++p) wrong += !(sent[2 * i + size_t(p)] == truth[p][i]);
    printf("round %d, %4d ticks, recorded from tick %3d, rollback from %2d: %zu inputs sent, %d wrong\n", index, length, first,
           native, truth[0].size(), wrong);
    CHECK(!wrong);
}

// The other player's goodbye, with one match or room in the game's list: does the game survive it,
// and does KnowsSession, which decides in late_messages.cpp whether the game gets to see it, agree?
sigjmp_buf g_after_crash;
void TestGoodbye(uint64_t about, uint64_t listed, bool survives) {
    NewSession();
    alignas(8) static uint8_t lobby[0x100], connection[0x10], details[0x20];
    uint32_t entry[2] = {Address(g_session), Address(lobby)};
    At<uint32_t>(Address(lobby + 4)) = 1000;
    At<uint64_t>(Address(lobby + addr::kSessionId)) = listed;
    At<uint32_t>(Address(connection + 4)) = 2;
    At<uint32_t>(Address(details + 0x18)) = 77;  // who left
    At<uint32_t>(Address(g_stream + addr::kSessionList)) = Address(entry);
    At<uint32_t>(Address(g_stream + addr::kSessionCount)) = 1;
    At<uint32_t>(Address(g_stream + 0x408)) = Address(connection);  // the game lets go of this one
    uint32_t event[5] = {addr::kEventDisconnected, 0, uint32_t(about), uint32_t(about >> 32), Address(details)};
    const bool known = KnowsSession(Address(g_stream), Address(event));
    signal(SIGSEGV, [](int) { siglongjmp(g_after_crash, 1); });
    bool crashed = true;
    if (!sigsetjmp(g_after_crash, 1)) {
        reinterpret_cast<void(__attribute__((thiscall))*)(void*, void*)>(kBase + addr::kOnConnection)(g_stream, event);
        crashed = false;
    }
    signal(SIGSEGV, SIG_DFL);
    printf("goodbye for a match that is %s the list: the game %s\n", listed == about ? "on" : "not on",
           crashed ? "crashes" : "handles it");
    CHECK(crashed == !survives);
    CHECK(known == survives);
    if (survives) CHECK(At<uint32_t>(Address(connection + 4)) == 1 && !At<uint32_t>(Address(g_stream + 0x408)));
}

}  // namespace

namespace bsr {
uintptr_t GameBase() { return kBase; }
void Log(const char* fmt, ...) {
    if (!g_verbose) return;
    va_list v;
    va_start(v, fmt);
    printf("   ");
    vprintf(fmt, v);
    puts("");
    va_end(v);
}
void AllocateOutsideSaves(bool on) { g_outside = on; }
std::optional<MatchSession> CurrentMatchSession() {
    MatchSession m;
    m.local_player = 0;
    m.spectators = 1;
    return m;
}
}  // namespace bsr

int main(int argc, char** argv) {
    if (argc < 2) return puts("usage: spectators_test <decrypted game.exe> [v]"), 1;
    g_verbose = argc > 2;
    LoadGame(argv[1]);
    void* arena = mmap(nullptr, kArena, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    g_arena = static_cast<uint8_t*>(arena);
    for (unsigned seed = 1; seed <= 3; ++seed) {
        g_random.seed(seed);
        NewSession();
        PlayRound(0, 5, 100, 900);  // like in the game: recording starts with the fight, after the intro
        PlayRound(1, 60, 20, 500);  // the stream was already open when the rollback started
        PlayRound(2, 5, 3, 120);
        PlayRound(3, 5, 5 + Random(30), 400);
        // The end of the session frees every buffer, once.
        CHECK(!g_outside_blocks.empty());
        reinterpret_cast<void(__attribute__((fastcall))*)(void*)>(kBase + 0x1A8280)(g_stream);
        CHECK(g_outside_blocks.empty());
        CHECK(int(At<uint32_t>(kBase + addr::kMemBlocksInUse)) >= 0);
        // The pool has to be in order: everything it gives out from here on is a different object.
        std::map<uint32_t, int> given;
        for (int i = 0; i < 200; ++i) {
            const uint32_t p = reinterpret_cast<uint32_t(__attribute__((fastcall))*)(uint32_t)>(kBase + 0x2A3FF0)(0x18);
            CHECK(p && ++given[p] == 1);
        }
    }
    TestGoodbye(0x186000012345678, 0x186000012345678, true);
    TestGoodbye(0x186000012345678, 0x186000087654321, false);
    puts(g_failures ? "FAILED" : "PASS");
    fflush(stdout);
    _exit(g_failures != 0);  // without destructors: they would use the changed fs
}
