// The frame meter with made-up moves whose numbers we know.
#include "frame_meter.h"

#include <cstdio>
#include <cstdlib>
#include <optional>

namespace {

constexpr uint16_t kIdle = 1, kAttack = 101, kOtherAttack = 121, kBlock = 357, kHit = 359;
constexpr int16_t kNoHitstop = -1;

void Check(int found, int expected, const char* what) {
    if (found != expected) {
        std::printf("WRONG: %s is %d, not %d\n", what, found, expected);
        std::exit(1);
    }
}

// Two fighters whose actions go on by one frame per tick, like in the game.
class Fight {
public:
    void Start(size_t fighter, uint16_t action) {
        m_frames[fighter] = {.action = action, .animation = action, .action_frame = 0, .hitstop = kNoHitstop};
    }
    auto fighter(size_t index) -> bsr::FighterFrame& { return m_frames[index]; }
    void Tick(int count = 1) {
        for (int i = 0; i < count; ++i) {
            for (bsr::FighterFrame& frame : m_frames) {
                if (frame.hitstop <= 0) { ++frame.action_frame; }
            }
            meter.Add(m_frames, show_hitstop);
        }
    }
    void Hitstop(int16_t ticks) {
        for (int16_t left = ticks; left > 0; --left) {
            for (bsr::FighterFrame& frame : m_frames) { frame.hitstop = left; }
            Tick();
        }
        for (bsr::FighterFrame& frame : m_frames) { frame.hitstop = kNoHitstop; }
    }

    bsr::FrameMeter meter;
    bool show_hitstop = false;

private:
    std::array<bsr::FighterFrame, bsr::FrameMeter::kFighters> m_frames;
};

// All frames that the columns stand for.
auto Frames(const bsr::FrameMeter& meter) -> int {
    int frames = 0;
    for (size_t i = 0; i < meter.count(); ++i) { frames += meter.column(i).frames; }
    return frames;
}

auto Standing() -> Fight {
    Fight fight;
    fight.Start(0, kIdle);
    fight.Start(1, kIdle);
    fight.Tick(3);
    return fight;
}

// 5 frames before the first that hits, 3 that hit, `recovery` after them. The other one is stunned for `stun`.
auto Advantage(uint16_t stun_action, int recovery, int stun, int16_t hitstop) -> int {
    Fight fight = Standing();
    fight.Start(0, kAttack);
    fight.Tick(5);
    fight.fighter(0).attacking = true;
    fight.Tick();  // hits
    fight.Start(1, stun_action);
    fight.Hitstop(hitstop);
    fight.Tick(2);
    fight.fighter(0).attacking = false;
    const int stun_left = stun - 2;
    for (int i = 0; i < 100 && !fight.meter.advantage(); ++i) {
        if (i == recovery) { fight.Start(0, kIdle); }
        if (i == stun_left) { fight.Start(1, kIdle); }
        fight.Tick();
    }
    Check(fight.meter.move(0).startup, 6, "startup");
    Check(fight.meter.move(0).active, 3, "active");
    Check(fight.meter.move(0).total, 8 + recovery, "total");
    return fight.meter.advantage().value_or(1000);
}

void TestAdvantage() {
    Check(Advantage(kHit, 10, 20, 8), 8, "advantage after a hit");
    Check(Advantage(kBlock, 20, 15, 8), -7, "advantage after a block");
    Check(Advantage(kBlock, 20, 15, 0), -7, "advantage without hitstop");
    Check(Advantage(kHit, 10, 12, 30), 0, "no advantage");
}

void TestProjectile() {
    Fight fight = Standing();
    fight.Start(0, kAttack);
    fight.Tick(9);
    fight.fighter(0).shot_attacking = true;
    fight.Tick(11);
    Check(fight.meter.move(0).startup, 10, "startup of a projectile");
    // The next move begins while the projectile is still out.
    fight.Start(0, kOtherAttack);
    fight.Tick(4);
    Check(fight.meter.move(0).startup, 0, "startup with an old projectile");
    fight.fighter(0).attacking = true;
    fight.Tick();
    Check(fight.meter.move(0).startup, 5, "startup of the move after it");
}

void TestSameMoveAgain() {
    Fight fight = Standing();
    fight.Start(0, kAttack);
    fight.Tick(12);
    fight.Start(0, kAttack);
    fight.Tick(4);
    Check(fight.meter.move(0).total, 4, "total of the same move again");
}

void TestPauses() {
    Fight fight = Standing();
    fight.show_hitstop = true;
    fight.Start(0, kAttack);
    fight.Tick(5);
    // A scene freeze: nothing moves, and it isn't hitstop.
    for (int i = 0; i < 40; ++i) {
        for (size_t fighter = 0; fighter < 2; ++fighter) {
            fight.fighter(fighter).scene_frozen = true;
            --fight.fighter(fighter).action_frame;
        }
        if (i >= 20) { ++fight.fighter(0).action_frame; }  // the one who does the super moves on
        fight.Tick();
    }
    for (size_t fighter = 0; fighter < 2; ++fighter) { fight.fighter(fighter).scene_frozen = false; }
    fight.Tick(3);
    fight.Hitstop(8);
    std::array<int, 3> frames = {};
    for (size_t i = 0; i < fight.meter.count(); ++i) {
        const auto& column = fight.meter.column(i);
        frames[size_t(column.pause)] += column.frames;
    }
    Check(frames[0], 8, "frames of the move");
    Check(frames[1], 8, "ticks of hitstop");
    Check(frames[2], 40, "ticks of the scene freeze");
    Check(fight.meter.move(0).total, 8, "total without the pauses");
}

void TestDropped() {
    Fight fight = Standing();
    fight.Start(0, kAttack);
    fight.Start(1, kHit);
    for (int i = 0; i < 200; ++i) {  // one long stretch that can't be shortened
        fight.fighter(1).hurtable = i % 2 == 0;
        fight.Tick();
    }
    Check(fight.meter.dropped(0) + Frames(fight.meter), 200, "length of a move that is partly out of sight");
    Check(fight.meter.dropped(1) + Frames(fight.meter), 200, "length of a hit that is partly out of sight");
    fight.Start(0, kOtherAttack);
    fight.fighter(0).attacking = true;
    for (int i = 0; i < 100; ++i) {
        fight.fighter(1).hurtable = i % 2 == 0;
        fight.Tick();
    }
    Check(fight.meter.dropped(0) + Frames(fight.meter), 100, "length once an older part is gone");
    Check(fight.meter.dropped(1) + Frames(fight.meter), 300, "length of what still goes on");
}

void TestColumns() {
    Fight fight = Standing();
    fight.Tick(200);
    Check(int(fight.meter.count()), 0, "columns before anything happens");
    fight.Start(0, kAttack);
    fight.Tick(10);
    fight.Hitstop(12);  // not frames of the move
    Check(int(fight.meter.count()), 10, "columns of the move");
    fight.Start(0, kIdle);
    fight.Tick(200);
    const auto after = int(fight.meter.count());
    fight.Tick(50);
    Check(int(fight.meter.count()), after, "columns once both stand still");
    fight.Start(1, kAttack);
    fight.Tick(500);
    Check(int(fight.meter.count()), bsr::FrameMeter::kLongestStretch, "columns of a long move");
    Check(Frames(fight.meter), 500, "frames of a long move");
    for (int i = 0; i < 100; ++i) {  // something new every frame
        fight.fighter(1).hurtable = i % 2 == 0;
        fight.Tick();
    }
    Check(int(fight.meter.count()), int(bsr::FrameMeter::kColumns), "columns once it is full");
    Check(Frames(fight.meter), int(bsr::FrameMeter::kColumns), "frames once it is full");
}

}  // namespace

auto main() -> int {
    TestAdvantage();
    TestProjectile();
    TestSameMoveAgain();
    TestPauses();
    TestDropped();
    TestColumns();
    std::puts("frame meter: OK");
    return 0;
}
