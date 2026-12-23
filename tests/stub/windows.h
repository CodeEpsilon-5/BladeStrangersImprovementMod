// Just enough of windows.h for online_round_test.cpp to build on Linux.
#pragma once
#include <cstdint>
typedef uint32_t DWORD;
#define WINAPI
#define __fastcall
#ifdef __i386__  // for spectators_test.cpp, which calls the game's own code
#undef __fastcall
#define __fastcall __attribute__((fastcall))
#define __stdcall __attribute__((stdcall))
#define __cdecl __attribute__((cdecl))
struct CRITICAL_SECTION { char bytes[24]; };
inline void EnterCriticalSection(CRITICAL_SECTION*) {}
inline void LeaveCriticalSection(CRITICAL_SECTION*) {}
#endif
