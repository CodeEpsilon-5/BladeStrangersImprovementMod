#pragma once
#include <windows.h>

namespace bsr {

// The type that GetProcAddress returns isn't the function's own. Going through void (*)() says that this is intended.
template <typename Function>
auto FunctionCast(FARPROC address) -> Function {
    return reinterpret_cast<Function>(reinterpret_cast<void (*)()>(address));
}

// A function of a DLL that is already loaded, or nullptr if it has none with this name.
template <typename Function>
auto ImportedFunction(HMODULE dll, const char* name) -> Function {
    return FunctionCast<Function>(GetProcAddress(dll, name));
}

}  // namespace bsr
