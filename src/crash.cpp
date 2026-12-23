#include "crash.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "extensions.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"

namespace bsr {
namespace {

volatile LONG g_logged = 0;

auto InGameCode(uint32_t address) -> bool { return address >= GameBase() + 0x1000 && address < GameBase() + 0x44E000; }

// "module+offset" for an address inside any loaded module, else empty.
void DescribeAddr(uint32_t address, char* out, size_t n) {
    out[0] = 0;
    if (address < 0x10000) return;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            AsPointer<LPCSTR>(uintptr_t(address)), &mod))
        return;
    char path[MAX_PATH];
    GetModuleFileNameA(mod, path, MAX_PATH);
    const char* name = strrchr(path, '\\');
    snprintf(out, n, "%s+%#x", name ? name + 1 : path, address - (uint32_t)(uintptr_t)mod);
}

// Describes a register or stack value: module+offset, or the C++ class it points to.
void DescribeValue(const char* label, uint32_t value) {
    char where[300];
    DescribeAddr(value, where, sizeof(where));
    const char* cls = ClassNameOf(value);
    if (where[0] || cls) Log("    %s=%08x %s %s", label, value, where, cls ? cls : "");
}

auto ThreadStart() -> uint32_t {
    using NtQIT = LONG(WINAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
    static auto query_thread = reinterpret_cast<NtQIT>(
        GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread"));
    uint32_t start = 0;
    if (query_thread)
        query_thread(GetCurrentThread(), 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof(start), nullptr);
    return start;
}

auto CALLBACK Handler(EXCEPTION_POINTERS* exception) -> LONG {
    DWORD code = exception->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&g_logged) > 8) return EXCEPTION_CONTINUE_SEARCH;

    auto* ctx = exception->ContextRecord;
    uint32_t eip = ctx->Eip;
    const ULONG_PTR* info = exception->ExceptionRecord->ExceptionInformation;
    if (code == EXCEPTION_ACCESS_VIOLATION)
        Log("CRASH: access violation (%s %#lx) at %#x%s%#x, thread %lu",
            info[0] == 0 ? "read" : info[0] == 1 ? "write" : "exec", (unsigned long)info[1], eip,
            InGameCode(eip) ? " = rva " : " (outside game) ", InGameCode(eip) ? eip - GameBase() : 0,
            GetCurrentThreadId());
    else
        Log("CRASH: exception %#lx at %#x, thread %lu", code, eip, GetCurrentThreadId());
    Log("  eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx",
        ctx->Eax, ctx->Ebx, ctx->Ecx, ctx->Edx, ctx->Esi, ctx->Edi, ctx->Ebp, ctx->Esp);
    char where[300];
    DescribeAddr(ThreadStart(), where, sizeof(where));
    Log("  thread start %#x %s", ThreadStart(), where);
    DescribeValue("eax", ctx->Eax); DescribeValue("ebx", ctx->Ebx); DescribeValue("ecx", ctx->Ecx);
    DescribeValue("edx", ctx->Edx); DescribeValue("esi", ctx->Esi); DescribeValue("edi", ctx->Edi);
    {
        auto* top = AsPointer<const uint32_t*>(ctx->Esp);
        for (int i = 0; i < 24 && Readable(reinterpret_cast<uintptr_t>(top + i), 4); ++i) {
            char label[16];
            snprintf(label, sizeof(label), "[esp+%02x]", i * 4);
            DescribeValue(label, top[i]);
        }
    }

    // Likely return addresses: stack words that point into game code.
    char line[512];
    int length = snprintf(line, sizeof(line), "  stack:");
    auto* stack = AsPointer<const uint32_t*>(ctx->Esp);
    int found = 0;
    for (int i = 0; i < 512 && found < 16; ++i) {
        if (!Readable(reinterpret_cast<uintptr_t>(stack + i), 4)) break;
        if (InGameCode(stack[i])) {
            length += snprintf(line + length, sizeof(line) - length, " %#x", stack[i] - (uint32_t)GameBase());
            ++found;
        }
    }
    Log("%s", line);
    DescribeSavedMemory("esi", ctx->Esi);
    if (ctx->Edi != ctx->Esi) DescribeSavedMemory("edi", ctx->Edi);
    if (ctx->Ecx != ctx->Esi && ctx->Ecx != ctx->Edi) DescribeSavedMemory("ecx", ctx->Ecx);
    if (ctx->Ebx != ctx->Esi && ctx->Ebx != ctx->Edi && ctx->Ebx != ctx->Ecx)
        DescribeSavedMemory("ebx", ctx->Ebx);
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void CrashLogInit() { AddVectoredExceptionHandler(1, Handler); }

}  // namespace bsr
