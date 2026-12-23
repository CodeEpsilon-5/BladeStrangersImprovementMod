#include "watch.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

#include "log.h"
#include "stack.h"

namespace bsr {
namespace {

constexpr int kSlots = 4;
constexpr int kMaxWriters = 24;  // per slot

struct Writer {
    uint32_t eip;  // RVA of the instruction after the write
    bool inside;
    uint32_t callers[kCallers];
    int count[2];
    int first_tick[2];
};

std::vector<WatchTarget> g_targets;
Writer g_writers[kSlots][kMaxWriters];
int g_writer_count[kSlots];
int g_dropped = 0;
int g_run = -1, g_tick = 0;
bool g_inside = false, g_active = false;
DWORD g_thread = 0;

// Runs inside the exception handler: no allocation, no logging.
void RecordWrite(int slot, const CONTEXT* ctx) {
    if (g_run < 0) return;
    uint32_t callers[kCallers];
    WalkStack(ctx->Ebp, callers);
    uint32_t eip = ctx->Eip - uint32_t(GameBase());
    Writer* writers = g_writers[slot];
    int count = g_writer_count[slot], index = 0;
    while (index < count && !(writers[index].eip == eip && writers[index].inside == g_inside &&
                              std::memcmp(writers[index].callers, callers, sizeof(callers)) == 0))
        ++index;
    if (index == count) {
        if (count == kMaxWriters) { ++g_dropped; return; }
        writers[index] = {eip, g_inside, {}, {0, 0}, {-1, -1}};
        std::memcpy(writers[index].callers, callers, sizeof(callers));
        ++g_writer_count[slot];
    }
    if (writers[index].count[g_run]++ == 0) writers[index].first_tick[g_run] = g_tick;
}

auto CALLBACK Handler(EXCEPTION_POINTERS* exception) -> LONG {
    if (exception->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    if (!g_active || GetCurrentThreadId() != g_thread) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* ctx = exception->ContextRecord;
    DWORD hits = ctx->Dr6 & 0xF;
    if (!hits) return EXCEPTION_CONTINUE_SEARCH;
    for (int i = 0; i < kSlots; ++i)
        if (hits & (1u << i)) RecordWrite(i, ctx);
    ctx->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

auto SetDebugRegisters(const std::vector<WatchTarget>& targets) -> bool {
    CONTEXT ctx = {};
    ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    if (!GetThreadContext(GetCurrentThread(), &ctx)) return false;
    DWORD* debug_registers[kSlots] = {&ctx.Dr0, &ctx.Dr1, &ctx.Dr2, &ctx.Dr3};
    ctx.Dr6 = 0;
    ctx.Dr7 = 0;
    for (size_t i = 0; i < kSlots; ++i) {
        *debug_registers[i] = i < targets.size() ? DWORD(targets[i].addr & ~3u) : 0;
        // Local enable, break on writes (01), length 4 bytes (11).
        if (i < targets.size()) ctx.Dr7 |= (1u << (i * 2)) | (0xDu << (16 + i * 4));
    }
    DWORD want = ctx.Dr7;
    if (!SetThreadContext(GetCurrentThread(), &ctx)) return false;
    CONTEXT back = {};
    back.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    return GetThreadContext(GetCurrentThread(), &back) && (back.Dr7 & 0xFFFF00FF) == want;
}

}  // namespace

auto WatchInit() -> bool { return AddVectoredExceptionHandler(1, Handler) != nullptr; }

void WatchStart(const std::vector<WatchTarget>& targets) {
    g_targets = targets;
    if (g_targets.size() > kSlots) g_targets.resize(kSlots);
    std::memset(g_writer_count, 0, sizeof(g_writer_count));
    g_dropped = 0;
    g_run = -1;
    g_thread = GetCurrentThreadId();
    g_active = true;
    if (!SetDebugRegisters(g_targets)) {
        Log("SYNCTEST: watchpoints not available here (error %lu)", GetLastError());
        SetDebugRegisters({});
        g_active = false;
    }
}

void WatchRun(int run) { g_run = run; }

void WatchTick(int tick, bool inside) {
    g_tick = tick;
    g_inside = inside;
}

void WatchStopAndReport() {
    if (!g_active) return;
    g_run = -1;
    SetDebugRegisters({});
    g_active = false;
    for (size_t slot = 0; slot < g_targets.size(); ++slot) {
        Log("SYNCTEST: writers of %s (first run / replay):", g_targets[slot].name.c_str());
        if (!g_writer_count[slot]) Log("    nobody wrote to it");
        for (int i = 0; i < g_writer_count[slot]; ++i) {
            const Writer& writer = g_writers[slot][i];
            Log("    %s tick, before %#x: %d / %d times, first on tick %d / %d, from %s",
                writer.inside ? "inside " : "outside", writer.eip, writer.count[0], writer.count[1],
                writer.first_tick[0], writer.first_tick[1], StackText(writer.callers).c_str());
        }
    }
    if (g_dropped) Log("    (%d writes from further places not listed)", g_dropped);
}

}  // namespace bsr
