#include "spectators.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>

#include "addresses.h"
#include "log.h"
#include "match_session.h"
#include "pointer.h"
#include "state.h"

namespace bsr {
namespace {

template <class T>
auto At(uintptr_t address) -> T& { return *AsPointer<T*>(address); }
auto Pointer(uintptr_t address) -> uintptr_t { return At<uint32_t>(address); }

auto Stream() -> uintptr_t { return Pointer(Rva(addr::kNetPlayManagerPtr)); }
auto App() -> uintptr_t { return Pointer(Rva(addr::kGameAppPtr)); }

// The recorded round that is being sent, or 0.
auto SentRound() -> uintptr_t {
    const uintptr_t stream = Stream();
    const uintptr_t app = App();
    if (stream == 0 || app == 0) { return 0; }
    const int32_t index = At<int32_t>(stream + addr::kStreamRound);
    const uintptr_t rounds = Pointer(app + addr::kReplayRounds);
    const int32_t count = int32_t(Pointer(app + addr::kReplayRounds + 4) - rounds) / 4;
    return index < 0 || index >= count ? 0 : Pointer(rounds + (4 * uint32_t(index)));
}

class Lock {
public:
    explicit Lock(uintptr_t address) : section_(&At<CRITICAL_SECTION>(address)) { EnterCriticalSection(section_); }
    ~Lock() { LeaveCriticalSection(section_); }
    Lock(const Lock&) = delete;
    auto operator=(const Lock&) -> Lock& = delete;

private:
    CRITICAL_SECTION* section_;
};

bool g_sending = false;  // someone is watching this round
bool g_failed = false;
int32_t g_round = -1;
// Where the game was in reading the recording. A load turns that back with the rest of the fight,
// but not what has been sent, because the network thread works with that.
std::array<uint32_t, 2> g_read = {};
uint32_t g_new_buffers = 0;

struct Sent {
    uint32_t inputs = 0, ticks = 0, most_waiting = 0;
} g_sent;

void Fail(const char* why) {
    if (!g_failed) { Log("spectators: %s, so they get no more inputs until the round is over", why); }
    g_failed = true;
}

// Brings the reading position in line with what was sent before the load.
void RestorePosition() {
    const uintptr_t stream = Stream();
    const uintptr_t app = App();
    const uintptr_t round = SentRound();
    if (round == 0) { return; }
    const uint32_t state = At<uint32_t>(stream + addr::kStreamState);
    if (g_round != At<int32_t>(stream + addr::kStreamRound) || state < addr::kStreamOpening) { return; }
    if (Pointer(app + addr::kReplayReading) != round) {
        AsPointer<bool(__stdcall*)(int32_t, void*)>(Rva(addr::kReplayOpen))(g_round, nullptr);
    }
    if (state > addr::kStreamOpening && (At<uint32_t>(round + addr::kRoundFlags) & addr::kRoundBeingRead) == 0) {
        AsPointer<bool(__cdecl*)()>(Rva(addr::kReplayStartReading))();
    }
    for (uint32_t player = 0; player < 2; ++player) {
        while (At<uint32_t>(round + addr::kRoundRead + (4 * player)) < g_read[player]) {
            if (!AsPointer<bool(__stdcall*)(uint32_t)>(Rva(addr::kReplayNext))(player)) {
                Fail("the recording is too short");
                return;
            }
        }
    }
}

void RememberPosition() {
    const uintptr_t round = SentRound();
    g_round = round != 0 ? At<int32_t>(Stream() + addr::kStreamRound) : -1;
    for (uint32_t player = 0; player < 2; ++player) {
        g_read[player] = round != 0 ? At<uint32_t>(round + addr::kRoundRead + (4 * player)) : 0;
    }
}

// The buffer itself was made outside of the saved memory, but the small object that owns it comes
// from a pool inside: after a load, the pool would give it to someone else. So the buffer gets an
// owner of our own instead. When the game drops that one, the pool keeps it for later use.
void KeepBufferOwner(uintptr_t buffer) {
    constexpr uint32_t kSize = 0x18;
    constexpr uint32_t kSlack = 64;  // the pool writes its link next to the object
    const uintptr_t owner = Pointer(buffer + addr::kStreamBufferOwner);
    auto* memory = new uint8_t[kSize + (2 * kSlack)]();
    std::memcpy(memory + kSlack, AsPointer<void*>(owner), kSize);
    At<uint32_t>(buffer + addr::kStreamBufferOwner) = uint32_t(reinterpret_cast<uintptr_t>(memory + kSlack));
    AsPointer<void(__fastcall*)(uintptr_t)>(Rva(addr::kMemBlockDelete))(owner);
    ++g_new_buffers;
}

void StreamStep(uintptr_t stream, uintptr_t session) {
    {
        Lock references(Rva(addr::kRefCountLock));
        ++At<uint32_t>(session + 4);  // the call gives this one back
    }
    const uint32_t buffer = At<uint32_t>(stream + addr::kStreamBuffer);
    AllocateOutsideSaves(true);
    AsPointer<void(__fastcall*)(uintptr_t, void*, uintptr_t)>(Rva(addr::kStreamStep))(stream, nullptr, session);
    AllocateOutsideSaves(false);
    const uint32_t now = At<uint32_t>(stream + addr::kStreamBuffer);
    if (now != 0 && now != buffer) { KeepBufferOwner(now); }
}

}  // namespace

auto RecordedSoFar() -> RecordedInputs {
    RecordedInputs inputs;
    if (const uintptr_t round = g_sending ? SentRound() : 0) {
        for (uint32_t player = 0; player < 2; ++player) {
            inputs.count[player] = At<uint32_t>(round + addr::kRoundRecorded + (4 * player));
        }
    }
    return inputs;
}

void SpectatorsRoundStart() {
    const auto match = CurrentMatchSession();
    g_sending = match && match->spectators > 0 && Stream() != 0;
    g_failed = false;
    g_sent = {};
    RememberPosition();
    if (g_sending) {
        Log("spectators: %d watching; stream of round %d is in state %u", match->spectators, g_round,
            At<uint32_t>(Stream() + addr::kStreamState));
    }
}

void SpectatorsSend(const RecordedInputs& final) {
    if (!g_sending || g_failed || final.count[0] == 0 || final.count[1] == 0) { return; }
    const uintptr_t round = SentRound();
    const uintptr_t stream = Stream();
    if (round == 0 || stream == 0) { return; }
    const uintptr_t shared = Pointer(Rva(addr::kNetSharedPtr));
    const uintptr_t worker = shared != 0 ? Pointer(shared + 4) : 0;
    const uintptr_t group = Pointer(stream + addr::kStreamSession);
    const uintptr_t session = group != 0 ? Pointer(group) : 0;
    if (worker == 0 || session == 0) { return; }
    // The same locks in the same order as in the game's own netcode.
    Lock outer(worker + addr::kNetWorkerLock);
    Lock inner(stream + addr::kStreamLock);
    const uint32_t state = At<uint32_t>(stream + addr::kStreamState);
    if (state < addr::kStreamStart || state > addr::kStreamSending) {
        return;  // it hasn't begun, or is over
    }
    if (g_round != At<int32_t>(stream + addr::kStreamRound)) { RememberPosition(); }
    RestorePosition();
    if (g_failed) { return; }

    auto& recorded = At<RecordedInputs>(round + addr::kRoundRecorded);
    const RecordedInputs all = recorded;
    for (uint32_t player = 0; player < 2; ++player) {
        recorded.count[player] = std::min(all.count[player], final.count[player]);
    }
    StreamStep(stream, session);
    recorded = all;
    RememberPosition();

    const uint32_t now = At<uint32_t>(stream + addr::kStreamState);
    if (now != state) { Log("spectators: stream state %u, %u inputs recorded", now, all.count[0]); }
    if (now >= addr::kStreamReading) { g_sent.inputs = *AsPointer<uint32_t*>(Pointer(stream + addr::kStreamSent)); }
    g_sent.most_waiting = std::max(g_sent.most_waiting, all.count[0] - std::min(all.count[0], g_sent.inputs));
    ++g_sent.ticks;
}

void SpectatorsRoundEnd() {
    if (!g_sending) { return; }
    const uintptr_t round = SentRound();
    RestorePosition();
    if (round != 0) {
        Log("spectators: got %u of %u inputs during the round, at most %u behind; stream state %u%s", g_sent.inputs,
            At<uint32_t>(round + addr::kRoundRecorded), g_sent.most_waiting, At<uint32_t>(Stream() + addr::kStreamState),
            g_failed ? "; FAILED" : "");
    }
    // The pool will take these back without ever having given them out.
    At<uint32_t>(Rva(addr::kMemBlocksInUse)) += g_new_buffers;
    g_new_buffers = 0;
    g_sending = false;
}

void SpectatorsWatch() {
    static int32_t round = -1;
    static uint32_t ticks = 0;
    static uint32_t waits = 0;
    static uint32_t least = ~0U;
    static uint32_t most = 0;
    const uintptr_t stream = Stream();
    const uintptr_t net = Pointer(Rva(addr::kNetPtr));
    const auto match = CurrentMatchSession();
    const bool playing = stream != 0 && App() != 0 && match && match->local_player < 0 &&
                         Pointer(App() + addr::kReplayReading) != 0 &&
                         At<uint32_t>(stream + addr::kStreamState) >= addr::kStreamReading &&
                         At<uint32_t>(stream + addr::kStreamState) <= addr::kStreamSending;
    const int32_t now = playing ? At<int32_t>(stream + addr::kStreamRound) : -1;
    if (now != round) {
        if (round >= 0) {
            Log("spectators: watched round %d for %u ticks, waited on %u; %u to %u inputs ahead", round, ticks, waits,
                least == ~0U ? 0 : least, most);
        }
        if (now >= 0) { Log("spectators: watching round %d", now); }
        round = now;
        ticks = waits = most = 0;
        least = ~0U;
    }
    if (!playing) { return; }
    ++ticks;
    waits += static_cast<uint32_t>(At<uint8_t>(net + addr::kNetPlaybackWaits) != 0);
    const uint32_t got = *AsPointer<uint32_t*>(Pointer(stream + addr::kStreamSent));
    const uint32_t played = At<uint32_t>(Pointer(App() + addr::kReplayReading) + addr::kRoundRead);
    const uint32_t ahead = got - std::min(got, played);
    least = std::min(least, ahead);
    most = std::max(most, ahead);
}

}  // namespace bsr
