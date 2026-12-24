#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace bsr {

constexpr uint32_t kMostRefs = 100000;  // more than this isn't a count

// Every RSoundData counts who refers to it, and is deleted when nobody does. That count is in memory a load
// restores. The voices that play the sound aren't, so the restored count includes the voices of back then.
// Each vector here has a sound's address once for every reference that a voice has to it.
//
// If a sound ended after the save, its voice has given its references back already. Nobody would do that again
// after the load, and the sound (and through it the samples of its character) could never be deleted.
inline auto RefsAfterLoad(uint32_t restored, uintptr_t sound, const std::vector<uintptr_t>& at_save,
                          const std::vector<uintptr_t>& now) -> std::optional<uint32_t> {
    const auto then_count = uint32_t(std::count(at_save.begin(), at_save.end(), sound));
    const auto now_count = uint32_t(std::count(now.begin(), now.end(), sound));
    if (restored < then_count || restored > kMostRefs) {
        return {};  // not a count that includes them
    }
    return restored - then_count + now_count;
}

}  // namespace bsr
