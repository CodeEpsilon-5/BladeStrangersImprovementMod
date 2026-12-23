// Plays rounds of a small fake game between two copies of src/extensions/rollback/online_round.cpp and the real
// GekkoNet, over a simulated bad connection, and checks that both copies give control back on
// the same tick in the same state. The clock is simulated too, so this takes a few seconds.
// Run it on 64-bit Linux with tests/online_round_test.sh.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "online_round_sim.h"

double g_clock_ms = 100000;  // everyone's clock, GekkoNet's too
namespace std::chrono::_V2 {
steady_clock::time_point steady_clock::now() noexcept { return time_point(nanoseconds(int64_t(g_clock_ms * 1e6))); }
system_clock::time_point system_clock::now() noexcept {
    return time_point(duration_cast<duration>(nanoseconds(int64_t(g_clock_ms * 1e6))));
}
}

std::vector<InFlight> g_wire;
Scenario g_now;
bool g_verbose = false;
static std::mt19937 g_random;
double Random() { return double(g_random()) / 4294967296.0; }

static bool Play(Pc (&pc)[2], uint32_t seed) {
    g_random.seed(seed);
    g_wire.clear();
    const double begin = g_clock_ms, frame[2] = {1000.0 / 60, 1000.0 / 60 / g_now.speed};
    double next[2] = {begin, begin + g_now.skew};
    bool started[2] = {}, done[2] = {};
    double done_at = 0;
    while (g_clock_ms < begin + 200000) {
        int who = next[0] <= next[1] ? 0 : 1;
        g_clock_ms = std::max(g_clock_ms, next[who]);
        next[who] += frame[who];
        if (Random() < g_now.hitch) next[who] += 60;
        if (g_now.refuse && who == 1) {  // doesn't take part, and says so
            for (size_t i = 0; i < g_wire.size(); ++i)
                if (g_wire[i].to == 1) g_wire.push_back({g_clock_ms + g_now.latency, 0, g_wire[i].round, true, {}}), g_wire[i].to = -1;
            continue;
        }
        if (!started[who]) pc[who].start(seed), started[who] = true;
        pc[who].frame();
        if (started[who] && !pc[who].running() && !done[who]) done[who] = true, done_at = g_clock_ms;
        if ((done[0] && (done[1] || g_now.refuse)) && g_clock_ms > done_at + 100) break;
    }
    if (g_now.refuse) {
        bool ok = done[0] && pc[0].fight->ticks == 0 && done_at - begin < 1000 && !pc[0].gives_up();
        printf("%-34s %s: fell back after %.0f ms\n", g_now.name, ok ? "ok" : "FAILED", done_at - begin);
        return ok;
    }
    Fight &a = *pc[0].at_handover, &b = *pc[1].at_handover;
    bool same = std::memcmp(&a, &b, sizeof(Fight)) == 0;
    bool ok = done[0] && done[1] && (same || g_now.cut_after) && (a.hp == 0 || g_now.cut_after) &&
              pc[0].gives_up() == (g_now.cut_after > 0) && pc[1].gives_up() == (g_now.cut_after > 0);
    printf("%-34s %s: %u and %u ticks, %d and %d waits, %s state\n", g_now.name, ok ? "ok" : "FAILED", a.ticks, b.ticks,
           *pc[0].waits, *pc[1].waits, same ? "same" : "different");
    return ok;
}

int main(int argc, char** argv) {
    g_verbose = argc > 1;
    Pc pc[2] = {MakePc0(), MakePc1()};
    const Scenario all[] = {
        {.name = "good connection"},
        {.name = "no delay", .delay = {0, 0}},
        {.name = "different delays", .latency = 40, .delay = {0, 8}},
        {.name = "delays change all the time", .latency = 30, .change_delay = true},
        {.name = "far away", .latency = 90, .jitter = 20, .loss = 0.05},
        {.name = "very bad", .latency = 60, .jitter = 60, .loss = 0.25, .hitch = 0.01},
        {.name = "saves often put off", .latency = 60, .jitter = 30, .loss = 0.1, .busy = 0.6},
        {.name = "different rollback limits", .latency = 40, .window = {2, 7}},
        {.name = "late start", .skew = 900},
        {.name = "player 2 runs 1% fast", .speed = 1.01},
        {.name = "player 2 runs 2% slow, hitches", .speed = 0.98, .hitch = 0.02},
        {.name = "other side refuses", .refuse = true},
        {.name = "connection dies", .cut_after = 600},
    };
    bool ok = true;
    for (uint32_t round = 1; round <= (g_verbose ? 1 : 10); ++round)
        for (const Scenario& s : all) {
            g_now = s;
            ok &= Play(pc, round * 1000 + uint32_t(&s - all));
        }
    puts(ok ? "PASS" : "FAILED");
    return !ok;
}
