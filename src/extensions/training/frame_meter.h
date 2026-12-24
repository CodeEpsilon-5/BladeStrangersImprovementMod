#pragma once
// Counts the frames of both fighters: what each is doing, how long a move takes, and who can act first after a hit.
// Only plain numbers go in, so tests/frame_meter_test.cpp can run it without the game.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace bsr {

// What a fighter does in one tick, as the game has it.
struct FighterFrame {
    uint16_t action = 0;        // which action, see PhaseOf
    uint16_t animation = 0;     // an action can have several, one after the other
    uint16_t action_frame = 0;  // 1 in the first tick of an action. It stands still in hitstop
    int16_t hitstop = 0;        // ticks left, below 0 if there is none
    bool scene_frozen = false;  // the game stands still, for a super move
    bool attacking = false;     // has a box out that can hit or grab
    bool shot_attacking = false;  // a projectile of this fighter has
    bool hurtable = true;       // has a box that can be hit
};

enum class Phase : uint8_t { kFree, kStartup, kActive, kRecovery, kBlocking, kHit };

struct MeterCell {
    Phase phase = Phase::kFree;
    bool shot_attacking = false, hurtable = true;
    auto operator==(const MeterCell&) const -> bool = default;
};

// Ticks that aren't frames of a move. In hitstop both fighters show the same picture again. In a scene freeze the one
// who does the super can go on moving, but neither can act.
enum class Pause : uint8_t { kNone, kHitstop, kSceneFreeze };

struct MoveNumbers {
    int startup = 0;  // the first frame that can hit, counted from 1. 0: none yet
    int active = 0;
    int total = 0;
};

class FrameMeter {
public:
    static constexpr size_t kFighters = 2, kColumns = 60;
    // When nothing changes for longer than this, the rest goes into the last column, so that long moves fit.
    static constexpr int kLongestStretch = 12;
    struct Column {
        std::array<MeterCell, kFighters> cells;
        Pause pause = Pause::kNone;
        int frames = 1;  // more than 1: shortened
    };

    // Call once after each tick of the game. A scene freeze always gets columns, and hitstop if `show_hitstop`.
    void Add(const std::array<FighterFrame, kFighters>& frames, bool show_hitstop) {
        std::array<bool, kFighters> moved = {};
        for (size_t i = 0; i < kFighters; ++i) {
            moved[i] = !m_started || Moved(m_last[i], frames[i]);
        }
        const bool new_picture = moved[0] || moved[1];
        Column column;
        column.pause = PauseOf(frames, new_picture);
        const bool counts = new_picture && column.pause == Pause::kNone;
        for (size_t i = 0; i < kFighters; ++i) {
            if (moved[i]) { CountMove(i, frames[i], counts); }
            column.cells[i] = {
                .phase = PhaseNow(i, frames[i]),
                .shot_attacking = frames[i].shot_attacking,
                .hurtable = frames[i].hurtable,
            };
        }
        if (counts) { ++m_time; }
        CompareRecovery(column, frames);
        const bool shown = column.pause == Pause::kSceneFreeze || (column.pause == Pause::kHitstop && show_hitstop);
        if (counts || shown) { Record(column); }
        for (size_t i = 0; i < kFighters; ++i) { m_phases[i] = column.cells[i].phase; }
        m_last = frames;
        m_started = true;
    }

    [[nodiscard]] auto count() const -> size_t { return m_count; }
    [[nodiscard]] auto column(size_t index) const -> const Column& { return m_columns[index]; }
    // What the first columns have lost at the front, because there is no more room: frames of the same phase, and ticks
    // of the same pause.
    [[nodiscard]] auto dropped(size_t fighter) const -> int { return m_dropped[fighter]; }
    [[nodiscard]] auto dropped_pause() const -> int { return m_dropped_pause; }
    // The move that the fighter does, or did last.
    [[nodiscard]] auto move(size_t fighter) const -> const MoveNumbers& { return m_moves[fighter]; }
    // How many frames earlier the first fighter could act again than the second, after the last hit or block.
    [[nodiscard]] auto advantage() const -> std::optional<int> { return m_advantage; }

private:
    // Actions of LCharacter, seen in recorded fights.
    static constexpr uint16_t kFirstAttack = 33;
    static constexpr uint16_t kFirstGuard = 354, kLastGuard = 355;  // guard up, but nothing blocked yet
    static constexpr uint16_t kLastBlock = 358;
    static constexpr int kIdleColumns = 20;  // then the meter stands still, so that it can be read

    static auto PhaseOf(uint16_t action) -> Phase {
        if (action < kFirstAttack) { return Phase::kFree; }
        if (action < kFirstGuard) { return Phase::kStartup; }
        if (action <= kLastGuard) { return Phase::kFree; }
        return action <= kLastBlock ? Phase::kBlocking : Phase::kHit;
    }
    static auto IsAttack(uint16_t action) -> bool { return PhaseOf(action) == Phase::kStartup; }
    static auto IsStunned(Phase phase) -> bool { return phase == Phase::kBlocking || phase == Phase::kHit; }
    static auto Moved(const FighterFrame& before, const FighterFrame& now) -> bool {
        return before.action != now.action || before.animation != now.animation ||
               before.action_frame != now.action_frame;
    }
    static auto PauseOf(const std::array<FighterFrame, kFighters>& frames, bool new_picture) -> Pause {
        const auto& [first, second] = frames;
        if (first.scene_frozen || second.scene_frozen) { return Pause::kSceneFreeze; }
        return !new_picture && (first.hitstop > 0 || second.hitstop > 0) ? Pause::kHitstop : Pause::kNone;
    }
    // The same move again, straight after itself, only shows in its frames.
    static auto Began(const FighterFrame& before, const FighterFrame& now) -> bool {
        return before.action != now.action ||
               (before.animation == now.animation && now.action_frame < before.action_frame);
    }

    void CountMove(size_t fighter, const FighterFrame& now, bool counts) {
        if (!IsAttack(now.action)) { return; }
        MoveNumbers& move = m_moves[fighter];
        if (!m_started || Began(m_last[fighter], now)) {
            move = {};
            // A projectile that is still out belongs to an earlier move.
            m_old_shot[fighter] = now.shot_attacking;
        }
        if (!counts) { return; }
        ++move.total;
        m_old_shot[fighter] = m_old_shot[fighter] && now.shot_attacking;
        const bool can_hit = now.attacking || (now.shot_attacking && !m_old_shot[fighter]);
        if (can_hit && move.startup == 0) { move.startup = move.total; }
        if (now.attacking) { ++move.active; }
    }

    [[nodiscard]] auto PhaseNow(size_t fighter, const FighterFrame& now) const -> Phase {
        const Phase phase = PhaseOf(now.action);
        if (phase != Phase::kStartup) { return phase; }
        if (now.attacking) { return Phase::kActive; }
        return m_moves[fighter].startup == 0 ? Phase::kStartup : Phase::kRecovery;
    }

    void CompareRecovery(const Column& column, const std::array<FighterFrame, kFighters>& frames) {
        for (size_t i = 0; i < kFighters; ++i) {
            const bool stunned = IsStunned(column.cells[i].phase);
            // Hitstop only goes up when a new hit lands, also in the middle of a combo.
            const bool hit = m_started && stunned && (!IsStunned(m_phases[i]) || frames[i].hitstop > m_last[i].hitstop);
            if (hit) {
                m_comparing = true;
                m_advantage.reset();
                m_free_since = {};
            }
        }
        if (!m_comparing) { return; }
        for (size_t i = 0; i < kFighters; ++i) {
            const Phase phase = column.cells[i].phase;
            // Someone who leaves blocking or being hit with an attack was free to do so.
            const bool acts = IsStunned(m_phases[i]) && !IsStunned(phase);
            if (!m_free_since[i] && (phase == Phase::kFree || acts)) { m_free_since[i] = m_time; }
        }
        const auto [first, second] = m_free_since;
        if (first && second) {
            m_advantage = *second - *first;
            m_comparing = false;
        }
    }

    void DropFirst() {
        const Column& gone = m_columns[0];
        const Column& next = m_columns[1];
        for (size_t i = 0; i < kFighters; ++i) {
            if (gone.cells[i].phase != next.cells[i].phase) {
                m_dropped[i] = 0;
            } else if (gone.pause == Pause::kNone) {
                m_dropped[i] += gone.frames;
            }
        }
        const bool pause_goes_on = gone.pause != Pause::kNone && gone.pause == next.pause;
        m_dropped_pause = pause_goes_on ? m_dropped_pause + gone.frames : 0;
    }

    void Record(const Column& column) {
        const bool idle = column.cells[0].phase == Phase::kFree && column.cells[1].phase == Phase::kFree;
        if (idle && m_idle >= kIdleColumns) { return; }
        if (!idle && m_idle >= kIdleColumns) {
            m_count = 0;
            m_dropped = {};
            m_dropped_pause = 0;
        }
        m_idle = idle ? m_idle + 1 : 0;
        const bool same = m_count > 0 && m_columns[m_count - 1].cells == column.cells && m_columns[m_count - 1].pause == column.pause;
        m_stretch = same ? m_stretch + 1 : 1;
        if (m_stretch > kLongestStretch) {
            ++m_columns[m_count - 1].frames;
            return;
        }
        if (m_count == kColumns) {
            DropFirst();
            std::copy(m_columns.begin() + 1, m_columns.end(), m_columns.begin());
            --m_count;
        }
        m_columns[m_count] = column;
        ++m_count;
    }

    bool m_started = false;
    std::array<FighterFrame, kFighters> m_last;
    std::array<Phase, kFighters> m_phases = {};
    std::array<MoveNumbers, kFighters> m_moves;
    std::array<bool, kFighters> m_old_shot = {};
    std::array<Column, kColumns> m_columns;
    size_t m_count = 0;
    std::array<int, kFighters> m_dropped = {};
    int m_dropped_pause = 0;
    int m_idle = kIdleColumns;
    int m_stretch = 0;  // how many frames the last columns have been the same
    int m_time = 0;  // frames so far
    bool m_comparing = false;
    std::array<std::optional<int>, kFighters> m_free_since;
    std::optional<int> m_advantage;
};

}  // namespace bsr
