#include "../src/loader/joystick_slots.h"

#include <cstdio>
#include <cstdlib>
#include <random>

using bsr::JoystickSlots;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

void Plug(JoystickSlots& s, int game, uint32_t model) { s.OnRead(game, true); s.SetModel(game, model); }
void CheckPermutation(const JoystickSlots& s) {
    unsigned seen = 0;
    for (int g = 0; g < 16; ++g) seen |= 1u << s.Real(g);
    CHECK(seen == 0xFFFF);
}

int main() {
    {  // back under the same number, and again
        JoystickSlots s; Plug(s, 0, 7);
        for (int i = 0; i < 3; ++i) {
            CHECK(s.OnRead(0, false)); CHECK(!s.OnRead(0, false)); CHECK(s.AnyLost());
            CHECK(s.Offer(0, 7) == 0); CHECK(s.Real(0) == 0 && s.Revived(0) && !s.AnyLost());
        }
    }
    {  // back under another number, then back to the first
        JoystickSlots s; Plug(s, 0, 7); s.OnRead(0, false);
        CHECK(s.Offer(1, 7) == 0); CHECK(s.Real(0) == 1 && s.Real(1) == 0);
        CHECK(!s.OnRead(1, false)); CHECK(!s.AnyLost());  // the number it left was never in use
        s.OnRead(0, false); CHECK(s.Offer(0, 7) == 0); CHECK(s.Real(0) == 0);
        CheckPermutation(s);
    }
    {  // a different controller replaces it; nothing is taken when nothing is lost
        JoystickSlots s; Plug(s, 0, 7); CHECK(s.Offer(3, 9) == -1);
        s.OnRead(0, false); CHECK(s.Offer(3, 9) == 0);
    }
    {  // the other player's controller is never taken, also not when it shows up twice
        JoystickSlots s; Plug(s, 0, 7); Plug(s, 1, 9); s.OnRead(0, false);
        CHECK(s.Offer(1, 9) == -1); CHECK(s.Offer(0, 9) == -1); CHECK(s.Offer(2, 7) == 0);
        CHECK(s.Real(1) == 1);
    }
    {  // both lost, back in the other order: each gets its own model
        JoystickSlots s; Plug(s, 0, 7); Plug(s, 1, 9); s.OnRead(0, false); s.OnRead(1, false);
        CHECK(s.Offer(0, 9) == 1); CHECK(s.Offer(1, 7) == 0); CheckPermutation(s);
    }
    std::mt19937 rng(1);
    for (int round = 0; round < 2000; ++round) {
        JoystickSlots s;
        for (int i = 0; i < 200; ++i) {
            int n = rng() % 16;
            if (rng() % 2) { if (!s.Lost(n)) s.OnRead(n, rng() % 2); }
            else { bool used = s.InUse(n); int g = s.Offer(n, rng() % 3); CHECK(!(used && g >= 0)); if (g >= 0) CHECK(s.Real(g) == n && s.Live(g)); }
            CheckPermutation(s);
        }
    }
    puts("joystick slots: ok");
}
