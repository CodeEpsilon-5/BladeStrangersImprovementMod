#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>

namespace bsr {

using IdsFn = void(__stdcall*)(int, uint32_t* ids);

// GL buffers or textures. The game deletes and creates them during a fight, and a load can
// bring back an object whose buffer was deleted after the save. So a delete waits until no
// save is left from before it, and a load deletes what was created after the save instead.
class GpuObjects {
public:
    IdsFn real_create = nullptr, real_delete = nullptr;

    void Create(int n, uint32_t* ids) {
        real_create(n, ids);
        if (tracking_) {
            for (int i = 0; i < n; ++i) { created_.push_back({ids[i], newest_}); }
        }
    }
    void Delete(int n, uint32_t* ids) {
        if (!tracking_) {
            real_delete(n, ids);
            return;
        }
        for (int i = 0; i < n; ++i) {
            if (ids[i] != 0) { deleted_.push_back({ids[i], newest_}); }
        }
    }
    void BeforeSave(uint32_t newest, uint32_t oldest) {
        tracking_ = true;
        newest_ = newest;
        while (!created_.empty() && created_.front().after_save < oldest) { created_.pop_front(); }
        while (!deleted_.empty() && deleted_.front().after_save < oldest) {
            real_delete(1, &deleted_.front().id);
            deleted_.pop_front();
        }
    }
    void UndoAfter(uint32_t target) {
        kept = removed = 0;
        for (; !deleted_.empty() && deleted_.back().after_save >= target; ++kept) { deleted_.pop_back(); }
        for (; !created_.empty() && created_.back().after_save >= target; ++removed) {
            real_delete(1, &created_.back().id);
            created_.pop_back();
        }
        newest_ = target;
    }
    [[nodiscard]] auto Waiting() const -> size_t { return deleted_.size(); }
    size_t kept = 0, removed = 0;  // by the last load

private:
    struct Entry {
        uint32_t id, after_save;
    };
    std::deque<Entry> created_, deleted_;  // oldest first
    uint32_t newest_ = 0;
    bool tracking_ = false;
};

}  // namespace bsr
