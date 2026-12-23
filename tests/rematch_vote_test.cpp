// Two copies vote over a line with random delays. They must always agree when nothing is lost.
// Build and run: g++ -std=c++20 -fsanitize=address,undefined tests/rematch_vote_test.cpp -o /tmp/t && /tmp/t
#include "../src/loader/rematch_vote.h"

#include <cstdio>
#include <deque>
#include <optional>
#include <random>

using bsr::RematchVote;
using Result = RematchVote::Result;

int main() {
    for (uint32_t now : {5000u, 0u - 100u}) {  // also when the clock wraps around
        const RematchVote v(true, now);
        if (v.MayAnswer(now) || v.MayAnswer(now + 749) || !v.MayAnswer(now + 750) || !v.MayAnswer(now + 14000))
            return std::puts("FAILED: the time before an answer counts"), 1;
    }
    {
        RematchVote v(true, 5000);
        v.Receive(RematchVote::Message::kHello, 8000);
        if (v.MsLeft(5000) != 15000 || v.MsLeft(12500) != 7500 || v.MsLeft(20000) || v.MsLeft(90000) ||
            v.TheirMsLeft(8000) != 15000 || v.TheirMsLeft(23000))
            return std::puts("FAILED: the time left"), 1;
        v.Update(19999);
        if (v.Answered()) return std::puts("FAILED: gave up before the time was over"), 1;
        v.Update(20000);
        if (!v.Answered()) return std::puts("FAILED: didn't give up"), 1;
    }
    std::mt19937 rng(1);
    auto in = [&](uint32_t lo, uint32_t hi) { return uint32_t(lo + rng() % (hi - lo + 1)); };
    int rematches = 0, ends = 0, dead = 0;
    for (int round = 0; round < 5000; ++round) {
        struct Side {
            std::optional<RematchVote> vote;
            uint32_t opens, answers;  // ms; answers later than the time limit = never
            bool yes;
            std::deque<std::pair<uint32_t, RematchVote::Message>> inbox;
            uint32_t done = 0;
        } side[2];
        const uint32_t base = 0u - in(0, 60000);  // the clock wraps around during some rounds
        for (auto& s : side) s = {{}, in(0, 6000), in(0, 18000), in(0, 3) != 0, {}, 0};
        const bool cut = in(0, 9) == 0;
        const uint32_t cut_at = cut ? in(0, 20000) : ~0u;
        uint32_t t = 0;
        for (; t < 60000; t += 16) {
            for (int i = 0; i < 2; ++i) {
                Side &me = side[i], &other = side[!i];
                const uint32_t now = base + t;
                if (!me.vote && t >= me.opens) me.vote.emplace(i == 0, now);
                if (!me.vote || me.done) continue;
                while (!me.inbox.empty() && me.inbox.front().first <= t) {
                    me.vote->Receive(me.inbox.front().second, now);
                    me.inbox.pop_front();
                }
                if (t >= me.opens + me.answers && !me.vote->Answered() && me.vote->MsLeft(now)) me.vote->Answer(me.yes);
                me.vote->Update(now);
                for (auto m : me.vote->TakeMessages()) {
                    if (t >= cut_at) continue;
                    uint32_t at = t + in(10, 1500);
                    if (!other.inbox.empty()) at = std::max(at, other.inbox.back().first);  // in order
                    other.inbox.push_back({at, m});
                }
                if (me.vote->GetResult() != Result::kOpen) me.done = t;
            }
            if (side[0].done && side[1].done) break;
        }
        const Result a = side[0].vote->GetResult(), b = side[1].vote->GetResult();
        auto fail = [&](const char* why) {
            std::printf("FAILED in round %d: %s\n", round, why);
            return 1;
        };
        if (a == Result::kOpen || b == Result::kOpen) return fail("a side never finished");
        const bool both = side[0].yes && side[1].yes && side[0].answers < 14900 && side[1].answers < 14900;
        const bool never = !side[0].yes || !side[1].yes || side[0].answers > 15100 || side[1].answers > 15100;
        if (never && (a == Result::kRematch || b == Result::kRematch)) return fail("a rematch someone didn't want");
        if (cut) { ++dead; continue; }
        if (a != b) return fail("the two sides disagree");
        if (both && a != Result::kRematch) return fail("both wanted a rematch and didn't get it");
        ++(a == Result::kRematch ? rematches : ends);
    }
    std::printf("ok: %d rematches, %d ends, %d with a dead connection\n", rematches, ends, dead);
}
