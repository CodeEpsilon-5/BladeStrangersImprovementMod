#include "buttons.h"

#include <windows.h>

#include <MinHook.h>

#include "addresses.h"
#include "log.h"

namespace {
bsr::ButtonFilter g_filter = nullptr;
}

// 0x670910 has a private calling convention (ecx = device, edx = key table, one stack
// argument that the caller removes), so both directions go through small asm stubs.
extern "C" {
void* bsr_read_buttons_orig = nullptr;
void bsr_read_buttons_hook();
bsr::Buttons* __cdecl bsr_call_read_buttons(uintptr_t device, const void* table, bsr::Buttons* out);

__attribute__((used)) bsr::Buttons* __cdecl bsr_read_buttons(uintptr_t device, const void* table,
                                                             bsr::Buttons* out) {
    bsr_call_read_buttons(device, table, out);
    *out = g_filter(device, *out);
    return out;
}
}

asm(R"(
    .text
    .globl _bsr_read_buttons_hook
_bsr_read_buttons_hook:
    pushl 4(%esp)
    pushl %edx
    pushl %ecx
    call _bsr_read_buttons
    addl $12, %esp
    ret

    .globl _bsr_call_read_buttons
_bsr_call_read_buttons:
    movl 4(%esp), %ecx
    movl 8(%esp), %edx
    pushl 12(%esp)
    call *_bsr_read_buttons_orig
    addl $4, %esp
    ret
)");

namespace bsr {

bool ButtonsInit(ButtonFilter filter) {
    g_filter = filter;
    void* target = reinterpret_cast<void*>(Rva(addr::kReadButtons));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(&bsr_read_buttons_hook), &bsr_read_buttons_orig);
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("buttons: hook failed: %s", MH_StatusToString(s));
    return s == MH_OK;
}

uintptr_t PlayerDevice(int player) {
    return reinterpret_cast<uintptr_t(__fastcall*)(int)>(Rva(addr::kPlayerDevice))(player);
}

Buttons ReadLiveButtons(uintptr_t device) { return ReadLiveButtons(device, Rva(addr::kFightKeyTable)); }

Buttons ReadLiveButtons(uintptr_t device, uintptr_t key_table) {
    Buttons b = {};
    if (device) bsr_call_read_buttons(device, reinterpret_cast<const void*>(key_table), &b);
    return b;
}

}  // namespace bsr
