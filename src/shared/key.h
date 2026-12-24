#pragma once

namespace bsr {

// A key of the keyboard, for extensions. The menu has F1, and the test builds of the rollback have F3 to F9.
class Key {
public:
    explicit Key(int code) : m_code(code) {}
    // Whether it went down since the last call. Call it once per frame.
    // `repeat`: also counts again and again while it is held.
    auto Pressed(bool in_front, bool repeat = false) -> bool;

private:
    int m_code;
    int m_held = 0;
};

// Whether the player is in the game's window, and not in another program.
auto GameIsInFront() -> bool;

}  // namespace bsr
