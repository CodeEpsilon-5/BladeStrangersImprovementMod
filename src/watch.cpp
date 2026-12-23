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
    Writer* w = g_writers[slot];
    int n = g_writer_count[slot], i = 0;
    while (i < n && !(w[i].eip == eip && w[i].inside == g_inside &&
                      std::memcmp(w[i].callers, callers, sizeof(callers)) == 0))
        ++i;
    if (i == n) {
        if (n == kMaxWriters) { ++g_dropped; return; }
        w[i] = {eip, g_inside, {}, {0, 0}, {-1, -1}};
        std::memcpy(w[i].callers, callers, sizeof(callers));
        ++g_writer_count[slot];
    }
    if (w[i].count[g_run]++ == 0) w[i].first_tick[g_run] = g_tick;
}

LONG CALLBACK Handler(EXCEPTION_POINTERS* ep) {
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    if (!g_active || GetCurrentThreadId() != g_thread) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* ctx = ep->ContextRecord;
    DWORD hits = ctx->Dr6 & 0xF;
    if (!hits) return EXCEPTION_CONTINUE_SEARCH;
    for (int i = 0; i < kSlots; ++i)
        if (hits & (1u << i)) RecordWrite(i, ctx);
    ctx->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

bool SetDebugRegisters(const std::vector<WatchTarget>& targets) {
    CONTEXT ctx = {};
    ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    if (!GetThreadContext(GetCurrentThread(), &ctx)) return false;
    DWORD* dr[kSlots] = {&ctx.Dr0, &ctx.Dr1, &ctx.Dr2, &ctx.Dr3};
    ctx.Dr6 = 0;
    ctx.Dr7 = 0;
    for (size_t i = 0; i < kSlots; ++i) {
        *dr[i] = i < targets.size() ? DWORD(targets[i].addr & ~3u) : 0;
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

bool WatchInit() { return AddVectoredExceptionHandler(1, Handler) != nullptr; }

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
    for (size_t s = 0; s < g_targets.size(); ++s) {
        Log("SYNCTEST: writers of %s (first run / replay):", g_targets[s].name.c_str());
        if (!g_writer_count[s]) Log("    nobody wrote to it");
        for (int i = 0; i < g_writer_count[s]; ++i) {
            const Writer& w = g_writers[s][i];
            Log("    %s tick, before %#x: %d / %d times, first on tick %d / %d, from %s",
                w.inside ? "inside " : "outside", w.eip, w.count[0], w.count[1], w.first_tick[0],
                w.first_tick[1], StackText(w.callers).c_str());
        }
    }
    if (g_dropped) Log("    (%d writes from further places not listed)", g_dropped);
}

}  // namespace bsr
