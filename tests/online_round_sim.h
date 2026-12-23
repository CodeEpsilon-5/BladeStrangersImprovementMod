// Shared by the two halves of the online round test; see online_round_test.cpp.
#pragma once
#include <cstdint>
#include <cstddef>
#include <random>
#include <vector>

struct InFlight {
    double at;
    int to;
    uint32_t round;
    bool refuse;
    std::vector<uint8_t> data;
};
struct Fight {
    uint32_t rng = 1, x[2] = {100, 200}, hp = 1000, ticks = 0, request = 0;
};
struct Scenario {
    const char* name;
    double latency = 15, jitter = 3, loss = 0.01;
    int delay[2] = {2, 2}, window[2] = {7, 7};
    double skew = 10;      // ms by which player 2 starts later
    double speed = 1.0;    // of player 2's PC
    double hitch = 0;      // chance per tick that a PC stops for 60 ms
    bool change_delay = false, refuse = false;
    double busy = 0;       // how often the network thread is in the way of a save
    int cut_after = 0;     // ticks after which the connection dies
};
extern double g_clock_ms;
extern std::vector<InFlight> g_wire;
extern Scenario g_now;
extern bool g_verbose;
double Random();

// One player's PC, running its own copy of online_round.cpp.
struct Pc {
    void (*start)(uint32_t round_id);
    void (*frame)();      // what TickHook does
    bool (*running)();
    Fight* fight;
    int* native_ticks;    // played with the game's own netcode, before and after
    int* waits;
    Fight* at_handover;
    bool (*gives_up)();   // the mod makes the game's own netcode report a connection error
};
Pc MakePc0();
Pc MakePc1();
