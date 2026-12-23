#pragma once
#include <windows.h>

namespace bsr {

// The in-game menu, drawn over the finished frame. Call right before SwapBuffers, never from
// the game's tick: ticks are replayed. Its memory is our own, so loads don't touch it.
void MenuDraw(HDC device_context);

// Hides the keyboard from the game while the menu is open. Same thread as MenuDraw.
void MenuFilterKeyboard(BYTE keys[256]);

// Shows a line in the corner for a few seconds. Same thread as MenuDraw.
void Notify(const char* format, ...) __attribute__((format(printf, 1, 2)));

}  // namespace bsr
