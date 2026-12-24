#pragma once
// Remembers what the graphics driver answered, so that the same question isn't asked again.
// Only the bookkeeping, without OpenGL, so that tests/driver_answers_test.cpp can check it.
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace bsr {

// Where a shader program has its inputs. That only changes when the program is linked again.
class ShaderLocations {
public:
    // `ask` gets the answer from the driver.
    template <typename Ask>
    auto Find(uint32_t program, std::string_view name, Ask ask) -> int32_t {
        Names& names = programs_[program];
        if (const auto known = names.find(name); known != names.end()) {
            return known->second;
        }
        const int32_t location = ask();
        names.emplace(name, location);
        return location;
    }
    void Forget(uint32_t program) { programs_.erase(program); }
    void Clear() { programs_.clear(); }

private:
    using Names = std::map<std::string, int32_t, std::less<>>;  // less<>: looks up without a copy of the name
    std::unordered_map<uint32_t, Names> programs_;
};

// Which framebuffers are complete. That stays so until something else is attached to them.
class CompleteFramebuffers {
public:
    void Bind(uint32_t framebuffer) { bound_ = framebuffer; }
    // 0 is the window, which this knows nothing about.
    auto BoundIsComplete() const -> bool { return bound_ != 0 && complete_.contains(bound_); }
    void SetBoundComplete() {
        if (bound_ != 0) {
            complete_.insert(bound_);
        }
    }
    void BoundChanged() { complete_.erase(bound_); }
    // Deleting the bound one binds the window.
    void Delete(uint32_t framebuffer) {
        complete_.erase(framebuffer);
        if (bound_ == framebuffer) {
            bound_ = 0;
        }
    }
    // Any of them may have changed.
    void ForgetComplete() { complete_.clear(); }
    void Clear() {
        complete_.clear();
        bound_ = 0;
    }

private:
    std::unordered_set<uint32_t> complete_;
    uint32_t bound_ = 0;
};

}  // namespace bsr
