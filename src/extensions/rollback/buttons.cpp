#include "buttons.h"

#include <windows.h>

#include "addresses.h"
#include "hook.h"
#include "log.h"
#include "pointer.h"

namespace {
bsr::ButtonFilter g_filter = nullptr;
}

// 0x670910 has a private calling convention (ecx = device, edx = key table, one stack
// argument that the caller removes), so both directions go through small asm stubs.
extern "C" {
void* bsr_read_buttons_orig = nullptr;
void bsr_read_buttons_hook();
auto __cdecl bsr_call_read_buttons(uintptr_t device, const void* table, bsr::Buttons* out) -> bsr::Buttons*;

__attribute__((used)) auto __cdecl bsr_read_buttons(uintptr_t device, const void* table,
                                                    bsr::Buttons* out) -> bsr::Buttons* {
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

auto ButtonsInit(ButtonFilter filter) -> bool {
    g_filter = filter;
    return HookAddress(addr::kReadButtons, reinterpret_cast<void*>(&bsr_read_buttons_hook), &bsr_read_buttons_orig, "buttons");
}

auto PlayerDevice(int player) -> uintptr_t {
    return AsPointer<uintptr_t(__fastcall*)(int)>(Rva(addr::kPlayerDevice))(player);
}

auto ReadLiveButtons(uintptr_t device) -> Buttons { return ReadLiveButtons(device, Rva(addr::kFightKeyTable)); }

auto ReadLiveButtons(uintptr_t device, uintptr_t key_table) -> Buttons {
    Buttons buttons = {};
    if (device != 0) { bsr_call_read_buttons(device, AsPointer<const void*>(key_table), &buttons); }
    return buttons;
}

}  // namespace bsr
