#pragma once

namespace bsr {

// The game's tick, 60 times a second. Hands it to the extensions that want to run around it.
auto GameTickInit() -> bool;

}  // namespace bsr
