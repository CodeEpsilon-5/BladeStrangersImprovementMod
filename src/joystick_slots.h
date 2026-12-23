#pragma once
#include <cstdint>

namespace bsr {

// Which of the system's joystick numbers each of the game's joystick numbers stands for.
// The game keeps using the number a controller had when it was first seen. After a controller
// is lost, the next one that turns up takes its place, whatever number the system gives it.
// `real` is always a permutation, so two game numbers never read the same system number.
class JoystickSlots {
public:
    static constexpr int kCount = 16;
    using Model = uint32_t;  // vendor and product id

    JoystickSlots() {
        for (int i = 0; i < kCount; ++i) slots_[i].real = i;
    }

    int Real(int game) const { return slots_[game].real; }
    bool Live(int game) const { return slots_[game].state == kLive; }
    bool Lost(int game) const { return slots_[game].state == kLost; }
    bool Revived(int game) const { return Live(game) && slots_[game].revived; }
    void SetModel(int game, Model m) { slots_[game].model = m; }

    bool AnyLost() const {
        for (const Slot& s : slots_)
            if (s.state == kLost) return true;
        return false;
    }

    // Is a controller in use under this system number?
    bool InUse(int real) const { return Live(Owner(real)); }

    // The game read this controller. Returns true if that shows it was just lost.
    bool OnRead(int game, bool ok) {
        Slot& s = slots_[game];
        if (ok && s.state == kNever) s.state = kLive;
        if (ok || s.state != kLive) return false;
        s.state = kLost;
        s.revived = false;
        return true;
    }

    // A controller answers under this system number. Returns the lost controller it replaces, or -1.
    int Offer(int real, Model model) {
        if (InUse(real)) return -1;
        int best = -1, best_score = -1;
        for (int g = 0; g < kCount; ++g) {
            if (!Lost(g)) continue;
            int score = (slots_[g].model == model ? 2 : 0) + (slots_[g].real == real ? 1 : 0);
            if (score > best_score) best = g, best_score = score;
        }
        if (best < 0) return -1;
        // Older Wine versions move the remaining controllers down when one is unplugged, so one
        // that is in use can show up a second time under the lost one's number.
        if (best_score < 2)
            for (const Slot& s : slots_)
                if (s.state == kLive && s.model == model) return -1;
        Slot& owner = slots_[Owner(real)];
        owner.real = slots_[best].real;
        slots_[best].real = real;
        slots_[best].model = model;
        slots_[best].state = kLive;
        slots_[best].revived = true;
        return best;
    }

private:
    enum State { kNever, kLive, kLost };
    struct Slot {
        int real = 0;
        State state = kNever;
        bool revived = false;  // has been lost before
        Model model = 0;
    };
    int Owner(int real) const {
        for (int g = 0; g < kCount; ++g)
            if (slots_[g].real == real) return g;
        return 0;  // can't happen
    }
    Slot slots_[kCount];
};

}  // namespace bsr
