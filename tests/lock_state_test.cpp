// g++ -std=c++20 -Isrc/shared tests/lock_state_test.cpp -o test && ./test
#include "lock_state.h"

#include <cstdio>

using namespace bsr;

int g_failed = 0;
#define CHECK(x) \
    if (!(x)) ++g_failed, printf("line %d: %s\n", __LINE__, #x)

int main() {
    constexpr uintptr_t kNone = uintptr_t(-1), kThread = 0x1234, kBigThread = 0x23450;
    constexpr LockStyle kFlags = LockStyle::kFlags, kUp = LockStyle::kCountsUp;
    CHECK(LockStyleOf(-2) == kFlags);
    CHECK(LockStyleOf(0) == kUp);

    // Windows. The values follow Microsoft's "Displaying a critical section".
    CHECK(IsLock({kNone, -1, 0, 0}, kFlags));              // free
    CHECK(IsLock({kNone, -2, 1, kThread}, kFlags));        // held
    CHECK(IsLock({kNone, -2, 3, kBigThread}, kFlags));     // held three times, by a high thread id
    CHECK(IsLock({kNone, -22, 1, kThread}, kFlags));       // their example: held, 5 waiting
    CHECK(IsLock({kNone, -2, 0, 0}, kFlags));              // being taken or released
    CHECK(IsLock({kNone, -2, 0, kThread}, kFlags));
    for (int waiters = 0; waiters <= 50; ++waiters)
        for (int woken = 0; woken <= 1; ++woken) {
            const int32_t held = int32_t(~uint32_t(waiters) << 2 | (woken ? 0u : 2u));
            CHECK(IsLock({kNone, held, 1, kThread}, kFlags));
            CHECK(IsHeldLock({kNone, held, 1, kThread}, kFlags));
            CHECK(IsLock({kNone, held | 1, 0, 0}, kFlags));  // free, the waiters aren't there yet
            CHECK(!IsHeldLock({kNone, held | 1, 0, 0}, kFlags));
            CHECK(!IsLock({kNone, held | 1, 1, kThread}, kFlags));
        }
    CHECK(!IsLock({kNone, 0, 0, 0}, kFlags));  // zeroed, as after DeleteCriticalSection
    CHECK(!IsLock({kNone, 5, 1, kThread}, kFlags));
    CHECK(!IsLock({kNone, -1000000, 1, kThread}, kFlags));
    CHECK(!IsLock({kNone, -2, 1, kThread + 1}, kFlags));  // thread ids are multiples of 4
    CHECK(!IsLock({kNone, -2, 100000, kThread}, kFlags));
    CHECK(!IsLock({0, -2, 0, 0}, kFlags));

    // Wine
    CHECK(IsLock({kNone, -1, 0, 0}, kUp));
    CHECK(IsLock({kNone, 0, 1, kThread}, kUp));
    CHECK(IsLock({kNone, 4, 2, kThread}, kUp));
    CHECK(IsLock({kNone, 0, 0, 0}, kUp));
    CHECK(!IsLock({0, 0, 0, 0}, kUp));
    CHECK(!IsLock({kNone, -2, 1, kThread}, kUp));
    CHECK(!IsLock({kNone, 0, 1, kBigThread}, kUp));
    puts(g_failed ? "FAIL" : "PASS");
    return g_failed != 0;
}
