#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace bsr {

// How two players agree on a rematch, without any game or Steam code (tests/rematch_vote_test.cpp).
//
// One of the two copies decides, so they can't end up with different results: the other one
// ("guest") only says what its player wants and then waits. Messages must arrive in order and
// without loss. If the connection dies anyway, each side gives up after a while.
class RematchVote {
public:
    enum class Message : uint32_t {
        kHello = 1,  // the question is on this player's screen
        kYes,        // guest: my player wants a rematch
        kNo,         // guest: my player doesn't, or didn't answer
        kGo,         // decider: we play again
        kEnd,        // decider: we don't
    };
    enum class Result : uint8_t { kOpen, kRematch, kEnd };

    static constexpr uint32_t kAnswerMs = 15000;  // to answer; no answer means no
    // The question can appear while the player still presses buttons for the fight. Those don't answer it.
    static constexpr uint32_t kNoAnswerMs = 750;
    // For the other side, from the moment its question is up (or ours, until we hear from it).
    static constexpr uint32_t kDeciderWaitMs = kAnswerMs + 5000, kGuestWaitMs = kDeciderWaitMs + 10000;

    RematchVote(bool decider, uint32_t now) : decider_(decider), opened_(now), their_start_(now) {
        send_.push_back(Message::kHello);
    }

    // The local player's answer. Only the first one counts.
    void Answer(bool yes) {
        if (result_ != Result::kOpen || answered_) { return; }
        answered_ = true;
        if (!yes) {
            Finish(Result::kEnd, decider_ ? Message::kEnd : Message::kNo);
            return;
        }
        if (!decider_) {
            send_.push_back(Message::kYes);
        } else if (they_want_) {
            Finish(Result::kRematch, Message::kGo);
        }
    }

    void Receive(Message message, uint32_t now) {
        if (result_ != Result::kOpen) { return; }
        if (message == Message::kHello) {
            their_start_ = now;
        } else if (decider_) {
            if (message == Message::kNo) { Finish(Result::kEnd, Message::kEnd), they_refused_ = true; }
            if (message != Message::kYes) { return; }
            they_want_ = true;
            if (answered_) { Finish(Result::kRematch, Message::kGo); }
        } else {
            // "Go" can only be the answer to our own "yes".
            if (message == Message::kGo && answered_) { result_ = Result::kRematch; }
            if (message == Message::kEnd) { result_ = Result::kEnd, they_refused_ = true; }
        }
    }

    // Call regularly, after Receive.
    void Update(uint32_t now) {
        if (!answered_ && now - opened_ >= kAnswerMs) { Answer(false); }
        if (result_ == Result::kOpen && now - their_start_ >= (decider_ ? kDeciderWaitMs : kGuestWaitMs)) {
            Finish(Result::kEnd, decider_ ? Message::kEnd : Message::kNo), they_refused_ = true;
        }
    }

    [[nodiscard]] auto MayAnswer(uint32_t now) const -> bool { return now - opened_ >= kNoAnswerMs; }
    [[nodiscard]] auto GetResult() const -> Result { return result_; }
    [[nodiscard]] auto Answered() const -> bool { return answered_; }
    [[nodiscard]] auto TheyWant() const -> bool { return they_want_; }  // only the decider knows before the end
    [[nodiscard]] auto TheyRefused() const -> bool { return they_refused_; }  // or didn't answer in time
    [[nodiscard]] auto MsLeft(uint32_t now) const -> uint32_t { return kAnswerMs - std::min(now - opened_, kAnswerMs); }
    // The same for the other player, as far as we know.
    [[nodiscard]] auto TheirMsLeft(uint32_t now) const -> uint32_t {
        return kAnswerMs - std::min(now - their_start_, kAnswerMs);
    }
    auto TakeMessages() -> std::vector<Message> { return std::exchange(send_, {}); }

private:
    void Finish(Result result, Message message) {
        result_ = result;
        send_.push_back(message);
    }

    bool decider_, answered_ = false, they_want_ = false, they_refused_ = false;
    uint32_t opened_, their_start_;
    Result result_ = Result::kOpen;
    std::vector<Message> send_;
};

}  // namespace bsr
