#pragma once
// The replay files, in bsim\replays next to the settings.
#include <optional>
#include <string>
#include <vector>

#include "replay_file.h"

namespace bsr {

// `ini_path`: from BsimCore. Everything else here takes the folder that this returns.
auto ReplayFolder(const wchar_t* ini_path) -> std::wstring;

// Makes the folder if it isn't there. Returns the name of the new file, or nothing if that failed.
auto SaveReplay(const std::wstring& folder, const Replay& replay) -> std::optional<std::string>;
auto LoadReplay(const std::wstring& path) -> std::optional<Replay>;

struct ReplayEntry {
    std::wstring path;
    std::string name;  // UTF-8, without the extension
    uint64_t written = 0;
};
// The newest first.
auto ListReplays(const std::wstring& folder) -> std::vector<ReplayEntry>;
// Changes when a file is added, renamed or deleted. 0 if there is no folder.
auto FolderChanged(const std::wstring& folder) -> uint64_t;

}  // namespace bsr
