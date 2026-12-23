// Random fights against a model: after any load, every object the restored state uses must
// exist on the "GPU", and nothing may leak once only the newest save is left.
#define __stdcall
#include "../src/extensions/rollback/gpu_objects.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>

std::set<uint32_t> g_gpu;
uint32_t g_next = 1;
void Create(int n, uint32_t* ids) { while (n--) g_gpu.insert(*ids++ = g_next++); }
void Delete(int n, uint32_t* ids) { while (n--) if (!g_gpu.erase(*ids++)) { puts("deleted twice"); exit(1); } }

int main() {
    std::mt19937 rng(1);
    for (int round = 0; round < 300; ++round) {
        bsr::GpuObjects o;
        o.real_create = Create;
        o.real_delete = Delete;
        g_gpu.clear();
        std::set<uint32_t> game;
        struct Save { uint32_t number; std::set<uint32_t> state; };
        std::deque<Save> saves;
        uint32_t number = 0;
        size_t keep = 1 + rng() % 9;
        auto save = [&](size_t k) {
            ++number;
            while (saves.size() >= k) saves.pop_front();
            o.BeforeSave(number, saves.empty() ? number : saves.front().number);
            saves.push_back({number, game});
        };
        for (int step = 0; step < 400; ++step) {
            int what = rng() % 10;
            if (what < 4) { uint32_t id; o.Create(1, &id); game.insert(id); }
            else if (what < 7 && !game.empty()) {
                uint32_t id = *std::next(game.begin(), rng() % game.size());
                o.Delete(1, &id); game.erase(id);
            } else if (what < 9) save(keep);
            else if (!saves.empty()) {
                size_t back = rng() % saves.size();
                while (back--) saves.pop_back();
                o.UndoAfter(saves.back().number);
                game = saves.back().state;
            }
            for (uint32_t id : game) if (!g_gpu.count(id)) { printf("round %d: %u is gone\n", round, id); return 1; }
        }
        save(1);
        if (g_gpu != game) { printf("round %d: %zu on the GPU, %zu in use\n", round, g_gpu.size(), game.size()); return 1; }
    }
    puts("ok");
}
