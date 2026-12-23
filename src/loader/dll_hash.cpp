#include "dll_hash.h"

#include <windows.h>

#include <bcrypt.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "log.h"

namespace bsr {
namespace {

constexpr size_t kSha256Bytes = 32;

auto ReadFileOf(HMODULE dll) -> std::vector<char> {
    std::array<wchar_t, MAX_PATH> path = {};
    if (GetModuleFileNameW(dll, path.data(), MAX_PATH) == 0) {
        return {};
    }
    std::ifstream file(path.data(), std::ios::binary | std::ios::ate);
    if (!file) {
        return {};
    }
    std::vector<char> bytes(static_cast<size_t>(file.tellg()));
    file.seekg(0);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
        return {};
    }
    return bytes;
}

// Empty if it failed.
auto Sha256(std::vector<char> bytes) -> std::string {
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

void LogDllHash(HMODULE dll, const char* name) {
    std::vector<char> bytes = ReadFileOf(dll);
    const std::string hash = bytes.empty() ? std::string() : Sha256(std::move(bytes));
    Log("%s: SHA-256 %s", name, hash.empty() ? "unknown, the file could not be read" : hash.c_str());
}

}  // namespace bsr
