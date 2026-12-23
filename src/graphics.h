#pragma once
#include <cstddef>
#include <cstdint>

namespace bsr {

// A load puts the game's copy of its vertex and index buffers back, "already on the GPU"
// flags included, but the GPU still holds the newer contents. This makes the game send the
// affected ones again.
auto GraphicsInit() -> bool;

// Right after a load wrote memory. `changed(addr, size)`: whether the load changed any of it.
void GraphicsAfterLoad(bool (*changed)(uintptr_t, uint32_t));
auto GraphicsMarked() -> size_t;  // buffers the last load marked

// The save functions tell this file which saves exist, by a number that only grows, so GPU
// objects live as long as a save that uses them:
// - before a save reads memory: `newest` and `oldest` as they will be once it is done;
void GraphicsBeforeSave(uint32_t newest, uint32_t oldest);
// - during a load, before the game runs again: everything after save `target` is undone.
void GraphicsUndoAfter(uint32_t target);

// Logs what the last load marked.
void LogGraphics();

// Milliseconds from the end of a tick to the moment the finished frame is handed over: the
// game's own drawing. Measured once per drawn frame while `add` is set.
void MeasureDrawing(void (*add)(double milliseconds));
void DrawingStartsNow();

}  // namespace bsr
