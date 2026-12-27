#include "update_check.h"

#include <windows.h>

#include <winhttp.h>

#include <atomic>
#include <optional>
#include <string>
#include <utility>

#include "download.h"
#include "extensions.h"
#include "loader_version.h"
#include "log.h"

namespace bsr {
namespace {

// GitHub's "latest" is the newest release that isn't a candidate.
constexpr WebAddress kVersionsFile = {
    .host = L"github.com",
    .port = INTERNET_DEFAULT_HTTPS_PORT,
    .path = L"/CodeEpsilon-5/BladeStrangersImprovementMod/releases/latest/download/versions.txt",
};

std::vector<PartVersion> g_released;  // written before g_done is set, and only read after that
std::atomic<bool> g_done{false};

auto WINAPI CheckThread(void* /*unused*/) -> DWORD {
    const std::optional<std::string> text = Download(kVersionsFile, kMostVersionsBytes);
    if (!text) {
        Log("update check: failed");
        return 0;
    }
    std::optional<std::vector<PartVersion>> released = ParseReleasedVersions(*text);
    if (!released) {
        Log("update check: versions.txt isn't valid");
        return 0;
    }
    g_released = *std::move(released);
    g_done = true;
    return 0;
}

auto InstalledParts() -> std::vector<PartVersion> {
    std::vector<PartVersion> parts;
    const auto add = [&parts](const std::string& name, const std::string& text) -> void {
        if (const std::optional<Version> version = ParseVersion(text)) { parts.push_back({.name = name, .version = *version}); }
    };
    add(kLoaderPart, kLoaderVersion);
    for (uint32_t i = 0; i < ExtensionCount(); ++i) {
        const ExtensionStatus status = StatusOf(i);
        add(status.id, status.version);
    }
    return parts;
}

}  // namespace

void UpdateCheckStart() {
    HANDLE thread = CreateThread(nullptr, 0, &CheckThread, nullptr, 0, nullptr);
    if (thread == nullptr) {
        Log("update check: could not start (error %lu)", GetLastError());
        return;
    }
    CloseHandle(thread);
}

auto OldParts() -> const std::vector<OldPart>& {
    static std::vector<OldPart> old_parts;
    static bool compared = false;
    if (!compared && g_done) {
        compared = true;
        old_parts = FindOldParts({.installed = InstalledParts(), .released = g_released});
        if (old_parts.empty()) { Log("update check: this is the latest release"); }
        for (const OldPart& part : old_parts) {
            Log("update check: %s %s is available, installed is %s", part.name.c_str(), VersionText(part.released).c_str(),
                VersionText(part.installed).c_str());
        }
    }
    return old_parts;
}

}  // namespace bsr
