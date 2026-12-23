#include "match_wins.h"

#include <algorithm>
#include <optional>
#include <vector>

#include "addresses.h"
#include "hud_view.h"
#include "lobby.h"
#include "log.h"
#include "match_session.h"
#include "pointer.h"

namespace bsr {
namespace {

// LGameMode_battle, as in rematch.cpp
constexpr uint32_t kGameType = 0x3C, kRoom = 0x0C, kCasual = 0x0D, kWinsNeeded = 0x64;
constexpr uint32_t kIntroState = 9;  // the first state of a round with a picture

auto Read32(uintptr_t address) -> uint32_t { return *AsPointer<const uint32_t*>(address); }

// Per person, not per side: who is P1 can change between matches. In a bigger room there is one
// for everyone we have played.
struct Score {
    uint64_t opponent = 0;
    int mine = 0, theirs = 0, matches = 0;  // draws are matches without a winner
};
uint64_t g_lobby = 0;
std::vector<Score> g_scores;

// Forgets everyone who has left the lobby, and everything if we have.
void FollowLobby() {
    const Lobby& lobby = CurrentLobby();
    if (lobby.id != g_lobby) g_scores.clear();
    g_lobby = lobby.id;
    std::erase_if(g_scores, [&](const Score& score) {
        return std::none_of(lobby.players.begin(), lobby.players.end(), [&](const LobbyPlayer& player) { return player.id == score.opponent; });
    });
}

// Against the player in this match, or nullptr if we aren't in one with someone from the lobby. With a
// score, match->local_player is 0 or 1. Use that one: the network thread can end the match at any
// moment, so asking for the current match again may give another answer.
auto ScoreIn(const std::optional<MatchSession>& match) -> Score* {
    FollowLobby();
    const uint64_t opponent = match ? match->Opponent() : 0;
    if (!opponent) return nullptr;
    const auto& players = CurrentLobby().players;
    if (std::none_of(players.begin(), players.end(),
                     [&](const LobbyPlayer& player) { return !player.self && player.id == opponent; }))
        return nullptr;
    auto entry =
        std::find_if(g_scores.begin(), g_scores.end(), [&](const Score& score) { return score.opponent == opponent; });
    if (entry == g_scores.end()) entry = g_scores.insert(g_scores.end(), {opponent});
    return &*entry;
}

}  // namespace

void MatchWinsCount(int winner) {
    const auto match = CurrentMatchSession();
    Score* score = ScoreIn(match);
    if (!match || !score) return;
    ++score->matches;
    if (winner >= 0) ++(winner == match->local_player ? score->mine : score->theirs);
    Log("match wins: we have %d, the other player %d, after %d matches", score->mine, score->theirs, score->matches);
}

auto MatchWinsUpdate() -> bool {
    FollowLobby();
    const uintptr_t battle = Read32(Rva(addr::kBattleModePtr));
    if (!battle || Read32(battle + addr::kBattleState) < kIntroState) return false;
    const uint32_t type = Read32(battle + kGameType);
    return (type == kRoom || type == kCasual) && ScoreIn(CurrentMatchSession());
}

void MatchWinsDraw() {
    const auto match = CurrentMatchSession();
    const Score* score = ScoreIn(match);
    if (!match || !score) return;
    const int local_player = match->local_player;
    int wins[2];
    wins[local_player] = score->mine;
    wins[1 - local_player] = score->theirs;
    const uintptr_t battle = Read32(Rva(addr::kBattleModePtr));  // MatchWinsUpdate has checked it
    DrawMatchWins(ImGui::GetBackgroundDrawList(), ImGui::GetIO().DisplaySize, wins, score->matches,
                  int(Read32(battle + kWinsNeeded)));
}

}  // namespace bsr
