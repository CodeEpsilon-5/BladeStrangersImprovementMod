#include "match_wins.h"

#include <algorithm>
#include <vector>

#include "addresses.h"
#include "hud_view.h"
#include "lobby.h"
#include "log.h"
#include "match_session.h"

namespace bsr {
namespace {

// LGameMode_battle, as in rematch.cpp
constexpr uint32_t kGameType = 0x3C, kRoom = 0x0C, kCasual = 0x0D, kWinsNeeded = 0x64;
constexpr uint32_t kIntroState = 9;  // the first state of a round with a picture

uint32_t Read32(uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); }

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
    const Lobby& l = CurrentLobby();
    if (l.id != g_lobby) g_scores.clear();
    g_lobby = l.id;
    std::erase_if(g_scores, [&](const Score& s) {
        return std::none_of(l.players.begin(), l.players.end(), [&](const LobbyPlayer& p) { return p.id == s.opponent; });
    });
}

// Against the player in the current match, or nullptr if we aren't in one with someone from the lobby.
Score* CurrentScore() {
    FollowLobby();
    const auto match = CurrentMatchSession();
    const uint64_t opponent = match ? match->Opponent() : 0;
    if (!opponent) return nullptr;
    const auto& players = CurrentLobby().players;
    if (std::none_of(players.begin(), players.end(), [&](const LobbyPlayer& p) { return !p.self && p.id == opponent; }))
        return nullptr;
    auto it = std::find_if(g_scores.begin(), g_scores.end(), [&](const Score& s) { return s.opponent == opponent; });
    if (it == g_scores.end()) it = g_scores.insert(g_scores.end(), {opponent});
    return &*it;
}

// 0 for P1, 1 for P2, -1 if we aren't playing online.
int LocalPlayer() {
    const auto match = CurrentMatchSession();
    return match ? match->local_player : -1;
}

}  // namespace

void MatchWinsCount(int winner) {
    Score* score = CurrentScore();
    if (!score) return;
    ++score->matches;
    if (winner >= 0) ++(winner == LocalPlayer() ? score->mine : score->theirs);
    Log("match wins: we have %d, the other player %d, after %d matches", score->mine, score->theirs, score->matches);
}

bool MatchWinsUpdate() {
    FollowLobby();
    const uintptr_t battle = Read32(Rva(addr::kBattleModePtr));
    if (!battle || Read32(battle + addr::kBattleState) < kIntroState) return false;
    const uint32_t type = Read32(battle + kGameType);
    return (type == kRoom || type == kCasual) && CurrentScore();
}

void MatchWinsDraw() {
    const Score* score = CurrentScore();
    if (!score) return;
    const int me = LocalPlayer();
    int wins[2];
    wins[me] = score->mine;
    wins[1 - me] = score->theirs;
    const uintptr_t battle = Read32(Rva(addr::kBattleModePtr));  // MatchWinsUpdate has checked it
    DrawMatchWins(ImGui::GetBackgroundDrawList(), ImGui::GetIO().DisplaySize, wins, score->matches,
                  int(Read32(battle + kWinsNeeded)));
}

}  // namespace bsr
