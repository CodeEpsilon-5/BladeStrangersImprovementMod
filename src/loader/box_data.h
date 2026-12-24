#pragma once
// Checks the hitbox data of a fighter (the game's .rbox files) before the game uses it. The game
// looks things up in it without checking, and crashes if a part is missing. No Windows here, so
// tests/box_data_test.cpp can run it.
#include <cstdint>
#include <cstring>
#include <span>

namespace bsr {

struct BoxDataCheck {
    const char* problem = nullptr;  // nullptr: complete
    uint32_t animation = 0;         // the first one with a problem, if it is about one
    uint32_t empty_from = 0;        // only zeros from here to the end
    uint32_t checksum = 0;          // the same on every PC with the same file
};

// The header: "RBOX", and at +8 the size of the file. Tables are given as offsets into the file.
constexpr uint32_t kBoxHeaderSize = 0x30;
constexpr uint32_t kBoxFileSize = 0x08;
constexpr uint32_t kBoxMostBytes = 0x100000;  // the game's biggest file has 67 KB

class BoxData {
public:
    explicit BoxData(std::span<const uint8_t> bytes) : bytes_(bytes) {}

    [[nodiscard]] auto Check() const -> BoxDataCheck {
        BoxDataCheck result;
        result.checksum = Checksum();
        result.empty_from = EmptyFrom();
        result.problem = FindProblem(result.animation);
        return result;
    }

    [[nodiscard]] auto Checksum() const -> uint32_t {  // FNV-1a
        constexpr uint32_t kStart = 0x811C9DC5;
        constexpr uint32_t kPrime = 0x01000193;
        uint32_t hash = kStart;
        for (const uint8_t byte : bytes_) {
            hash = (hash ^ byte) * kPrime;
        }
        return hash;
    }

private:
    static constexpr uint32_t kAnimationIds = 0x0C;  // how many (16 bits), and from +4 their ids
    static constexpr uint32_t kTrackCount = 0x1A;
    static constexpr uint32_t kBoxCount = 0x1C;
    static constexpr uint32_t kAnimationTable = 0x20;
    static constexpr uint32_t kTrackTable = 0x24;
    static constexpr uint32_t kBoxTable = 0x28;
    static constexpr uint32_t kEntry = 4;  // bytes per entry of a table

    template <typename Number>
    [[nodiscard]] auto Read(uint64_t offset, Number& value) const -> bool {
        if (offset + sizeof(Number) > bytes_.size()) {
            return false;
        }
        std::memcpy(&value, bytes_.data() + offset, sizeof(Number));
        return true;
    }

    [[nodiscard]] auto EmptyFrom() const -> uint32_t {
        size_t end = bytes_.size();
        while (end > 0 && bytes_[end - 1] == 0) {
            --end;
        }
        return static_cast<uint32_t>(end);
    }

    // An animation or a track: at +2 how many numbers it has, and from +4 those. Each one is an
    // index into the next table, up to and including `last`.
    [[nodiscard]] auto ListIsGood(uint32_t table, uint32_t index, uint16_t last) const -> bool {
        uint32_t list = 0;
        uint16_t count = 0;
        if (!Read(uint64_t{table} + (uint64_t{index} * kEntry), list) || list < kBoxHeaderSize ||
            !Read(uint64_t{list} + 2, count)) {
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            uint16_t number = 0;
            if (!Read(uint64_t{list} + 4 + (uint64_t{i} * 2), number) || number > last) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] auto FindProblem(uint32_t& animation) const -> const char* {
        constexpr uint32_t kMagic = 0x584F4252;  // "RBOX"
        uint32_t magic = 0;
        uint32_t size = 0;
        uint32_t ids = 0;
        uint32_t animations = 0;
        uint32_t tracks = 0;
        uint32_t boxes = 0;
        uint16_t animation_count = 0;
        uint16_t last_track = 0;
        uint16_t last_box = 0;
        if (!Read(0, magic) || magic != kMagic) {
            return "it doesn't start like a hitbox file";
        }
        if (!Read(kBoxFileSize, size) || size != bytes_.size()) {
            return "its size is wrong";
        }
        if (!Read(kAnimationIds, ids) || !Read(ids, animation_count) || animation_count == 0 ||
            !Read(kTrackCount, last_track) || !Read(kBoxCount, last_box) || !Read(kAnimationTable, animations) ||
            !Read(kTrackTable, tracks) || !Read(kBoxTable, boxes)) {
            return "its header is incomplete";
        }
        for (uint32_t i = 0; i < animation_count; ++i) {
            if (!ListIsGood(animations, i, last_track)) {
                animation = i;
                return "an animation is damaged";
            }
        }
        for (uint32_t i = 0; i < last_track; ++i) {
            if (!ListIsGood(tracks, i, last_box)) {
                return "the hitboxes of an animation are damaged";
            }
        }
        uint32_t box = 0;
        for (uint32_t i = 0; i < last_box; ++i) {
            if (!Read(uint64_t{boxes} + (uint64_t{i} * kEntry), box) || box < kBoxHeaderSize || box >= size) {
                return "a hitbox is damaged";
            }
        }
        return nullptr;
    }

    std::span<const uint8_t> bytes_;
};

}  // namespace bsr
