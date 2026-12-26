#include "key.h"

#include <windows.h>

namespace bsr {

auto Key::Pressed(bool in_front, bool repeat) -> bool {
    constexpr int kHeldLong = 20;  // frames
    constexpr int kRepeatEvery = 4;
    // Two sources, because GetAsyncKeyState alone sometimes stops reporting under Proton.
    const bool down = in_front && (GetAsyncKeyState(m_code) < 0 || GetKeyState(m_code) < 0);
    m_held = down ? m_held + 1 : 0;
    return m_held == 1 || (repeat && m_held >= kHeldLong && m_held % kRepeatEvery == 0);
}

auto GameIsInFront() -> bool {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

}  // namespace bsr
