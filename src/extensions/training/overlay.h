#pragma once
#include <windows.h>

#include "boxes.h"
#include "frame_meter.h"

namespace bsr {

struct OverlayOptions {
    bool boxes = true;        // attacks, throws and where fighters can be hit
    bool other_boxes = false;  // pushing, guarding and being thrown
    bool meter = true;
    bool keys = true;  // which key does what
};

// `message` is a short line, or empty.
void DrawOverlay(HDC device_context, const OverlayOptions& options, const BoxList& boxes, const FrameMeter& meter,
                 const char* message);

}  // namespace bsr
