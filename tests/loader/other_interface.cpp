// Extensions for other versions of the interface. None of their code may run.
#include <cstdint>
#include <cstdlib>
#define EXPORT extern "C" __declspec(dllexport)
#if INTERFACE == 1  // as in version 0.5.0
EXPORT uint32_t BsimInterface() { abort(); }
#else
EXPORT constexpr uint32_t BsimExtensionDeclaration[2] = {100, INTERFACE};
#endif
EXPORT const void* BsimLoad(const void*) { abort(); }
extern "C" int __stdcall DllMain(void*, unsigned long, void*) { abort(); }
