#pragma once

namespace bsr {

struct TrainingKeys {
    bool save = false, load = false, pause = false, step = false, boxes = false, meter = false;
};
constexpr const char* kKeyHelp =
    "Insert: save state   Delete: load state   Home: pause / play   End: next frame   Page Up: boxes   Page Down: meter";

// What was pressed since the last call. Only while the game's window is in front. Call once per frame.
auto ReadTrainingKeys() -> TrainingKeys;

}  // namespace bsr
