#pragma once
#include <cstdint>

namespace bsr {

// Opens bsrollback.log next to game.exe (and a console window if asked).
void LogInit(bool console);
void Log(const char* fmt, ...);

// Module base of game.exe. The game uses ASLR, so every address we know is stored
// as an RVA (Ghidra address - 0x400000) and converted at runtime.
uintptr_t GameBase();
inline uintptr_t Rva(uint32_t rva) { return GameBase() + rva; }
inline uint32_t ToRva(uintptr_t addr) { return static_cast<uint32_t>(addr - GameBase()); }

}  // namespace bsr
