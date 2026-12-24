#include "dll_hash.h"

#include <windows.h>

#include <bcrypt.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <vector>

#include "log.h"

namespace bsr {
namespace {

constexpr size_t kSha256Bytes = 32;

// Empty if it failed.
auto Sha256(std::vector<char>& bytes) -> std::string {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        return {};
    }
    std::array<UCHAR, kSha256Bytes> digest = {};
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool done = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    if (done) {
        done = BCryptHashData(hash, reinterpret_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()), 0) == 0 &&
               BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!done) {
        return {};
    }
    constexpr std::string_view kDigits = "0123456789abcdef";
    constexpr uint32_t kBase = 16;
    std::string text;
    for (const uint32_t byte : digest) {
        text += kDigits[byte / kBase];
        text += kDigits[byte % kBase];
    }
    return text;
}

}  // namespace

auto ReadDll(const wchar_t* path) -> std::vector<char> {
    constexpr std::streamoff kMostBytes = 67108864;
    SetLastError(ERROR_SUCCESS);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        Log("a DLL could not be opened (error %lu)", GetLastError());
        return {};
    }
    if (file.tellg() > kMostBytes) {
        return {};
    }
    std::vector<char> bytes(static_cast<size_t>(file.tellg()));
    file.seekg(0);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
        return {};
    }
    return bytes;
}

void LogHash(std::vector<char>& file, const char* name) {
    const std::string hash = file.empty() ? std::string() : Sha256(file);
    Log("%s: SHA-256 %s", name, hash.empty() ? "unknown, the file could not be read" : hash.c_str());
}

void LogDllHash(HMODULE dll, const char* name) {
    std::array<wchar_t, MAX_PATH> path = {};
    GetModuleFileNameW(dll, path.data(), MAX_PATH);
    std::vector<char> file = ReadDll(path.data());
    LogHash(file, name);
}

}  // namespace bsr
