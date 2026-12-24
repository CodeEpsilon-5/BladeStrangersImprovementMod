#pragma once
#include <algorithm>
#include <array>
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
        for (int i = 0; i < kCount; ++i) { At(i).real = i; }
    }

    [[nodiscard]] auto Real(int game) const -> int { return At(game).real; }
    [[nodiscard]] auto Live(int game) const -> bool { return At(game).state == kLive; }
    [[nodiscard]] auto Lost(int game) const -> bool { return At(game).state == kLost; }
    [[nodiscard]] auto Revived(int game) const -> bool { return Live(game) && At(game).revived; }
    void SetModel(int game, Model model) { At(game).model = model; }

    [[nodiscard]] auto AnyLost() const -> bool {
        return std::ranges::any_of(slots_, [](const Slot& slot) { return slot.state == kLost; });
    }

    // Is a controller in use under this system number?
    [[nodiscard]] auto InUse(int real) const -> bool { return Live(Owner(real)); }

    // The game read this controller. Returns true if that shows it was just lost.
    auto OnRead(int game, bool answered) -> bool {
        Slot& slot = At(game);
        if (answered && slot.state == kNever) { slot.state = kLive; }
        if (answered || slot.state != kLive) { return false; }
        slot.state = kLost;
        slot.revived = false;
        return true;
    }

    // A controller answers under this system number. Returns the lost controller it replaces, or -1.
    auto Offer(int real, Model model) -> int {
        if (InUse(real)) { return -1; }
        int best = -1;
        int best_score = -1;
        for (int game = 0; game < kCount; ++game) {
            if (!Lost(game)) { continue; }
            int score = (At(game).model == model ? 2 : 0) + (At(game).real == real ? 1 : 0);
            if (score > best_score) { best = game, best_score = score; }
        }
        if (best < 0) { return -1; }
        // Older Wine versions move the remaining controllers down when one is unplugged, so one
        // that is in use can show up a second time under the lost one's number.
        if (best_score < 2) {
            for (const Slot& slot : slots_) {
                if (slot.state == kLive && slot.model == model) { return -1; }
            }
        }
        Slot& owner = At(Owner(real));
        owner.real = At(best).real;
        At(best).real = real;
        At(best).model = model;
        At(best).state = kLive;
        At(best).revived = true;
        return best;
    }

private:
    enum State : uint8_t { kNever, kLive, kLost };
    struct Slot {
        int real = 0;
        State state = kNever;
        bool revived = false;  // has been lost before
        Model model = 0;
    };
    auto At(int game) -> Slot& { return slots_[size_t(game)]; }
    [[nodiscard]] auto At(int game) const -> const Slot& { return slots_[size_t(game)]; }
    [[nodiscard]] auto Owner(int real) const -> int {
        for (int game = 0; game < kCount; ++game) {
            if (At(game).real == real) { return game; }
        }
        return 0;  // can't happen
    }
    std::array<Slot, kCount> slots_;
};

}  // namespace bsr
