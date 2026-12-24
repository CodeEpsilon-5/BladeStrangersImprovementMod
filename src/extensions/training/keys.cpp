#include "keys.h"

#include <windows.h>

#include "key.h"

namespace bsr {

auto ReadTrainingKeys() -> TrainingKeys {
    static Key save(VK_INSERT);
    static Key load(VK_DELETE);
    static Key pause(VK_HOME);
    static Key step(VK_END);
    static Key boxes(VK_PRIOR);
    static Key meter(VK_NEXT);
    const bool in_front = GameIsInFront();
    return {
        .save = save.Pressed(in_front),
        .load = load.Pressed(in_front),
        .pause = pause.Pressed(in_front),
        .step = step.Pressed(in_front, true),
        .boxes = boxes.Pressed(in_front),
        .meter = meter.Pressed(in_front),
    };
}

}  // namespace bsr
