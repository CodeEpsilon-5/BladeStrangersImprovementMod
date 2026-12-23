#pragma once
#include <windows.h>

namespace bsr {

// Logs the SHA-256 of a loaded DLL's file, as in the release notes. Release candidates have the same version
// as the final release, so this is how a log shows which one was played.
void LogDllHash(HMODULE dll, const char* name);

}  // namespace bsr
