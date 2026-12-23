#pragma once
#include <cstdint>
#include <functional>
#include <optional>

namespace bsr {

// One round of an online match, played with rollback instead of the game's own netcode.
//
// The game synchronizes both players anew for each round. A moment after that, online.cpp
// starts this on both sides, on the same tick. From then on GekkoNet exchanges the inputs, and
// the game's own exchange stands still. When the round is over on a tick that can't change any
// more, both sides play up to the same last tick and give control back to the game, which then
// ends the round the way it always does.
//
// If the other side doesn't answer, no tick has been played yet, so the game just carries on.
struct OnlineRoundSetup {
    uint64_t peer;
    int local_player;   // 0 or 1
    uint32_t round_id;  // the same on both sides, different for every round
};
void OnlineRoundStart(const OnlineRoundSetup& setup);
bool OnlineRoundRunning();
bool OnlineRoundMayTick();  // what the game's own "may this tick run" has to answer meanwhile
void OnlineRoundTick(const std::function<void()>& tick);  // instead of the game's own tick
// For showing on the screen. The newest second of the round, or nothing if none is played with
// rollback right now. Call it from the game's thread, which also draws the frame.
struct OnlineRoundStatus {
    float ping_ms;
    int input_delay;
    int rollback;  // ticks taken back by the longest rollback, 0 = none
};
std::optional<OnlineRoundStatus> CurrentRoundStatus();
void OnlineRoundCancel(const char* why);
// Call on every tick outside of a round: the other side may still need our last inputs.
void OnlineRoundIdle();
// Call before each tick of the game's own netcode. If a round broke off halfway, both sides are
// on different ticks and the game would wait 30 s for an input that can't come: this makes it
// report the connection error and leave right away.
void OnlineRoundBeforeNativeTick();

// The link, in online.cpp. Packets for another round or from anyone else never get here.
void SendToPeer(uint64_t peer, uint32_t round_id, const void* data, uint32_t size);
void ReceiveFromPeer(uint64_t peer);  // calls OnlineRoundPacket for each packet that has arrived
void OnlineRoundPacket(uint32_t round_id, const void* data, uint32_t size);
void OnlineRoundRefused(uint32_t round_id);  // the other side plays this round without rollback
uint32_t FightChecksum();  // the parts of the fight that are equal on every PC

}  // namespace bsr
