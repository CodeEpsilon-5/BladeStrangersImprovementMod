// Sounds that start and end between saves and loads: the counts must always match who refers to them.
// g++ -std=c++20 -fsanitize=address,undefined -Isrc/extensions/rollback tests/sound_refs_test.cpp -o /tmp/t && /tmp/t
#include "sound_refs.h"

#include <cstdio>
#include <map>
#include <random>
#include <utility>

// What a load restores: per sound, who owns it in the game, and its count. No entry: deleted.
struct Sound {
    uint32_t owners = 0, count = 0;
};
using Memory = std::map<uintptr_t, Sound>;
struct Save {
    Memory memory;
    std::vector<uintptr_t> refs;
};

int main() {
    std::mt19937 rng(1);
    auto pick = [&](size_t n) { return size_t(rng() % n); };
    int leaks_before = 0, deleted = 0, loads = 0;
    for (int round = 0; round < 2000; ++round) {
        Memory memory;
        std::vector<uintptr_t> voices(6);  // not restored; two references each while they play
        std::vector<Save> saves;
        uintptr_t next = 1;
        auto release = [&](uintptr_t sound, uint32_t n) {
            if ((memory.at(sound).count -= n) == 0) memory.erase(sound);
        };
        auto refs = [&] {
            std::vector<uintptr_t> out;
            for (uintptr_t sound : voices)
                if (sound) out.insert(out.end(), 2, sound);
            return out;
        };
        for (int step = 0; step < 200; ++step) {
            uintptr_t& voice = voices[pick(voices.size())];
            const size_t what = pick(12);
            if (what < 4 && !voice) {  // a new sound, or one that exists already
                if (memory.empty() || pick(2)) {
                    const uint32_t owners = pick(3) == 0;
                    voice = next++;
                    memory[voice] = {owners, owners + 2};
                } else {
                    auto entry = std::next(memory.begin(), long(pick(memory.size())));
                    voice = entry->first;
                    entry->second.count += 2;
                }
            } else if (what < 8 && voice) {
                release(std::exchange(voice, 0), 2);
            } else if (what == 8 && !memory.empty()) {
                auto entry = std::next(memory.begin(), long(pick(memory.size())));
                if (entry->second.owners) --entry->second.owners, release(entry->first, 1);
                else ++entry->second.owners, ++entry->second.count;
            } else if (what == 9) {
                saves.push_back({memory, refs()});
            } else if (what == 10 && !saves.empty()) {
                saves.resize(1 + pick(saves.size()));
                const Save& save = saves.back();
                for (uintptr_t& sound : voices)  // a sound newer than the save goes away with its memory
                    if (sound && !save.memory.contains(sound)) sound = 0;
                const std::vector<uintptr_t> now = refs();
                const Memory live = std::exchange(memory, save.memory);
                ++loads;
                for (auto& [sound, saved] : save.memory) {
                    const auto right = bsr::RefsAfterLoad(saved.count, sound, save.refs, now);
                    const uint32_t live_count = live.contains(sound) ? live.at(sound).count : 0;
                    if (!right) return std::puts("FAILED: a good count was refused"), 1;
                    leaks_before += std::max(saved.count, live_count) > *right;
                    memory[sound].count = *right;
                    if (!*right) memory.erase(sound), ++deleted;
                }
            }
            for (auto& [sound, state] : memory)
                if (state.count != state.owners + 2 * uint32_t(std::count(voices.begin(), voices.end(), sound)) || !state.count)
                    return std::printf("FAILED: round %d, step %d: the count is %u\n", round, step, state.count), 1;
            for (uintptr_t sound : voices)
                if (sound && !memory.contains(sound)) return std::puts("FAILED: deleted while it plays"), 1;
        }
    }
    if (bsr::RefsAfterLoad(1, 5, {5, 5}, {}) || bsr::RefsAfterLoad(200000, 5, {}, {}))
        return std::puts("FAILED: accepted a bad count"), 1;
    std::printf("ok: %d loads, %d sounds deleted, %d counts that were too high before\n", loads, deleted, leaks_before);
}
