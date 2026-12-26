#include "replay_folder.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>
#include <tuple>

namespace bsr {
namespace {

constexpr std::wstring_view kExtension = L".bsreplay";
constexpr DWORD kBiggestFile = 32 * 1024 * 1024;

auto Number(const FILETIME& time) -> uint64_t {
    constexpr unsigned kHighBits = 32;
    return (uint64_t{time.dwHighDateTime} << kHighBits) | time.dwLowDateTime;
}

auto Utf8(const std::wstring& text) -> std::string {
    const int length = static_cast<int>(text.size());
    std::string result(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length, nullptr, 0, nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), length, result.data(), static_cast<int>(result.size()), nullptr, nullptr);
    return result;
}

class File {
public:
    File(const std::wstring& path, DWORD access, DWORD creation)
        : m_handle(CreateFileW(path.c_str(), access, FILE_SHARE_READ, nullptr, creation, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ~File() {
        if (open()) { CloseHandle(m_handle); }
    }
    File(const File&) = delete;
    File(File&&) = delete;
    auto operator=(const File&) -> File& = delete;
    auto operator=(File&&) -> File& = delete;

    [[nodiscard]] auto open() const -> bool { return m_handle != INVALID_HANDLE_VALUE; }
    [[nodiscard]] auto handle() const -> HANDLE { return m_handle; }

private:
    HANDLE m_handle;
};

auto WriteBytes(const std::wstring& path, const std::vector<uint8_t>& bytes) -> bool {
    const File file(path, GENERIC_WRITE, CREATE_ALWAYS);
    DWORD written = 0;
    return file.open() && WriteFile(file.handle(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) != 0 &&
           written == bytes.size();
}

}  // namespace

auto ReplayFolder(const wchar_t* ini_path) -> std::wstring {
    const std::wstring path = ini_path;
    const size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1)) + L"bsim\\replays";
}

auto SaveReplay(const std::wstring& folder, const Replay& replay) -> std::optional<std::string> {
    const std::wstring parent = folder.substr(0, folder.find_last_of(L'\\'));
    CreateDirectoryW(parent.c_str(), nullptr);
    CreateDirectoryW(folder.c_str(), nullptr);
    SYSTEMTIME now = {};
    GetLocalTime(&now);
    constexpr size_t kLongest = 64;
    std::array<char, kLongest> time = {};
    static_cast<void>(std::snprintf(time.data(), time.size(), "%04u-%02u-%02u %02u-%02u-%02u ", now.wYear, now.wMonth, now.wDay,
                                    now.wHour, now.wMinute, now.wSecond));
    std::string name = time.data() + DescribeReplay(replay);
    const std::wstring path = folder + L"\\" + std::wstring(name.begin(), name.end());  // only ASCII
    // Under another name first, so that a file that is only half there never looks like a replay.
    const std::wstring unfinished = path + L".tmp";
    if (!WriteBytes(unfinished, PackReplay(replay)) ||
        MoveFileExW(unfinished.c_str(), (path + std::wstring(kExtension)).c_str(), 0) == 0) {
        DeleteFileW(unfinished.c_str());
        return std::nullopt;
    }
    return name;
}

auto LoadReplay(const std::wstring& path) -> std::optional<Replay> {
    const File file(path, GENERIC_READ, OPEN_EXISTING);
    if (!file.open()) { return std::nullopt; }
    const DWORD size = GetFileSize(file.handle(), nullptr);
    if (size > kBiggestFile) { return std::nullopt; }  // also after an error
    std::vector<uint8_t> bytes(size);
    DWORD read = 0;
    if (ReadFile(file.handle(), bytes.data(), size, &read, nullptr) == 0 || read != size) { return std::nullopt; }
    return UnpackReplay(bytes);
}

auto ListReplays(const std::wstring& folder) -> std::vector<ReplayEntry> {
    std::vector<ReplayEntry> entries;
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"\\*" + std::wstring(kExtension)).c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) { return entries; }
    do {
        const std::wstring_view name = found.cFileName;
        // Windows also finds longer extensions that begin like this one.
        if (!name.ends_with(kExtension) || (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) { continue; }
        entries.push_back({
            .path = folder + L"\\" + std::wstring(name),
            .name = Utf8(std::wstring(name.substr(0, name.size() - kExtension.size()))),
            .written = Number(found.ftLastWriteTime),
        });
    } while (FindNextFileW(search, &found) != 0);
    FindClose(search);
    std::ranges::sort(entries, [](const ReplayEntry& left, const ReplayEntry& right) -> bool {
        return std::tie(left.written, left.name) > std::tie(right.written, right.name);
    });
    return entries;
}

auto FolderChanged(const std::wstring& folder) -> uint64_t {
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (GetFileAttributesExW(folder.c_str(), GetFileExInfoStandard, &data) == 0) { return 0; }
    return Number(data.ftLastWriteTime);
}

}  // namespace bsr
