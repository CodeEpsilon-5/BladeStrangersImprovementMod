// One player's PC for online_round_test.cpp: the real src/extensions/rollback/online_round.cpp and a small fake game
// behind it. Built twice, with -DWHO=0 -Dbsr=bsr_0 and -DWHO=1 -Dbsr=bsr_1.
#include <sys/mman.h>

#include <cstdarg>
#include <cstdio>
#include <deque>

#include "../src/extensions/rollback/online_round.cpp"
#include "online_round_sim.h"

namespace {
uint8_t* g_game;  // stands in for game.exe; below 4 GB, because the game's pointers are 32 bits
constexpr uint32_t kNet = 0x700000, kCommon = 0x708000, kApp = 0x710000, kBattle = 0x720000, kInputs = 0x740000,
                   kDevice = 0x741000, kReturn = 0x750000, kSize = 0x760000;
Fight g_fight, g_at_handover;
struct Save { Fight fight; uint32_t request; };
std::deque<Save> g_saves;
int g_native = 0, g_waited = 0;
uint32_t g_held = 0;
std::vector<uint32_t> g_recorded, g_shown;  // of both players per tick: the newest version, and what spectators got
uint32_t& At32(uint32_t offset) { return *reinterpret_cast<uint32_t*>(g_game + offset); }
uint32_t Address(uint32_t offset) { return uint32_t(reinterpret_cast<uintptr_t>(g_game + offset)); }
}  // namespace

namespace bsr {
RollbackSettings g_rollback_settings;
uintptr_t GameBase() { return reinterpret_cast<uintptr_t>(g_game); }
void Log(const char* fmt, ...) {
    if (!g_verbose) return;
    va_list v;
    va_start(v, fmt);
    printf("   [player %d] ", WHO + 1);
    vprintf(fmt, v);
    puts("");
    va_end(v);
}
double NowMs() { return g_clock_ms; }
void SetVerbose(bool) {}
void LogSounds() {}
void LogTextures() {}
void NetworkMemoryProtect() {}
void NetworkMemoryRelease() {}
void NetworkMemoryLog() {}
void ForgetSaves() { g_saves.clear(); }
void SaveState(size_t keep) {
    g_saves.push_back({g_fight, At32(kCommon + addr::kNetRequest)});
    while (g_saves.size() > keep) g_saves.pop_front();
}
bool TrySaveState(size_t keep) {
    if (Random() < g_now.busy) return false;
    SaveState(keep);
    return true;
}
double LastNetworkWaitMs() { return 0; }
DirtyStats LastDirtyStats() { return {}; }
void LogMemoryUse() {}
auto LastLoadParts() -> LoadParts { return {}; }
bool LoadState(size_t back) {
    if (back >= g_saves.size()) return false;
    g_saves.resize(g_saves.size() - back);
    g_fight = g_saves.back().fight;
    At32(kCommon + addr::kNetRequest) = g_saves.back().request;
    return true;
}
RecordedInputs RecordedSoFar() { return {{g_fight.ticks, g_fight.ticks}}; }
void SpectatorsRoundStart() { g_shown.clear(); }
void SpectatorsSend(const RecordedInputs& final) {
    if (final.count[0] > g_fight.ticks || final.count[0] < g_shown.size()) { puts("sent more than there is"); exit(1); }
    g_shown.assign(g_recorded.begin(), g_recorded.begin() + final.count[0]);
    static std::vector<uint32_t> before;
    if (g_shown.size() < before.size()) before.clear();  // a new round
    if (!std::equal(before.begin(), before.end(), g_shown.begin())) { puts("spectators got an input that changed later"); exit(1); }
    before = g_shown;
}
void SpectatorsRoundEnd() {
    if (g_fight.ticks > 100 && g_fight.ticks - g_shown.size() > 20) { puts("spectators are too far behind"); exit(1); }
}
void InputsForce(const PlayerButtons&, TickInputs&, bool) {}
void InputsLive() {}
Buttons ReadLiveButtons(uintptr_t, uintptr_t) { return {g_held, 0, 0}; }
uint32_t FightChecksum() {
    uint32_t h = 7;
    for (uint32_t w : {g_fight.rng, g_fight.x[0], g_fight.x[1], g_fight.hp, g_fight.ticks}) h = (h ^ w) * 16777619u;
    return h;
}
void SendToPeer(uint64_t, uint32_t round, const void* data, uint32_t size) {
    if (Random() < g_now.loss || (g_now.cut_after && int(g_fight.ticks) > g_now.cut_after)) return;
    auto* p = static_cast<const uint8_t*>(data);
    g_wire.push_back({g_clock_ms + g_now.latency + Random() * g_now.jitter, 1 - WHO, round, false, {p, p + size}});
}
void ReceiveFromPeer(uint64_t) {
    for (size_t i = 0; i < g_wire.size();) {
        if (g_wire[i].to != WHO || g_wire[i].at > g_clock_ms) { ++i; continue; }
        InFlight m = g_wire[i];
        g_wire.erase(g_wire.begin() + long(i));
        m.refuse ? OnlineRoundRefused(m.round) : OnlineRoundPacket(m.round, m.data.data(), uint32_t(m.data.size()));
    }
}
}  // namespace bsr

namespace {
void PlayTick() {
    g_recorded.resize(g_fight.ticks);
    g_recorded.push_back(0);
    for (uint32_t p = 0; p < 2; ++p) {
        uint32_t held = At32(kNet + bsr::addr::kNetDevices + bsr::addr::kNetDeviceSize * p + bsr::addr::kNetDeviceRaw);
        g_fight.x[p] = g_fight.x[p] * 31 + held;
        g_recorded.back() = g_recorded.back() << 16 | held;
        if (held) g_fight.rng = g_fight.rng * 1103515245u + held + p;
    }
    ++g_fight.ticks;
    // The round ends depending on the inputs, so a wrong prediction can end it by mistake.
    if (g_fight.hp && (g_fight.rng >> 16) % 5 == 0) --g_fight.hp;
    if (!g_fight.hp) At32(kCommon + bsr::addr::kNetRequest) = 0x11;
}

void Frame() {
    if (Random() < 0.15) g_held = uint32_t(Random() * 0x8000);
    if (g_now.change_delay && g_fight.ticks % 200 == 199) bsr::g_rollback_settings.input_delay = int(Random() * 9);
    if (!bsr::OnlineRoundRunning()) {
        bsr::OnlineRoundIdle();
        bsr::OnlineRoundBeforeNativeTick();
        ++g_native;
        return;
    }
    int calls = 0;
    bsr::OnlineRoundTick([&] {
        ++calls;
        if (!bsr::OnlineRoundRunning()) { ++g_native; g_at_handover = g_fight; }
        else if (bsr::OnlineRoundMayTick()) PlayTick();
        else ++g_waited;
    });
    if (!bsr::OnlineRoundRunning()) g_at_handover = g_fight;
    if (!calls) { puts("no tick was run"); exit(1); }
}

uint16_t& WaitedTicks() { return reinterpret_cast<uint16_t&>(g_game[kNet + bsr::addr::kNetWaitedTicks]); }
bool GivesUp() { return WaitedTicks() > bsr::addr::kNetWaitedTooLong; }

void Start(uint32_t round_id) {
    using namespace bsr;
    if (!g_game) {
        void* p = mmap(nullptr, kSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        if (p == MAP_FAILED) { perror("mmap"); exit(1); }
        g_game = static_cast<uint8_t*>(p);
        At32(addr::kNetPtr) = Address(kNet);
        At32(kNet) = Address(kCommon);
        At32(addr::kGameAppPtr) = Address(kApp);
        At32(kApp + addr::kAppBattle) = Address(kBattle);
        At32(addr::kInputManagerPtr) = Address(kInputs);
        At32(kInputs + addr::kInputPlayersOffset) = Address(kDevice);
        g_game[kReturn] = g_game[addr::kUpdateDevice] = 0xC3;  // ret
        At32(addr::kIatTimeGetTime) = Address(kReturn);
        for (uint32_t i = 0; i < 15; ++i) At32(addr::kNetButtonTable + 4 * i) = 1u << i;
        g_game[kNet + addr::kNetSession] = g_game[kNet + addr::kNetExchanging] = 1;
    }
    At32(kCommon + addr::kNetRequest) = 0;
    WaitedTicks() = 0;
    g_fight = Fight();
    g_native = g_waited = 0;
    g_held = 0;
    g_rollback_settings.input_delay = g_now.delay[WHO];
    g_rollback_settings.max_rollback = g_now.window[WHO];
    OnlineRoundStart({uint64_t(100 + 1 - WHO), WHO, round_id});
}
}  // namespace

#define NAME2(n) MakePc##n
#define NAME(n) NAME2(n)
Pc NAME(WHO)() { return {&Start, &Frame, &bsr::OnlineRoundRunning, &g_fight, &g_native, &g_waited, &g_at_handover, &GivesUp}; }
