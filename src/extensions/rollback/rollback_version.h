#pragma once

namespace bsr {

// Of bsim_rollback.dll. winmm.dll has its own, in loader_version.h.
constexpr const char* kRollbackVersion = "0.5.2";
// Players can only use rollback together if this is the same for both. Raise it whenever the
// network messages change, or anything that changes how the fight plays out.
constexpr int kProtocol = 8;

}  // namespace bsr
