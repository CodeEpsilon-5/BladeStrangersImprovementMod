#pragma once

namespace bsr {

// The game's tick, 60 times a second. Hands it to the extension that wants to replay ticks, if there is one.
auto GameTickInit() -> bool;

}  // namespace bsr
