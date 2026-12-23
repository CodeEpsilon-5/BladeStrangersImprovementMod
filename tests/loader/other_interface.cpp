// An extension for another version of the interface. Only its first function may be called.
#include <cstdint>
#include <cstdlib>
extern "C" __declspec(dllexport) uint32_t BsimInterface() { return INTERFACE; }
extern "C" __declspec(dllexport) const void* BsimLoad(const void*) { abort(); }
