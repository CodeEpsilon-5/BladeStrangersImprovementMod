#include "textures.h"

#include <windows.h>

#include <MinHook.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <vector>

#include "addresses.h"
#include "log.h"
#include "state.h"

namespace bsr {
namespace {

// RTexture.
constexpr uint32_t kPixels = 0x14, kBytes = 0x24, kPending = 0x37, kId = 0x5C, kTextureSize = 0x80;

// A sprite (inside every fighter at +0xC8). It has two layers; for each one the texture in use,
// the texture pointers, and the frame that each texture holds.
constexpr uint32_t kPalette = 0x838, kPaletteEffect = 0x83C, kFile = 0x840;
struct Layer {
    uint32_t current, textures, frames;
};
constexpr Layer kLayers[] = {{0x846, 0x858, 0x898}, {0x8A8, 0x8B8, 0x8F8}};
constexpr uint32_t kMaxTextures = 8;
constexpr uint16_t kNoFrame = 0xFFFF, kUnknownFrame = 0xFFFE;

uint8_t& Byte(uintptr_t a) { return *reinterpret_cast<uint8_t*>(a); }
uint16_t& Half(uintptr_t a) { return *reinterpret_cast<uint16_t*>(a); }
uint32_t& Word(uintptr_t a) { return *reinterpret_cast<uint32_t*>(a); }

// What was last unpacked into a texture. Loads don't change that: the pixels are in blocks too
// big to save. But they do take the sprite's own notes back in time.
struct Content {
    uintptr_t texture, pixels;
    uintptr_t file;  // 0: cleared
    uint32_t frame, palette, palette_effect, palette_data;
    bool operator==(const Content&) const = default;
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

template <typename Fn>
bool Hook(uint32_t rva, Fn detour, Fn* orig, const char* name) {
    void* target = reinterpret_cast<void*>(Rva(rva));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(orig));
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("textures: hook on %s failed: %s", name, MH_StatusToString(s));
    return s == MH_OK;
}

// Drops the caller's reference. Never the last one, because the sprite has its own.
void Release(uintptr_t texture) {
    auto* lock = reinterpret_cast<CRITICAL_SECTION*>(Rva(addr::kRefCountLock));
    EnterCriticalSection(lock);
    --Word(texture + 4);
    LeaveCriticalSection(lock);
}

using UpdateFn = int(__fastcall*)(uintptr_t sprite, void*);
UpdateFn g_orig_update = nullptr;
int __fastcall UpdateHook(uintptr_t sprite, void* edx) {
    // After a load the sprite may believe that a texture still holds a frame that has since been
    // replaced. Then it has to unpack that frame again.
    for (const Layer& l : kLayers) {
        uint32_t i = Byte(sprite + l.current);
        if (i >= kMaxTextures) continue;
        uint16_t& frame = Half(sprite + l.frames + i * 2);
        uintptr_t texture = Word(sprite + l.textures + i * 4);
        if (!texture) continue;
        auto it = g_content.find(Word(texture + kId));
        if (it == g_content.end() || it->second.texture != texture) continue;
        const Content& c = it->second;
        bool right = frame == kNoFrame ? !c.file
                                       : c.file == Word(sprite + kFile) && c.frame == frame &&
                                             c.palette == Half(sprite + kPalette) &&
                                             c.palette_effect == Word(sprite + kPaletteEffect);
        if (right || frame == kUnknownFrame) continue;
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
int __fastcall UnpackHook(uintptr_t file, void* edx, uintptr_t texture, uint32_t frame, uint32_t palette) {
    if (!texture) return g_orig_unpack(file, edx, texture, frame, palette);
    const uint32_t id = Word(texture + kId);
    if (!g_sprite || !id) {
        g_content.erase(id);
        return g_orig_unpack(file, edx, texture, frame, palette);
    }
    const Content want = {texture, Word(texture + kPixels), file, frame & 0xFFFF, Half(g_sprite + kPalette),
                          Word(g_sprite + kPaletteEffect), palette};
    auto it = g_content.find(id);
    if (it != g_content.end() && it->second == want) {
        Release(texture);
        ++g_counts.kept;
        return 1;
    }
    double start = NowMs();
    int ok = g_orig_unpack(file, edx, texture, frame, palette);
    if (ok & 0xFF) g_content[id] = want;
    else g_content.erase(id);
    ++g_counts.unpacked;
    g_counts.unpack_ms += NowMs() - start;
    return ok;
}

using ClearFn = void(__fastcall*)(uintptr_t texture, void*);
ClearFn g_orig_clear = nullptr;
void __fastcall ClearHook(uintptr_t texture, void* edx) {
    const uint32_t id = Word(texture + kId);
    const Content want = {texture, Word(texture + kPixels), 0, 0, 0, 0, 0};
    if (g_sprite && id) {
        auto it = g_content.find(id);
        if (it != g_content.end() && it->second == want) {
            ++g_counts.kept;
            return;
        }
        g_content[id] = want;
    } else {
        g_content.erase(id);
    }
    g_orig_clear(texture, edx);
}

using UploadFn = int(__fastcall*)(uintptr_t texture, void*);
UploadFn g_orig_upload = nullptr;
int __fastcall UploadHook(uintptr_t texture, void* edx) {
    // Called for every texture that is drawn with, so the usual case comes first.
    if (!Byte(texture + kPending)) return g_orig_upload(texture, edx);
    double start = NowMs();
    int sent = g_orig_upload(texture, edx);
    if ((sent & 0xFF) && g_newest_save) {
        uint32_t id = Word(texture + kId);
        auto same = std::find_if(g_recent.begin(), g_recent.end(), [&](const Recent& r) {
            return r.texture == texture && r.id == id && r.after_save == g_newest_save;
        });
        if (same == g_recent.end()) g_recent.push_back({texture, id, g_newest_save, false, false});
    }
    ++g_counts.sent;
    g_counts.send_ms += NowMs() - start;
    return sent;
}

bool IsTexture(const Recent& r) {
    return InSavedMemory(r.texture) && InSavedMemory(r.texture + kTextureSize - 1) && Word(r.texture + kId) == r.id &&
           Word(r.texture + kPixels);
}

}  // namespace

bool TexturesInit() {
    return Hook(addr::kUploadTexture, &UploadHook, &g_orig_upload, "sending textures") &&
           Hook(addr::kClearTexture, &ClearHook, &g_orig_clear, "clearing textures") &&
           Hook(addr::kUnpackSprite, &UnpackHook, &g_orig_unpack, "unpacking sprites") &&
           Hook(addr::kUpdateSprite, &UpdateHook, &g_orig_update, "updating sprites");
}

void TextureCreated(uint32_t id) { g_content.erase(id); }

void TexturesAfterSave(uint32_t number) {
    g_newest_save = number;
    // Far more saves than are ever kept.
    std::erase_if(g_recent, [&](const Recent& r) { return r.after_save + 64 < number; });
}

void TexturesBeforeLoad(uint32_t target) {
    for (Recent& r : g_recent) {
        r.known = IsTexture(r);
        r.pending = r.known && Byte(r.texture + kPending);
    }
    g_newest_save = target;
}

void TexturesAfterLoad(bool (*changed)(uintptr_t addr, uint32_t size)) {
    std::vector<uintptr_t> seen;
    std::erase_if(g_recent, [&](Recent& r) {
        if (r.after_save < g_newest_save) return false;
        if (std::find(seen.begin(), seen.end(), r.texture) != seen.end()) return true;
        if (IsTexture(r)) {
            // The GPU has the pixels from before the load, unless newer ones were waiting. Big
            // textures aren't saved: their pixels are still the ones from before the load.
            bool send = !r.known || r.pending || changed(Word(r.texture + kPixels), Word(r.texture + kBytes));
            uint8_t& pending = Byte(r.texture + kPending);
            if (pending && !send) ++g_counts.cleared;
            if (!pending && send) ++g_counts.marked;
            pending = send;
            seen.push_back(r.texture);
        }
        // What the GPU has may still be newer than this save and any older one.
        r.after_save = g_newest_save;
        return false;
    });
}

void TexturesFrameDrawn() { ++g_counts.frames; }

void LogTextures() {
    double frames = std::max(1u, g_counts.frames);
    Log("  textures, %u drawn frames: %u sent (%.2f ms per frame), %u sprites unpacked (%.2f ms per frame), %u "
        "still there, %u out of date; loads cleared %u flags and set %u", g_counts.frames, g_counts.sent,
        g_counts.send_ms / frames, g_counts.unpacked, g_counts.unpack_ms / frames, g_counts.kept, g_counts.stale,
        g_counts.cleared, g_counts.marked);
    g_counts = {};
}

}  // namespace bsr
