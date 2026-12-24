#include "keys.h"

#include <windows.h>

namespace bsr {
namespace {

// The test builds of the rollback have F3 to F9, and the menu has F1.
class Key {
public:
    explicit Key(int code) : m_code(code) {}
    // `repeat`: also counts again and again while it is held.
    auto Pressed(bool in_front, bool repeat = false) -> bool {
        constexpr int kHeldLong = 20;  // frames
        constexpr int kRepeatEvery = 4;
        // Two sources, because GetAsyncKeyState alone sometimes stops reporting under Proton.
        const bool down = in_front && (GetAsyncKeyState(m_code) < 0 || GetKeyState(m_code) < 0);
        m_held = down ? m_held + 1 : 0;
        return m_held == 1 || (repeat && m_held >= kHeldLong && m_held % kRepeatEvery == 0);
    }

private:
    int m_code;
    int m_held = 0;
};

auto GameIsInFront() -> bool {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

}  // namespace

auto ReadTrainingKeys() -> TrainingKeys {
    static Key save(VK_INSERT);
    static Key load(VK_DELETE);
    static Key pause(VK_HOME);
    static Key step(VK_END);
    static Key boxes(VK_PRIOR);
    static Key meter(VK_NEXT);
    const bool in_front = GameIsInFront();
    return {
        .save = save.Pressed(in_front),
        .load = load.Pressed(in_front),
        .pause = pause.Pressed(in_front),
        .step = step.Pressed(in_front, true),
        .boxes = boxes.Pressed(in_front),
        .meter = meter.Pressed(in_front),
    };
}

}  // namespace bsr
