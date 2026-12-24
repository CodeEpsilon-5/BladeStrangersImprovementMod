#include "textures.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "addresses.h"
#include "hook.h"
#include "log.h"
#include "pointer.h"
#include "state.h"

namespace bsr {
namespace {

constexpr uint32_t kForgetAfter = 64;  // saves

// RTexture.
constexpr uint32_t kPixels = 0x14, kBytes = 0x24, kPending = 0x37, kId = 0x5C, kTextureSize = 0x80;

// A sprite (inside every fighter at +0xC8). It has two layers; for each one the texture in use,
// the texture pointers, and the frame that each texture holds.
constexpr uint32_t kPalette = 0x838, kPaletteEffect = 0x83C, kFile = 0x840;
struct Layer {
    uint32_t current, textures, frames;
};
constexpr auto kLayers = std::to_array<Layer>(
    {{.current = 0x846, .textures = 0x858, .frames = 0x898}, {.current = 0x8A8, .textures = 0x8B8, .frames = 0x8F8}});
constexpr uint32_t kMaxTextures = 8;
constexpr uint16_t kNoFrame = 0xFFFF, kUnknownFrame = 0xFFFE;

auto Byte(uintptr_t address) -> uint8_t& { return *AsPointer<uint8_t*>(address); }
auto Half(uintptr_t address) -> uint16_t& { return *AsPointer<uint16_t*>(address); }
auto Word(uintptr_t address) -> uint32_t& { return *AsPointer<uint32_t*>(address); }

// What was last unpacked into a texture. Loads don't change that: the pixels are in blocks too
// big to save. But they do take the sprite's own notes back in time.
struct Content {
    uintptr_t texture, pixels;
    uintptr_t file;  // 0: cleared
    uint32_t frame, palette, palette_effect, palette_data;
    auto operator==(const Content&) const -> bool = default;
};
std::unordered_map<uint32_t, Content> g_content;  // by OpenGL id
uintptr_t g_sprite = 0;                           // the one being updated

// Textures sent since the oldest save, for loads.
struct Recent {
    uintptr_t texture;
    uint32_t id, after_save;
    bool known, pending;  // set before a load: whether it is still there, and has newer pixels
};
std::deque<Recent> g_recent;
uint32_t g_newest_save = 0;

struct {
    uint32_t sent, unpacked, kept, stale, cleared, marked, frames;
    double send_ms, unpack_ms;
} g_counts = {};

// Drops the caller's reference. Never the last one, because the sprite has its own.
void Release(uintptr_t texture) {
    auto* lock = AsPointer<CRITICAL_SECTION*>(Rva(addr::kRefCountLock));
    EnterCriticalSection(lock);
    --Word(texture + 4);
    LeaveCriticalSection(lock);
}

using UpdateFn = int(__fastcall*)(uintptr_t sprite, void*);
UpdateFn g_orig_update = nullptr;
auto __fastcall UpdateHook(uintptr_t sprite, void* edx) -> int {
    // After a load the sprite may believe that a texture still holds a frame that has since been
    // replaced. Then it has to unpack that frame again.
    for (const Layer& layer : kLayers) {
        uint32_t index = Byte(sprite + layer.current);
        if (index >= kMaxTextures) { continue; }
        uint16_t& frame = Half(sprite + layer.frames + (index * 2));
        uintptr_t texture = Word(sprite + layer.textures + (index * 4));
        if (texture == 0) { continue; }
        auto entry = g_content.find(Word(texture + kId));
        if (entry == g_content.end() || entry->second.texture != texture) { continue; }
        const Content& content = entry->second;
        bool right = frame == kNoFrame ? (content.file == 0)
                                       : content.file == Word(sprite + kFile) && content.frame == frame &&
                                             content.palette == Half(sprite + kPalette) &&
                                             content.palette_effect == Word(sprite + kPaletteEffect);
        if (right || frame == kUnknownFrame) { continue; }
        frame = kUnknownFrame;
        ++g_counts.stale;
    }
    uintptr_t outer = g_sprite;
    g_sprite = sprite;
    int result = g_orig_update(sprite, edx);
    g_sprite = outer;
    return result;
}

using UnpackFn = int(__fastcall*)(uintptr_t file, void*, uintptr_t texture, uint32_t frame, uint32_t palette);
UnpackFn g_orig_unpack = nullptr;
auto __fastcall UnpackHook(uintptr_t file, void* edx, uintptr_t texture, uint32_t frame, uint32_t palette) -> int {
    if (texture == 0) { return g_orig_unpack(file, edx, texture, frame, palette); }
    const uint32_t texture_id = Word(texture + kId);
    if (g_sprite == 0 || texture_id == 0) {
        g_content.erase(texture_id);
        return g_orig_unpack(file, edx, texture, frame, palette);
    }
    const Content want = {.texture = texture,
                          .pixels = Word(texture + kPixels),
                          .file = file,
                          .frame = frame & 0xFFFF,
                          .palette = Half(g_sprite + kPalette),
                          .palette_effect = Word(g_sprite + kPaletteEffect),
                          .palette_data = palette};
    auto entry = g_content.find(texture_id);
    if (entry != g_content.end() && entry->second == want) {
        Release(texture);
        ++g_counts.kept;
        return 1;
    }
    double start = NowMs();
    int result = g_orig_unpack(file, edx, texture, frame, palette);
    if (uint8_t(result) != 0) {
        g_content[texture_id] = want;
    } else {
        g_content.erase(texture_id);
    }
    ++g_counts.unpacked;
    g_counts.unpack_ms += NowMs() - start;
    return result;
}

using ClearFn = void(__fastcall*)(uintptr_t texture, void*);
ClearFn g_orig_clear = nullptr;
void __fastcall ClearHook(uintptr_t texture, void* edx) {
    const uint32_t texture_id = Word(texture + kId);
    const Content want = {.texture = texture,
                          .pixels = Word(texture + kPixels),
                          .file = 0,
                          .frame = 0,
                          .palette = 0,
                          .palette_effect = 0,
                          .palette_data = 0};
    if (g_sprite != 0 && texture_id != 0) {
        auto entry = g_content.find(texture_id);
        if (entry != g_content.end() && entry->second == want) {
            ++g_counts.kept;
            return;
        }
        g_content[texture_id] = want;
    } else {
        g_content.erase(texture_id);
    }
    g_orig_clear(texture, edx);
}

using UploadFn = int(__fastcall*)(uintptr_t texture, void*);
UploadFn g_orig_upload = nullptr;
auto __fastcall UploadHook(uintptr_t texture, void* edx) -> int {
    // Called for every texture that is drawn with, so the usual case comes first.
    if (Byte(texture + kPending) == 0) { return g_orig_upload(texture, edx); }
    double start = NowMs();
    int sent = g_orig_upload(texture, edx);
    if (uint8_t(sent) != 0 && g_newest_save != 0) {
        uint32_t texture_id = Word(texture + kId);
        auto same = std::ranges::find_if(g_recent, [&](const Recent& recent) {
            return recent.texture == texture && recent.id == texture_id && recent.after_save == g_newest_save;
        });
        if (same == g_recent.end()) { g_recent.push_back({texture, texture_id, g_newest_save, false, false}); }
    }
    ++g_counts.sent;
    g_counts.send_ms += NowMs() - start;
    return sent;
}

auto IsTexture(const Recent& recent) -> bool {
    return InSavedMemory(recent.texture) && InSavedMemory(recent.texture + kTextureSize - 1) &&
           Word(recent.texture + kId) == recent.id && Word(recent.texture + kPixels) != 0;
}

}  // namespace

auto TexturesInit() -> bool {
    return HookGame(addr::kUploadTexture, &UploadHook, &g_orig_upload, "textures (sending)") &&
           HookGame(addr::kClearTexture, &ClearHook, &g_orig_clear, "textures (clearing)") &&
           HookGame(addr::kUnpackSprite, &UnpackHook, &g_orig_unpack, "textures (unpacking)") &&
           HookGame(addr::kUpdateSprite, &UpdateHook, &g_orig_update, "textures (updating)");
}

void TextureCreated(uint32_t texture_id) { g_content.erase(texture_id); }

void TexturesAfterSave(uint32_t number, uint32_t oldest) {
    g_newest_save = number;
    if (oldest + kForgetAfter >= number) {  // always online
        std::erase_if(g_recent, [&](const Recent& recent) { return recent.after_save + kForgetAfter < number; });
        return;
    }
    // An extension has kept a save for long. Only the last time that a texture was sent matters to a load.
    std::unordered_set<uint64_t> seen;
    std::deque<Recent> newest;
    for (const Recent& recent : std::views::reverse(g_recent)) {
        constexpr uint32_t kIdBits = 32;
        if (recent.after_save >= oldest && seen.insert((uint64_t{recent.texture} << kIdBits) | recent.id).second) {
            newest.push_front(recent);
        }
    }
    g_recent = std::move(newest);
}

void TexturesBeforeLoad(uint32_t target) {
    for (Recent& recent : g_recent) {
        recent.known = IsTexture(recent);
        recent.pending = recent.known && Byte(recent.texture + kPending) != 0;
    }
    g_newest_save = target;
}

void TexturesAfterLoad(bool (*changed)(uintptr_t addr, uint32_t size)) {
    std::vector<uintptr_t> seen;
    std::erase_if(g_recent, [&](Recent& recent) {
        if (recent.after_save < g_newest_save) { return false; }
        if (std::ranges::find(seen, recent.texture) != seen.end()) { return true; }
        if (IsTexture(recent)) {
            // The GPU has the pixels from before the load, unless newer ones were waiting. Big
            // textures aren't saved: their pixels are still the ones from before the load.
            bool send = !recent.known || recent.pending ||
                        changed(Word(recent.texture + kPixels), Word(recent.texture + kBytes));
            uint8_t& pending = Byte(recent.texture + kPending);
            if (pending && !send) { ++g_counts.cleared; }
            if (!pending && send) { ++g_counts.marked; }
            pending = send;
            seen.push_back(recent.texture);
        }
        // What the GPU has may still be newer than this save and any older one.
        recent.after_save = g_newest_save;
        return false;
    });
}

void TexturesFrameDrawn() { ++g_counts.frames; }

void LogTextures() {
    double frames = std::max(1U, g_counts.frames);
    Log("  textures, %u drawn frames: %u sent (%.2f ms per frame), %u sprites unpacked (%.2f ms per frame), %u "
        "still there, %u out of date; loads cleared %u flags and set %u", g_counts.frames, g_counts.sent,
        g_counts.send_ms / frames, g_counts.unpacked, g_counts.unpack_ms / frames, g_counts.kept, g_counts.stale,
        g_counts.cleared, g_counts.marked);
    g_counts = {};
}

}  // namespace bsr
