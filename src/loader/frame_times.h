#pragma once
#include <windows.h>
// Logs where the time of slow frames goes: the game's own timer, its ticks, drawing, or showing the picture.
// It only measures, and changes no timing.

namespace bsr {

void FrameTimesInit();
// Call at the start of our SwapBuffers hook, before the mod draws anything.
void FrameTimesDrawn();
// Shows the frame with `swap`, the real SwapBuffers, and measures it.
auto FrameTimesShow(decltype(&SwapBuffers) swap, HDC device_context) -> BOOL;

}  // namespace bsr
