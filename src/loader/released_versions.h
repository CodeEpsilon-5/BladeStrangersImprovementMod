#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bsr {

// versions.txt of the latest release: the versions of its DLLs. release/make_release.sh writes it:
//
//   bsim-versions 1
//   winmm 0.7.0
//   rollback 0.5.2
//
// It comes from the network, so nothing in it is trusted. One thing out of place, and all of it is ignored. Only numbers
// are used from it: the player never sees text or a link from this file.
// Every older version of the mod reads it too, so a change to the format would hide new releases from their players.
constexpr std::string_view kVersionsFirstLine = "bsim-versions 1";
constexpr size_t kMostVersionsBytes = 4096;
constexpr const char* kLoaderPart = "winmm";

using Version = std::array<uint32_t, 3>;

struct PartVersion {
    std::string name;  // winmm, or the id of an extension
    Version version;
};

// A part that is installed in an older version than the released one.
struct OldPart {
    std::string name;
    Version installed;
    Version released;
};

inline auto VersionText(const Version& version) -> std::string {
    return std::to_string(version[0]) + "." + std::to_string(version[1]) + "." + std::to_string(version[2]);
}

// Exactly three numbers with dots between them, like 0.7.0.
inline auto ParseVersion(std::string_view text) -> std::optional<Version> {
    constexpr size_t kMostDigits = 5;
    constexpr uint32_t kTen = 10;
    Version version = {};
    for (size_t i = 0; i < version.size(); ++i) {
        const size_t length = i + 1 < version.size() ? text.find('.') : text.size();
        if (length == std::string_view::npos || length == 0 || length > kMostDigits) { return std::nullopt; }
        for (const char digit : text.substr(0, length)) {
            if (digit < '0' || digit > '9') { return std::nullopt; }
            version.at(i) = (version.at(i) * kTen) + static_cast<uint32_t>(digit - '0');
        }
        text.remove_prefix(std::min(length + 1, text.size()));
    }
    return version;
}

inline auto IsPartName(std::string_view name) -> bool {
    constexpr size_t kLongestName = 32;
    return !name.empty() && name.size() <= kLongestName && std::ranges::all_of(name, [](char letter) -> bool {
        return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') || letter == '_' || letter == '-';
    });
}

// Nothing if the text isn't exactly in the format above.
inline auto ParseReleasedVersions(std::string_view text) -> std::optional<std::vector<PartVersion>> {
    constexpr size_t kMostParts = 32;
    if (text.size() > kMostVersionsBytes) { return std::nullopt; }
    std::vector<PartVersion> parts;
    for (bool first = true; !text.empty(); first = false) {
        const size_t length = text.find('\n');
        if (length == std::string_view::npos) { return std::nullopt; }  // cut off
        const std::string_view line = text.substr(0, length);
        text.remove_prefix(length + 1);
        if (first) {
            if (line != kVersionsFirstLine) { return std::nullopt; }
            continue;
        }
        const size_t space = line.find(' ');
        if (space == std::string_view::npos || parts.size() >= kMostParts) { return std::nullopt; }
        const std::string_view name = line.substr(0, space);
        const std::optional<Version> version = ParseVersion(line.substr(space + 1));
        const bool twice = std::ranges::any_of(parts, [&](const PartVersion& part) -> bool { return part.name == name; });
        if (!IsPartName(name) || !version || twice) { return std::nullopt; }
        parts.push_back({.name = std::string(name), .version = *version});
    }
    if (parts.empty()) { return std::nullopt; }
    return parts;
}

// What is installed in an older version. Parts that only one side has don't count: a player may have deleted an
// extension, or have others that aren't part of the mod.
struct Comparison {
    const std::vector<PartVersion>& installed;
    const std::vector<PartVersion>& released;
};
inline auto FindOldParts(const Comparison& both) -> std::vector<OldPart> {
    std::vector<OldPart> old_parts;
    for (const PartVersion& mine : both.installed) {
        for (const PartVersion& theirs : both.released) {
            if (mine.name == theirs.name && mine.version < theirs.version) {
                old_parts.push_back({.name = mine.name, .installed = mine.version, .released = theirs.version});
            }
        }
    }
    return old_parts;
}

}  // namespace bsr
