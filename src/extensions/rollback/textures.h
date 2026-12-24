#pragma once
#include <cstdint>

namespace bsr {

// Every fighter and effect unpacks its current sprite frame into an 8 MB texture and sends it to
// the GPU while drawing. Saves are made before drawing, so after a load the game forgets that it
// did so and does it all again, on every frame of a rollback. We remember what each texture holds.
auto TexturesInit() -> bool;

void TextureCreated(uint32_t texture_id);  // OpenGL may give out the id of a deleted texture

void TexturesAfterSave(uint32_t number, uint32_t oldest);
// A load brings back "has to be sent" flags from before the drawing that sent the texture.
void TexturesBeforeLoad(uint32_t target);
void TexturesAfterLoad(bool (*changed)(uintptr_t addr, uint32_t size));

void TexturesFrameDrawn();
void LogTextures();  // what was sent since the last call

}  // namespace bsr
