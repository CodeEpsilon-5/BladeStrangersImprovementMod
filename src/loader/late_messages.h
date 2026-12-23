#pragma once
// Prevents a crash of the game itself. When both players leave a match at almost the same time, the
// other game's goodbye can arrive after ours took the match off its list, but before it stopped
// listening. The game then looks the match up, finds nothing, and uses that without checking.

namespace bsr {
auto LateMessagesInit() -> bool;
}
