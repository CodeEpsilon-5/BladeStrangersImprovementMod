#pragma once

namespace bsr {

// Of winmm.dll, which loads the rest. The rollback has its own, in rollback_version.h. The version of the
// interface between the two is in bsim_extension.h.
constexpr const char* kLoaderVersion = "0.6.1";
// Players can only have a rematch together if this is the same for both. Raise it whenever the messages
// about rematches change.
constexpr int kRematchProtocol = 8;

}  // namespace bsr
