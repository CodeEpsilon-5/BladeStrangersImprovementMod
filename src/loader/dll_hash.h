#pragma once
#include <windows.h>

#include <vector>

namespace bsr {

// The whole file. Empty if it can't be read, or is too big for one of our DLLs.
auto ReadDll(const wchar_t* path) -> std::vector<char>;

// Logs the SHA-256 of a DLL's file, as in the release notes. Release candidates have the same version as the
// final release, so this is how a log shows which one was played.
void LogHash(std::vector<char>& file, const char* name);
void LogDllHash(HMODULE dll, const char* name);  // of a loaded DLL

}  // namespace bsr
