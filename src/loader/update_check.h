#pragma once
#include <vector>

#include "released_versions.h"

namespace bsr {

// Looks once, on a thread of its own, whether GitHub has a newer release. It only tells the player: it never downloads
// or installs the mod. Release candidates don't count. Call it after the extensions are loaded.
void UpdateCheckStart();

// The installed parts that have a newer version. Empty until the check is done, and if it failed. The game's thread only.
auto OldParts() -> const std::vector<OldPart>&;

}  // namespace bsr
