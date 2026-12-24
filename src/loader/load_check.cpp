#include "load_check.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <span>

#include "addresses.h"
#include "box_data.h"
#include "hook.h"
#include "iat.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"

namespace bsr {
namespace {

constexpr size_t kNameSize = 128;
using Name = std::array<char, kNameSize>;

template <typename Value>
auto At(uintptr_t address) -> Value { return *AsPointer<const Value*>(address); }

// The last part of a path, as UTF-8.
auto FileName(const wchar_t* path) -> Name {
    Name name = {};
    const wchar_t* start = path;
    for (const wchar_t* letter = path; *letter != 0; ++letter) {
        if (*letter == L'/' || *letter == L'\\') {
            start = letter + 1;
        }
    }
    if (WideCharToMultiByte(CP_UTF8, 0, start, -1, name.data(), static_cast<int>(name.size()), nullptr, nullptr) == 0) {
        name = {"(long name)"};
    }
    return name;
}

// --- Reading files. The game reads all of them here, on a thread of its own.
decltype(&ReadFile) g_real_read = nullptr;

void LogRead(HANDLE file, DWORD wanted, DWORD got, DWORD error) {
    constexpr LONG kMost = 20;
    static volatile LONG logged = 0;
    if (InterlockedIncrement(&logged) > kMost) {
        return;
    }
    std::array<wchar_t, MAX_PATH + 1> path = {};
    const DWORD length = GetFinalPathNameByHandleW(file, path.data(), MAX_PATH, 0);
    if (length == 0 || length > MAX_PATH) {
        path = {L"(unknown)"};
    }
    Log("loading: READ FAILED: got %lu of %lu bytes of %s, error %lu", got, wanted, FileName(path.data()).data(), error);
}

auto WINAPI ReadHook(HANDLE file, void* buffer, DWORD wanted, DWORD* got, OVERLAPPED* overlapped) -> BOOL {
    const BOOL success = g_real_read(file, buffer, wanted, got, overlapped);
    if (success == 0 || (got != nullptr && *got != wanted)) {
        const DWORD error = GetLastError();
        LogRead(file, wanted, got != nullptr ? *got : 0, success != 0 ? 0 : error);
        SetLastError(error);  // the game asks for it
    }
    return success;
}

// --- Hitbox data. The game asks each loader on every tick whether it is done.
struct Loaded {
    uintptr_t loader, data;
    uint32_t size, checksum;
    Name name;
};
constexpr size_t kRemembered = 16;  // both fighters, and what they throw
std::array<Loaded, kRemembered> g_loaded = {};
size_t g_next = 0;

// A thiscall of the game: __fastcall with an unused second argument is the same.
using BoxesDone = bool(__fastcall*)(uintptr_t loader, void* unused, uint32_t* error);
BoxesDone g_orig_boxes_done = nullptr;

auto Bytes(uintptr_t data, uint32_t size) -> std::span<const uint8_t> {
    return {AsPointer<const uint8_t*>(data), size};
}

auto LoaderName(uintptr_t loader) -> Name {
    constexpr uint32_t kShortText = 8;  // from this capacity on, the text is somewhere else
    const uintptr_t text = loader + addr::kBoxLoaderName;
    const bool elsewhere = At<uint32_t>(text + addr::kStringCapacity) >= kShortText;
    return FileName(AsPointer<const wchar_t*>(elsewhere ? At<uint32_t>(text) : text));
}

void CheckBoxes(uintptr_t loader) {
    const Name name = LoaderName(loader);
    const auto error = At<uint32_t>(loader + addr::kBoxLoaderError);
    const auto data = At<uintptr_t>(loader + addr::kBoxLoaderData);
    if (data == 0 || !Readable(data, kBoxHeaderSize)) {
        Log("loading: %s: NO DATA, error %u", name.data(), error);
        return;
    }
    auto size = At<uint32_t>(data + kBoxFileSize);
    if (size < kBoxHeaderSize || size > kBoxMostBytes || !Readable(data, size)) {
        size = kBoxHeaderSize;  // then the check fails
    }
    const BoxDataCheck check = BoxData(Bytes(data, size)).Check();
    if (check.problem != nullptr) {
        Log("loading: %s: DAMAGED: %s (animation %u); %u bytes, empty from %#x, checksum %08x, error %u", name.data(),
            check.problem, check.animation, size, check.empty_from, check.checksum, error);
    } else {
        Log("loading: %s: complete, checksum %08x, error %u", name.data(), check.checksum, error);
    }
    // A loader is used again for the next file.
    auto* entry = std::ranges::find(g_loaded, loader, &Loaded::loader);
    if (entry == g_loaded.end()) {
        entry = &g_loaded.at(g_next);
        g_next = (g_next + 1) % kRemembered;
    }
    *entry = {.loader = loader, .data = data, .size = size, .checksum = check.checksum, .name = name};
}

auto __fastcall BoxesDoneHook(uintptr_t loader, void* unused, uint32_t* error) -> bool {
    const bool from_archive = At<uint8_t>(loader + addr::kBoxLoaderFromArchive) != 0;
    const bool loading =
        At<uint32_t>(loader + (from_archive ? addr::kBoxLoaderArchiveRead : addr::kBoxLoaderFileRead)) != 0;
    const bool done = g_orig_boxes_done(loader, unused, error);
    if (done && loading) {
        CheckBoxes(loader);
    }
    return done;
}

}  // namespace

void LoadCheckInit() {
    if (!PatchIat(addr::kIatReadFile, &ReadHook, &g_real_read)) {
        Log("loading: failed reads can't be logged");
    }
    HookGame(addr::kBoxLoaderDone, &BoxesDoneHook, &g_orig_boxes_done, "loading");
}

void LoadCheckLogCrash() {
    for (const Loaded& entry : g_loaded) {
        // Only what is still in use: the game may have loaded another file, or none, since then.
        if (entry.loader == 0 || !Readable(entry.loader, addr::kBoxLoaderSize) ||
            At<uint32_t>(entry.loader) != Rva(addr::kBoxLoaderVtable) ||
            At<uint32_t>(entry.loader + addr::kBoxLoaderData) != entry.data || !Readable(entry.data, entry.size)) {
            continue;
        }
        const uint32_t checksum = BoxData(Bytes(entry.data, entry.size)).Checksum();
        Log("  %s at %#x: %s", entry.name.data(), static_cast<unsigned>(entry.data),
            checksum == entry.checksum ? "same as when it was loaded" : "CHANGED after it was loaded");
    }
}

}  // namespace bsr
