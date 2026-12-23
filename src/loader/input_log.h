#pragma once
// Logs the per-tick input state of the game's 8 virtual input devices whenever it changes.
//
// What we know (docs/findings.md, "Input"): the input manager's update (0x6C2530) asks
// each of the 8 devices at manager+0x24 for a 52-byte state (device vtable +0x30) and
// pushes it into a 5-entry queue at device+0x1E8. The battle consumes those states.
// Pressing one button at a time while this runs tells us what each byte means.

namespace bsr {
auto InputLogInit() -> bool;
}
