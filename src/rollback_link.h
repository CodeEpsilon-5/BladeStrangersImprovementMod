#pragma once
#include "bsim_extension.h"

namespace bsr {

// winmm.dll, seen from bsim_rollback.dll. Set by BsimLoad before anything else runs. Log and HookGame
// go through it too.
extern const BsimCore* g_core;

}  // namespace bsr
