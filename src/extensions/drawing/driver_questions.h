#pragma once

namespace bsr {

// The game asks the graphics driver the same questions many times per frame, and has to wait for each
// answer. This answers the repeated ones itself. The picture stays the same.
//
// Call before the game sets up OpenGL. Returns false if nothing could be changed.
auto DriverQuestionsInit() -> bool;

// Both can change at any time.
void SetRememberAnswers(bool remember);
void SetSkipErrorChecks(bool skip);

}  // namespace bsr
