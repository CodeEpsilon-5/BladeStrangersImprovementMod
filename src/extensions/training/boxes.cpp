#include "boxes.h"

#include <algorithm>
#include <cstring>
#include <span>

#include "addresses.h"
#include "fighters.h"
#include "log.h"
#include "pointer.h"

namespace bsr {

BoxList g_boxes;

namespace {

// How each entry in the game's lists begins.
struct GameBox {
    uint32_t object;
    std::array<float, 3> center, half_size;
    uint8_t attack_kind;  // only in the list of attacks
};

void AddBox(BoxList& list, const Box& box) {
    if (list.count < BoxList::kMostBoxes) {
        list.boxes[list.count] = box;
        ++list.count;
    }
}

auto IsThrow(uint8_t attack_kind) -> bool {
    return attack_kind == addr::kAttackKindThrow || attack_kind == addr::kAttackKindOtherThrow;
}

// One of the lists that the game compares.
struct GameList {
    BoxKind kind;
    uintptr_t entries;
    uint32_t count, entry_size;
};

void AddGameList(BoxList& list, const GameList& game) {
    for (uint32_t i = 0; i < std::min(game.count, addr::kBoxListRoom); ++i) {
        GameBox entry = {};
        std::memcpy(&entry, AsPointer<const void*>(game.entries + (uintptr_t{i} * game.entry_size)), sizeof(entry));
        if (entry.object == 0) { continue; }  // taken back
        const bool grabs = game.kind == BoxKind::kAttack && IsThrow(entry.attack_kind);
        AddBox(list, {
                         .object = entry.object,
                         .kind = grabs ? BoxKind::kThrow : game.kind,
                         .center = entry.center,
                         .half_size = entry.half_size,
                     });
    }
}

auto Has(std::span<const Box> boxes, uint32_t object) -> bool {
    return std::ranges::any_of(boxes, [&](const Box& box) -> bool { return box.object == object; });
}

}  // namespace

void BoxesBeforeTick() {
    for (Box& box : std::span(g_boxes.boxes).first(g_boxes.count)) {
        const uintptr_t object = ObjectFromHandle(box.object);
        box.frozen = object != 0 && IsFrozen(object);
    }
}

void CollectBoxes() {
    BoxList list;
    const auto count_at = [](uint32_t rva) -> uint32_t { return *AsPointer<const uint32_t*>(Rva(rva)); };
    const uint32_t half = *AsPointer<const uint8_t*>(Rva(addr::kAttackBoxHalf)) & 1U;
    const auto game_lists = std::to_array<GameList>({
        {
            .kind = BoxKind::kAttack,
            .entries = *AsPointer<const uint32_t*>(Rva(addr::kAttackBoxesPtr)),
            .count = count_at(addr::kAttackBoxCounts + (half * uint32_t{sizeof(uint32_t)})),
            .entry_size = addr::kAttackBoxSize,
        },
        {
            .kind = BoxKind::kGuard,
            .entries = Rva(addr::kGuardBoxes),
            .count = count_at(addr::kGuardBoxCount),
            .entry_size = addr::kAttackBoxSize,
        },
        {
            .kind = BoxKind::kHurt,
            .entries = Rva(addr::kHurtBoxes),
            .count = count_at(addr::kHurtBoxCount),
            .entry_size = addr::kHurtBoxSize,
        },
        {
            .kind = BoxKind::kPush,
            .entries = Rva(addr::kPushBoxes),
            .count = count_at(addr::kPushBoxCount),
            .entry_size = addr::kPushBoxSize,
        },
        {
            .kind = BoxKind::kThrowable,
            .entries = Rva(addr::kThrowableBoxes),
            .count = count_at(addr::kThrowableBoxCount),
            .entry_size = addr::kHurtBoxSize,
        },
    });
    for (const GameList& game_list : game_lists) { AddGameList(list, game_list); }
    // The game leaves out objects that stand still. What they had stays on the screen.
    const auto updated = std::span(list.boxes).first(list.count);
    for (const Box& box : std::span(g_boxes.boxes).first(g_boxes.count)) {
        if (box.frozen && !Has(updated, box.object)) { AddBox(list, box); }
    }
    g_boxes = list;
}

}  // namespace bsr
