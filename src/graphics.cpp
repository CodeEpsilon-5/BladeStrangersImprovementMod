#include "graphics.h"

#include <windows.h>

#include <MinHook.h>

#include <unordered_map>

#include "addresses.h"
#include "gpu_objects.h"
#include "iat.h"
#include "log.h"
#include "pointer.h"
#include "state.h"
#include "textures.h"

namespace bsr {
namespace {

// RVertexBuffer and RIndexBuffer: the game's copy, its size, and the flags.
struct BufferLayout {
    uint32_t list, data, size, size_unit, flags;
};
constexpr BufferLayout kVertex = {addr::kVertexBufferList, 0x14, 0x58, 1, 0x90};
constexpr BufferLayout kIndex = {addr::kIndexBufferList, 0x14, 0x18, 2, 0x24};
constexpr uint32_t kNextOlder = 0x0C;
constexpr uint8_t kChanged = 1;

auto Read32(uintptr_t address) -> uint32_t { return *AsPointer<const uint32_t*>(address); }

struct Marked {
    size_t buffers = 0, marked = 0, bytes = 0;
};

using ChangedFn = bool (*)(uintptr_t addr, uint32_t size);

auto MarkBuffers(const BufferLayout& layout, ChangedFn changed) -> Marked {
    Marked totals;
    for (uintptr_t buffer = Read32(Rva(layout.list)); buffer > 1 && totals.buffers < 100000;
         buffer = Read32(buffer + kNextOlder)) {
        ++totals.buffers;
        uintptr_t data = Read32(buffer + layout.data);
        uint32_t size = Read32(buffer + layout.size) * layout.size_unit;
        if (!data || !size) continue;
        // The flags too: if they differ, the GPU may not have the live contents either. Not the
        // rest of the object, which changes whenever the buffer is drawn.
        if (!changed(buffer + layout.flags, 1) && !changed(data, size)) continue;
        *AsPointer<uint8_t*>(buffer + layout.flags) |= kChanged;
        ++totals.marked;
        totals.bytes += size;
    }
    return totals;
}

// The quads of each R2dScreen (HUD, menus, text) live in a batch of their own that isn't in
// those lists. We know the ones that were drawn, and mark them when they are next drawn.
constexpr uint32_t kBatchData = 0x04, kBatchBytes = 0x0C, kBatchVertices = 0x18;
constexpr uint32_t kBatchChanged = 0x30, kBatchSize = 0x44;  // two flags: vertices, indices

std::unordered_map<uintptr_t, bool> g_batches;  // batch -> has to be sent again

using DrawBatchFn = void(__fastcall*)(uintptr_t batch, void*, void* shader);
DrawBatchFn g_orig_draw_batch = nullptr;
void __fastcall DrawBatchHook(uintptr_t batch, void* edx, void* shader) {
    bool& again = g_batches[batch];
    if (again && Read32(batch + kBatchData) && Read32(batch + kBatchVertices))
        *AsPointer<uint16_t*>(batch + kBatchChanged) = 0x0101;
    again = false;
    g_orig_draw_batch(batch, edx, shader);
}

auto MarkBatches(ChangedFn changed) -> Marked {
    Marked totals;
    for (auto& [batch, again] : g_batches) {
        ++totals.buffers;
        // The batch may be gone by now; then this reads some other object, which is harmless.
        uint32_t data = Read32(batch + kBatchData), bytes = Read32(batch + kBatchBytes);
        bool sane = data && bytes <= 0x400000 && data < 0u - bytes;
        if (!again && !changed(batch, kBatchSize) && !(sane && changed(data, bytes))) continue;
        again = true;
        ++totals.marked;
        totals.bytes += sane ? bytes : 0;
    }
    return totals;
}

GpuObjects g_buffers, g_textures;

void WINAPI GenBuffersHook(int n, uint32_t* ids) { g_buffers.Create(n, ids); }
void WINAPI DeleteBuffersHook(int n, uint32_t* ids) { g_buffers.Delete(n, ids); }
void WINAPI GenTexturesHook(int n, uint32_t* ids) {
    g_textures.Create(n, ids);
    for (int i = 0; i < n; ++i) TextureCreated(ids[i]);
}
void WINAPI DeleteTexturesHook(int n, uint32_t* ids) { g_textures.Delete(n, ids); }

// The engine fills these pointers in when it sets up OpenGL.
void HookPointer(uint32_t rva, IdsFn hook, IdsFn& real) {
    auto* slot = AsPointer<IdsFn*>(Rva(rva));
    if (!*slot || *slot == hook) return;
    real = *slot;
    *slot = hook;
}

Marked g_vertex, g_index, g_batch;

void (*g_add_drawing)(double) = nullptr;
double g_drawing_start = 0;
decltype(&SwapBuffers) g_real_swap = nullptr;
auto WINAPI SwapHook(HDC device_context) -> BOOL {
    if (g_add_drawing && g_drawing_start) g_add_drawing(NowMs() - g_drawing_start);
    TexturesFrameDrawn();
    g_drawing_start = 0;
    return g_real_swap(device_context);
}

}  // namespace

auto GraphicsInit() -> bool {
    if (!PatchIat(addr::kIatGlGenTextures, &GenTexturesHook, &g_textures.real_create) ||
        !PatchIat(addr::kIatGlDeleteTextures, &DeleteTexturesHook, &g_textures.real_delete))
        return false;
    PatchIat(addr::kIatSwapBuffers, &SwapHook, &g_real_swap);
    void* target = AsPointer<void*>(Rva(addr::kDraw2dBatch));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&DrawBatchHook),
                                     reinterpret_cast<void**>(&g_orig_draw_batch));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status != MH_OK) Log("graphics: hook failed: %s", MH_StatusToString(status));
    return status == MH_OK && TexturesInit();
}

void GraphicsBeforeSave(uint32_t newest, uint32_t oldest) {
    HookPointer(addr::kGlGenBuffers, &GenBuffersHook, g_buffers.real_create);
    HookPointer(addr::kGlDeleteBuffers, &DeleteBuffersHook, g_buffers.real_delete);
    TexturesAfterSave(newest);
    if (g_buffers.real_create && g_buffers.real_delete) g_buffers.BeforeSave(newest, oldest);
    g_textures.BeforeSave(newest, oldest);
}

void GraphicsUndoAfter(uint32_t target) {
    g_buffers.UndoAfter(target);
    g_textures.UndoAfter(target);
    TexturesBeforeLoad(target);
}

void GraphicsAfterLoad(ChangedFn changed) {
    g_vertex = MarkBuffers(kVertex, changed);
    g_index = MarkBuffers(kIndex, changed);
    g_batch = MarkBatches(changed);
    TexturesAfterLoad(changed);
}

auto GraphicsMarked() -> size_t { return g_vertex.marked + g_index.marked + g_batch.marked; }

void MeasureDrawing(void (*add)(double)) { g_add_drawing = add; }
void DrawingStartsNow() { g_drawing_start = NowMs(); }

void LogGraphics() {
    Log("  graphics to send again: %zu of %zu vertex buffers (%zu KB), %zu of %zu index buffers (%zu KB), "
        "%zu of %zu screens (%zu KB)",
        g_vertex.marked, g_vertex.buffers, g_vertex.bytes / 1024, g_index.marked, g_index.buffers,
        g_index.bytes / 1024, g_batch.marked, g_batch.buffers, g_batch.bytes / 1024);
    Log("  GPU objects: %zu buffers and %zu textures kept for this save, %zu and %zu newer ones deleted, %zu "
        "deletes waiting", g_buffers.kept, g_textures.kept, g_buffers.removed,
        g_textures.removed, g_buffers.Waiting() + g_textures.Waiting());
}

}  // namespace bsr
