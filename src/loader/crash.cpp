#include "crash.h"

#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "addresses.h"
#include "extensions.h"
#include "import.h"
#include "load_check.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"

namespace bsr {
namespace {

constexpr LONG kMostCrashes = 8;  // in the log
constexpr size_t kPlaceSize = 300, kLabelSize = 16, kLineSize = 512;
constexpr int kStackShown = 24, kStackSearched = 512;   // words
constexpr int kMostReturns = 16;                        // return addresses
constexpr int kThreadQuerySetWin32StartAddress = 9;     // of THREADINFOCLASS

volatile LONG g_logged = 0;

auto InGameCode(uint32_t address) -> bool {
    return address >= GameBase() + addr::kCodeBegin && address < GameBase() + addr::kCodeEnd;
}

// "module+offset" for an address inside any loaded module, else empty.
void DescribeAddr(uint32_t address, char* out, size_t n) {
    out[0] = 0;
    if (address < addr::kLowestAddress) { return; }
    HMODULE mod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           AsPointer<LPCSTR>(uintptr_t(address)), &mod) == 0) {
        return;
    }
    std::array<char, MAX_PATH> path;
    GetModuleFileNameA(mod, path.data(), MAX_PATH);
    const char* name = strrchr(path.data(), '\\');
    snprintf(out, n, "%s+%#x", name != nullptr ? name + 1 : path.data(), address - (uint32_t)(uintptr_t)mod);
}

// Describes a register or stack value: module+offset, or the C++ class it points to.
void DescribeValue(const char* label, uint32_t value) {
    std::array<char, kPlaceSize> where;
    DescribeAddr(value, where.data(), where.size());
    const char* cls = ClassNameOf(value);
    if (where[0] != 0 || cls != nullptr) {
        Log("    %s=%08x %s %s", label, value, where.data(), cls != nullptr ? cls : "");
    }
}

auto ThreadStart() -> uint32_t {
    using NtQIT = LONG(WINAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
    static auto query_thread = ImportedFunction<NtQIT>(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    uint32_t start = 0;
    if (query_thread != nullptr) {
        query_thread(GetCurrentThread(), kThreadQuerySetWin32StartAddress, &start, sizeof(start), nullptr);
    }
    return start;
}

// Likely ones: stack words that point into game code.
void LogReturnAddresses(uint32_t esp) {
    std::array<char, kLineSize> line;
    int length = snprintf(line.data(), line.size(), "  stack:");
    const auto* stack = AsPointer<const uint32_t*>(esp);
    int found = 0;
    for (int i = 0; i < kStackSearched && found < kMostReturns; ++i) {
        if (!Readable(reinterpret_cast<uintptr_t>(stack + i), 4)) { break; }
        if (InGameCode(stack[i])) {
            length +=
                snprintf(line.data() + length, line.size() - size_t(length), " %#x", stack[i] - (uint32_t)GameBase());
            ++found;
        }
    }
    Log("%s", line.data());
}

auto CALLBACK Handler(EXCEPTION_POINTERS* exception) -> LONG {
    DWORD code = exception->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_PRIV_INSTRUCTION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (InterlockedIncrement(&g_logged) > kMostCrashes) { return EXCEPTION_CONTINUE_SEARCH; }

    auto* ctx = exception->ContextRecord;
    uint32_t eip = ctx->Eip;
    const ULONG_PTR* info = exception->ExceptionRecord->ExceptionInformation;
    if (code == EXCEPTION_ACCESS_VIOLATION) {
        const char* kind = info[0] == 1 ? "write" : "exec";
        if (info[0] == 0) { kind = "read"; }
        Log("CRASH: access violation (%s %#lx) at %#x%s%#x, thread %lu", kind, (unsigned long)info[1], eip,
            InGameCode(eip) ? " = rva " : " (outside game) ", InGameCode(eip) ? eip - GameBase() : 0,
            GetCurrentThreadId());
    } else {
        Log("CRASH: exception %#lx at %#x, thread %lu", code, eip, GetCurrentThreadId());
    }
    Log("  eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx",
        ctx->Eax, ctx->Ebx, ctx->Ecx, ctx->Edx, ctx->Esi, ctx->Edi, ctx->Ebp, ctx->Esp);
    std::array<char, kPlaceSize> where;
    DescribeAddr(ThreadStart(), where.data(), where.size());
    Log("  thread start %#x %s", ThreadStart(), where.data());
    DescribeValue("eax", ctx->Eax); DescribeValue("ebx", ctx->Ebx); DescribeValue("ecx", ctx->Ecx);
    DescribeValue("edx", ctx->Edx); DescribeValue("esi", ctx->Esi); DescribeValue("edi", ctx->Edi);
    {
        const auto* top = AsPointer<const uint32_t*>(ctx->Esp);
        for (int i = 0; i < kStackShown && Readable(reinterpret_cast<uintptr_t>(top + i), 4); ++i) {
            std::array<char, kLabelSize> label;
            snprintf(label.data(), label.size(), "[esp+%02x]", i * 4);
            DescribeValue(label.data(), top[i]);
        }
    }

    LogReturnAddresses(ctx->Esp);
    DescribeSavedMemory("esi", ctx->Esi);
    if (ctx->Edi != ctx->Esi) { DescribeSavedMemory("edi", ctx->Edi); }
    if (ctx->Ecx != ctx->Esi && ctx->Ecx != ctx->Edi) { DescribeSavedMemory("ecx", ctx->Ecx); }
    if (ctx->Ebx != ctx->Esi && ctx->Ebx != ctx->Edi && ctx->Ebx != ctx->Ecx) { DescribeSavedMemory("ebx", ctx->Ebx); }
    LoadCheckLogCrash();
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void CrashLogInit() { AddVectoredExceptionHandler(1, Handler); }

}  // namespace bsr
