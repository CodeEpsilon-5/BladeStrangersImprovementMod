#include "watch.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>

#include "log.h"
#include "stack.h"

namespace bsr {
namespace {

constexpr DWORD kHitBits = 0xF;           // Dr6: which of the four watchpoints it was
constexpr DWORD kOnWrite = 0xD;           // Dr7, 4 bits per watchpoint: writes (01), length 4 bytes (11)
constexpr int kConditionShift = 16;       // where those start
constexpr DWORD kBitsWeSet = 0xFFFF00FF;  // the others in Dr7 are fixed or for debuggers

constexpr int kSlots = 4;
constexpr int kMaxWriters = 24;  // per slot

struct Writer {
    uint32_t eip;  // RVA of the instruction after the write
    bool inside;
    std::array<uint32_t, kCallers> callers;
    std::array<int, 2> count;
    std::array<int, 2> first_tick;
};

std::vector<WatchTarget> g_targets;
std::array<std::array<Writer, kMaxWriters>, kSlots> g_writers;
std::array<size_t, kSlots> g_writer_count;
int g_dropped = 0;
int g_run = -1, g_tick = 0;
bool g_inside = false, g_active = false;
DWORD g_thread = 0;

// Runs inside the exception handler: no allocation, no logging.
void RecordWrite(size_t slot, const CONTEXT* ctx) {
    if (g_run < 0) { return; }
    std::array<uint32_t, kCallers> callers;
    WalkStack(ctx->Ebp, callers);
    uint32_t eip = ctx->Eip - uint32_t(GameBase());
    auto& writers = g_writers[slot];
    size_t count = g_writer_count[slot];
    size_t index = 0;
    while (index < count &&
           (writers[index].eip != eip || writers[index].inside != g_inside || writers[index].callers != callers)) {
        ++index;
    }
    if (index == count) {
        if (count == kMaxWriters) { ++g_dropped; return; }
        writers[index] = {.eip = eip, .inside = g_inside, .callers = callers, .count = {0, 0}, .first_tick = {-1, -1}};
        ++g_writer_count[slot];
    }
    const auto run = size_t(g_run);
    if (writers[index].count[run]++ == 0) { writers[index].first_tick[run] = g_tick; }
}

auto CALLBACK Handler(EXCEPTION_POINTERS* exception) -> LONG {
    if (exception->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) { return EXCEPTION_CONTINUE_SEARCH; }
    if (!g_active || GetCurrentThreadId() != g_thread) { return EXCEPTION_CONTINUE_SEARCH; }
    CONTEXT* ctx = exception->ContextRecord;
    DWORD hits = ctx->Dr6 & kHitBits;
    if (hits == 0) { return EXCEPTION_CONTINUE_SEARCH; }
    for (size_t i = 0; i < kSlots; ++i) {
        if ((hits & (1U << i)) != 0) { RecordWrite(i, ctx); }
    }
    ctx->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

auto SetDebugRegisters(const std::vector<WatchTarget>& targets) -> bool {
    CONTEXT ctx = {};
    ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    if (GetThreadContext(GetCurrentThread(), &ctx) == 0) { return false; }
    std::array<DWORD*, kSlots> debug_registers = {&ctx.Dr0, &ctx.Dr1, &ctx.Dr2, &ctx.Dr3};
    ctx.Dr6 = 0;
    ctx.Dr7 = 0;
    for (size_t i = 0; i < kSlots; ++i) {
        *debug_registers[i] = i < targets.size() ? DWORD(targets[i].addr & ~3U) : 0;
        if (i < targets.size()) { ctx.Dr7 |= (1U << (i * 2)) | (kOnWrite << (kConditionShift + (i * 4))); }
    }
    DWORD want = ctx.Dr7;
    if (SetThreadContext(GetCurrentThread(), &ctx) == 0) { return false; }
    CONTEXT back = {};
    back.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    return GetThreadContext(GetCurrentThread(), &back) != 0 && (back.Dr7 & kBitsWeSet) == want;
}

}  // namespace

auto WatchInit() -> bool { return AddVectoredExceptionHandler(1, Handler) != nullptr; }

void WatchStart(const std::vector<WatchTarget>& targets) {
    g_targets = targets;
    if (g_targets.size() > kSlots) { g_targets.resize(kSlots); }
    g_writer_count.fill(0);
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
    if (!g_active) { return; }
    g_run = -1;
    SetDebugRegisters({});
    g_active = false;
    for (size_t slot = 0; slot < g_targets.size(); ++slot) {
        Log("SYNCTEST: writers of %s (first run / replay):", g_targets[slot].name.c_str());
        if (g_writer_count[slot] == 0) { Log("    nobody wrote to it"); }
        for (size_t i = 0; i < g_writer_count[slot]; ++i) {
            const Writer& writer = g_writers[slot][i];
            Log("    %s tick, before %#x: %d / %d times, first on tick %d / %d, from %s",
                writer.inside ? "inside " : "outside", writer.eip, writer.count[0], writer.count[1],
                writer.first_tick[0], writer.first_tick[1], StackText(writer.callers).c_str());
        }
    }
    if (g_dropped != 0) { Log("    (%d writes from further places not listed)", g_dropped); }
}

}  // namespace bsr
