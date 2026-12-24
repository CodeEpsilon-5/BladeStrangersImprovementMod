#include "overlay.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>

#include "addresses.h"
#include "canvas.h"
#include "keys.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr Color kWhite = {.red = 255, .green = 255, .blue = 255, .alpha = 255};
constexpr Color kBlack = {.red = 0, .green = 0, .blue = 0, .alpha = 255};
constexpr Color kPanel = {.red = 0, .green = 0, .blue = 0, .alpha = 170};
constexpr Color kRed = {.red = 235, .green = 50, .blue = 60, .alpha = 255};
constexpr Color kOrange = {.red = 255, .green = 160, .blue = 30, .alpha = 255};
constexpr Color kGreen = {.red = 50, .green = 175, .blue = 95, .alpha = 255};
constexpr Color kBlue = {.red = 55, .green = 115, .blue = 215, .alpha = 255};
constexpr Color kYellow = {.red = 240, .green = 210, .blue = 60, .alpha = 255};
constexpr Color kPurple = {.red = 170, .green = 90, .blue = 220, .alpha = 255};
constexpr Color kCyan = {.red = 60, .green = 200, .blue = 220, .alpha = 255};
constexpr Color kGray = {.red = 60, .green = 60, .blue = 66, .alpha = 255};
constexpr Color kPale = {.red = 215, .green = 205, .blue = 255, .alpha = 255};
constexpr Color kLightGray = {.red = 190, .green = 190, .blue = 195, .alpha = 255};

// ---- Boxes

constexpr uint8_t kBoxFill = 55;
constexpr float kBoxLine = 2;

auto BoxColor(BoxKind kind) -> Color {
    switch (kind) {
        case BoxKind::kPush: return kLightGray;
        case BoxKind::kThrowable: return kYellow;
        case BoxKind::kGuard: return kCyan;
        case BoxKind::kHurt: return kGreen;
        case BoxKind::kAttack: return kRed;
        case BoxKind::kThrow: return kPurple;
    }
    return kWhite;
}
auto IsMainBox(BoxKind kind) -> bool {
    return kind == BoxKind::kHurt || kind == BoxKind::kAttack || kind == BoxKind::kThrow;
}

using Matrix = std::array<std::array<float, 4>, 4>;  // rows

// Where the camera of the fighters shows a place. Nothing if it is behind the camera.
auto OnScreen(const Matrix& camera, const Canvas& canvas, const std::array<float, 3>& place) -> std::optional<Point> {
    const auto times = [&](const std::array<float, 4>& row) -> float {
        return (row[0] * place[0]) + (row[1] * place[1]) + (row[2] * place[2]) + row[3];
    };
    const float depth = times(camera[3]);
    if (depth <= 0) { return std::nullopt; }
    return Point{
        .x = ((times(camera[0]) / depth) + 1) / 2 * canvas.width(),
        .y = (1 - (times(camera[1]) / depth)) / 2 * Canvas::kHeight,
    };
}

void DrawBox(const Canvas& canvas, const Matrix& camera, const Box& box) {
    const auto& [middle_x, middle_y, middle_z] = box.center;
    const float half_width = box.half_size[0];
    const float half_height = box.half_size[1];
    const auto top_left = OnScreen(camera, canvas, {middle_x - half_width, middle_y + half_height, middle_z});
    const auto bottom_right = OnScreen(camera, canvas, {middle_x + half_width, middle_y - half_height, middle_z});
    if (!top_left || !bottom_right) { return; }
    Color color = BoxColor(box.kind);
    Outline(*top_left, *bottom_right, kBoxLine, color);
    if (IsMainBox(box.kind)) {
        color.alpha = kBoxFill;
        Fill(*top_left, *bottom_right, color);
    }
}

void DrawBoxes(const Canvas& canvas, const BoxList& list, bool other_boxes) {
    const auto camera = *AsPointer<const uint32_t*>(Rva(addr::kFightCameraPtr));
    if (camera == 0) { return; }
    const Matrix& matrix = *AsPointer<const Matrix*>(camera + addr::kCameraMatrix);
    // Attacks last, over everything else.
    constexpr std::array kOrder = {
        BoxKind::kPush, BoxKind::kThrowable, BoxKind::kGuard, BoxKind::kHurt, BoxKind::kThrow, BoxKind::kAttack,
    };
    for (const BoxKind kind : kOrder) {
        if (!other_boxes && !IsMainBox(kind)) { continue; }
        for (const Box& box : std::span(list.boxes).first(list.count)) {
            if (box.kind == kind) { DrawBox(canvas, matrix, box); }
        }
    }
}

// ---- Frame meter

constexpr float kCellWidth = 8, kCellHeight = 15, kCellGap = 1;
constexpr float kMeterWidth = kCellWidth * static_cast<float>(FrameMeter::kColumns);
constexpr float kMeterTop = 655, kTextSize = 15, kTextGap = 17, kRowStep = kCellHeight + 2, kMargin = 6;
constexpr size_t kCutBefore = 3;  // cells between the cut and the last one, for the number
constexpr float kStripe = 3;  // thin lines in a cell

auto PhaseColor(Phase phase) -> Color {
    switch (phase) {
        case Phase::kFree: return kGray;
        case Phase::kStartup: return kGreen;
        case Phase::kActive: return kRed;
        case Phase::kRecovery: return kBlue;
        case Phase::kBlocking: return kYellow;
        case Phase::kHit: return kOrange;
    }
    return kGray;
}

auto CellColor(Phase phase, Pause pause) -> Color {
    Color color = PhaseColor(phase);
    if (pause == Pause::kSceneFreeze) { return kPale; }
    if (pause == Pause::kHitstop) {
        color.red /= 2;
        color.green /= 2;
        color.blue /= 2;
    }
    return color;
}
// For a number on a cell.
auto TextColor(Phase phase, Pause pause) -> Color {
    const bool bright = phase == Phase::kBlocking || phase == Phase::kHit;
    return pause == Pause::kSceneFreeze || (bright && pause == Pause::kNone) ? kBlack : kWhite;
}

void DrawNumber(Point end, int cells, const std::string& text, Color color) {
    constexpr float kSize = 13;
    constexpr float kFromTop = 1;
    const float width = TextWidth(kSize, text);
    if (width > static_cast<float>(cells) * kCellWidth) { return; }
    Write({.x = end.x - width, .y = end.y + kFromTop}, kSize, color, text);
}

// A gap in a stretch that is shortened. The number at the end of it says how long it really is.
void DrawCut(Point corner) {
    constexpr float kWidth = 2;
    Fill({.x = corner.x - kCellGap - kWidth, .y = corner.y}, {.x = corner.x, .y = corner.y + kCellHeight}, kBlack);
    const float middle = corner.x - kCellGap - (kWidth / 2);
    Fill({.x = middle, .y = corner.y}, {.x = middle + 1, .y = corner.y + kCellHeight}, kWhite);
}

void DrawCell(const MeterCell& cell, Pause pause, Point corner) {
    const Point end = {.x = corner.x + kCellWidth - kCellGap, .y = corner.y + kCellHeight};
    Fill(corner, end, CellColor(cell.phase, pause));
    if (!cell.hurtable) { Fill(corner, {.x = end.x, .y = corner.y + kStripe}, kWhite); }
    if (cell.shot_attacking) { Fill({.x = corner.x, .y = end.y - kStripe}, end, kRed); }
}

void DrawRow(const FrameMeter& meter, size_t fighter, Point corner) {
    const auto left_of = [&](size_t index) -> float { return corner.x + (static_cast<float>(index) * kCellWidth); };
    for (size_t i = meter.count(); i < FrameMeter::kColumns; ++i) {
        constexpr Color kEmpty = {.red = 30, .green = 30, .blue = 34, .alpha = 200};
        Fill({.x = left_of(i), .y = corner.y},
             {.x = left_of(i) + kCellWidth - kCellGap, .y = corner.y + kCellHeight}, kEmpty);
    }
    int cells = 0;   // of the same color, without a break
    int paused = meter.dropped_pause();   // ticks of the pause that these are, if they are one
    int frames = meter.dropped(fighter);  // of the same phase. It goes on after a pause
    for (size_t i = 0; i < meter.count(); ++i) {
        const FrameMeter::Column& column = meter.column(i);
        const MeterCell& cell = column.cells[fighter];
        const bool in_pause = column.pause != Pause::kNone;
        DrawCell(cell, column.pause, {.x = left_of(i), .y = corner.y});
        ++cells;
        (in_pause ? paused : frames) += column.frames;
        if (column.frames > 1 && i >= kCutBefore) { DrawCut({.x = left_of(i - kCutBefore), .y = corner.y}); }

        const FrameMeter::Column* const next = i + 1 < meter.count() ? &meter.column(i + 1) : nullptr;
        const bool phase_ends = next == nullptr || next->cells[fighter].phase != cell.phase;
        if (!phase_ends && next->pause == column.pause) { continue; }
        // The length of each stretch stands at its end. A phase that goes on after a pause gets it there.
        const Point end = {.x = left_of(i + 1) - kCellGap, .y = corner.y};
        const Color color = TextColor(cell.phase, column.pause);
        if (in_pause) {
            DrawNumber(end, cells, std::to_string(paused), color);
        } else if (phase_ends && cell.phase != Phase::kFree) {
            DrawNumber(end, cells, std::to_string(frames), color);
        }
        cells = 0;
        paused = 0;
        if (phase_ends) { frames = 0; }
    }
}

auto MoveText(const FrameMeter& meter, size_t fighter) -> std::string {
    const MoveNumbers& move = meter.move(fighter);
    std::string text = "Startup " + (move.startup > 0 ? std::to_string(move.startup) : std::string("-"));
    text += "  Active " + (move.active > 0 ? std::to_string(move.active) : std::string("-"));
    text += "  Total " + (move.total > 0 ? std::to_string(move.total) : std::string("-"));
    if (const std::optional<int> advantage = meter.advantage(); advantage) {
        const int own = fighter == 0 ? *advantage : -*advantage;
        text += std::string("  Advantage ") + (own > 0 ? "+" : "") + std::to_string(own);
    }
    return text;
}

void DrawMeter(const Canvas& canvas, const FrameMeter& meter) {
    const Point corner = {.x = (canvas.width() - kMeterWidth) / 2, .y = kMeterTop};
    const float bottom = corner.y + kRowStep + kCellHeight;
    Fill({.x = corner.x - kMargin, .y = corner.y - kTextGap - kMargin},
                {.x = corner.x + kMeterWidth + kMargin, .y = bottom + kTextGap + kMargin}, kPanel);
    Write({.x = corner.x, .y = corner.y - kTextGap}, kTextSize, kWhite, "P1  " + MoveText(meter, 0));
    DrawRow(meter, 0, corner);
    DrawRow(meter, 1, {.x = corner.x, .y = corner.y + kRowStep});
    Write({.x = corner.x, .y = bottom + 2}, kTextSize, kWhite, "P2  " + MoveText(meter, 1));
}

// At the top edge, where the game shows nothing.
void DrawKeys(const Canvas& canvas) {
    constexpr float kSize = 13;
    const float width = TextWidth(kSize, kKeyHelp);
    const float left = (canvas.width() - width) / 2;
    Fill({.x = left - kMargin, .y = 0}, {.x = left + width + kMargin, .y = kSize + 2}, kPanel);
    Write({.x = left, .y = 1}, kSize, kWhite, kKeyHelp);
}

}  // namespace

void DrawOverlay(HDC device_context, const OverlayOptions& options, const BoxList& boxes, const FrameMeter& meter,
                 const char* message) {
    const std::string text = message;
    if (!options.boxes && !options.other_boxes && !options.meter && !options.keys && text.empty()) { return; }
    const Canvas canvas(device_context);
    if (!canvas.ready()) { return; }
    if (options.boxes) { DrawBoxes(canvas, boxes, options.other_boxes); }
    if (options.meter) { DrawMeter(canvas, meter); }
    if (options.keys) { DrawKeys(canvas); }
    if (!text.empty()) {
        constexpr float kSize = 20;
        constexpr float kTop = 245;  // below the damage that training mode shows
        const float width = TextWidth(kSize, text);
        const float left = (canvas.width() - width) / 2;
        Fill({.x = left - kMargin, .y = kTop - kMargin},
                    {.x = left + width + kMargin, .y = kTop + kSize + kMargin}, kPanel);
        Write({.x = left, .y = kTop}, kSize, kWhite, text);
    }
}

}  // namespace bsr
