#pragma once
#include <cstdint>

namespace bsr {

// winmm.dll only: opens bsrollback.log next to game.exe (and a console window if asked).
void LogInit(bool console);
void Log(const char* fmt, ...);
// Writes one finished line: log_file.cpp in winmm.dll, and rollback_link.cpp in bsim_rollback.dll.
void LogLine(const char* text);

// Module base of game.exe. The game uses ASLR, so every address we know is stored
// as an RVA (Ghidra address - 0x400000) and converted at runtime.
auto GameBase() -> uintptr_t;
inline auto Rva(uint32_t rva) -> uintptr_t { return GameBase() + rva; }
inline auto ToRva(uintptr_t addr) -> uint32_t { return static_cast<uint32_t>(addr - GameBase()); }

}  // namespace bsr
