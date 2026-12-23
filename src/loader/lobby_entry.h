#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace bsr {

// What a copy of the mod tells the others in the Steam lobby about itself, in its player's own lobby
// member data. There are two entries, because older versions only know the first:
//   "bsrollback"  "protocol:version", and ":off" after it if rollback doesn't work on that PC.
//                 Up to 0.4.9, that one protocol number was for rollback and rematches together.
//   "bsim"        "loader=0.5.0 rematch=8 rollback=0.5.0/8": the version of winmm.dll, the version of the
//                 messages about rematches, then every extension with its version and its network version,
//                 and "/off" if it couldn't start.
constexpr const char* kOldLobbyKey = "bsrollback";
constexpr const char* kLobbyKey = "bsim";

struct ExtensionEntry {
    std::string id, version;
    int network_version = 0;
    bool working = false;
};
struct ModEntry {
    std::string version;  // of winmm.dll; empty: doesn't have the mod
    int rematch = 0;      // version of the messages about rematches
    std::vector<ExtensionEntry> extensions;

    [[nodiscard]] auto Find(std::string_view name) const -> const ExtensionEntry* {
        for (const ExtensionEntry& extension : extensions) {
            if (extension.id == name) {
                return &extension;
            }
        }
        return nullptr;
    }
};

namespace lobby_entry {

constexpr size_t kMostText = 16, kMostExtensions = 16;
constexpr long kHighestNumber = 1000000;

// Other players wrote these: keep them short and plain.
inline auto Plain(std::string_view text) -> std::string {
    std::string plain;
    for (const char letter : text) {
        if (letter > ' ' && letter <= '~' && plain.size() < kMostText) {
            plain += letter;
        }
    }
    return plain;
}

// A number above 0, or 0 if this is anything else.
inline auto Number(std::string_view text) -> int {
    const std::string digits(text);
    char* end = nullptr;
    const long number = std::strtol(digits.c_str(), &end, 10);
    return *end == '\0' && number > 0 && number <= kHighestNumber ? static_cast<int>(number) : 0;
}

// Cuts off and returns what is before the next `separator`.
inline auto Next(std::string_view& text, char separator) -> std::string_view {
    const size_t end = text.find(separator);
    const std::string_view part = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    return part;
}

// The number in the old entry. Older versions offer both rollback and rematches if it is equal to theirs,
// and only rematches if rollback is off.
inline auto OldNumber(const ModEntry& entry) -> int {
    const ExtensionEntry* rollback = entry.Find("rollback");
    return rollback != nullptr && rollback->working ? rollback->network_version : entry.rematch;
}

}  // namespace lobby_entry

inline auto WriteOldEntry(const ModEntry& entry) -> std::string {
    const ExtensionEntry* rollback = entry.Find("rollback");
    const bool working = rollback != nullptr && rollback->working;
    return std::to_string(lobby_entry::OldNumber(entry)) + ":" + entry.version + (working ? "" : ":off");
}

inline auto WriteEntry(const ModEntry& entry) -> std::string {
    std::string text = "loader=" + entry.version + " rematch=" + std::to_string(entry.rematch);
    for (const ExtensionEntry& extension : entry.extensions) {
        text += " " + extension.id + "=" + extension.version + "/" + std::to_string(extension.network_version) +
                (extension.working ? "" : "/off");
    }
    return text;
}

// `text` and `old_text` are that player's two entries, empty if they have none. `ours` is our own.
inline auto ReadEntries(std::string_view text, std::string_view old_text, const ModEntry& ours) -> ModEntry {
    using namespace lobby_entry;
    ModEntry entry;
    while (!text.empty()) {
        std::string_view value = Next(text, ' ');
        const std::string name = Plain(Next(value, '='));
        if (name == "loader") {
            entry.version = Plain(value);
        } else if (name == "rematch") {
            entry.rematch = Number(value);
        } else if (!name.empty() && entry.extensions.size() < kMostExtensions) {
            const std::string version = Plain(Next(value, '/'));
            const int network_version = Number(Next(value, '/'));
            if (network_version != 0) {
                entry.extensions.push_back(
                    {.id = name, .version = version, .network_version = network_version, .working = value != "off"});
            }
        }
    }
    if (!entry.version.empty()) {
        return entry;
    }

    // 0.4.9 or older. Their mod offers a rematch only if our old entry has their number.
    entry = {};
    const int number = Number(Next(old_text, ':'));
    const std::string version = Plain(Next(old_text, ':'));
    if (number == 0 || version.empty()) {
        return entry;
    }
    entry.version = version;
    entry.rematch = number == OldNumber(ours) ? number : 0;
    entry.extensions.push_back(
        {.id = "rollback", .version = version, .network_version = number, .working = old_text != "off"});
    return entry;
}

}  // namespace bsr
