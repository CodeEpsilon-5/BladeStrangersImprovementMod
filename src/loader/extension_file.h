#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>

#include "bsim_extension.h"

namespace bsr {

// What the file of a DLL says about itself, read without running any of its code: Windows would already
// run some while it loads it. The file may be anything, so every read is checked.
enum class FileProblem : uint8_t {
    kNone,
    kBlocked,  // the file is there, but Windows can't open or load it
    kNotADll,
    kNot32Bit,
    kNotAnExtension,
    kTooOld,  // made for an older interface than ours
    kTooNew,
    kBadDeclaration,
};
struct ExtensionFile {
    FileProblem problem = FileProblem::kNotADll;
    BsimDeclaration declaration = {};  // only if there is no problem, with zeros where the file's is shorter
};

namespace extension_file {

// The text up to the first zero. Empty if there is none.
template <size_t Size>
auto Text(const std::array<char, Size>& text) -> std::string_view {
    const auto* const end = std::find(text.begin(), text.end(), '\0');
    return end == text.end() ? std::string_view() : std::string_view(text.data(), static_cast<size_t>(end - text.begin()));
}

inline auto IsLowercase(char letter) -> bool { return letter >= 'a' && letter <= 'z'; }

// Lowercase only, because the names in an ini don't tell the cases apart. The two others are names in the
// lobby entry of the mod, see lobby_entry.h.
inline auto ValidId(std::string_view name) -> bool {
    return !name.empty() && std::ranges::all_of(name, &IsLowercase) && name != "loader" && name != "rematch";
}

inline auto ValidVersion(std::string_view version) -> bool {
    return !version.empty() && std::ranges::all_of(version, [](char letter) -> bool {
        return IsLowercase(letter) || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') ||
               letter == '.' || letter == '+' || letter == '-';
    });
}

inline auto ValidDeclaration(const BsimDeclaration& declaration) -> bool {
    constexpr int32_t kHighestNetworkVersion = 1000000;  // that the lobby entry can have
    return ValidId(Text(declaration.id)) && ValidVersion(Text(declaration.version)) && declaration.network_version >= 0 &&
           declaration.network_version <= kHighestNetworkVersion &&
           (declaration.gameplay == BsimGameplay::kUnchanged || declaration.gameplay == BsimGameplay::kChanged ||
            // It has to go away before anything online, so others never see it.
            (declaration.gameplay == BsimGameplay::kOffline && declaration.switching == BsimSwitching::kAnytime &&
             declaration.network_version == 0)) &&
           (declaration.switching == BsimSwitching::kRestart || declaration.switching == BsimSwitching::kAnytime);
}

// Reads a 32-bit Windows DLL. Offsets are in the file, and an RVA is where something is once it is loaded.
class Image {
public:
    explicit Image(std::span<const char> file) : file_(file) {}

    // Checks the headers and finds the exports.
    auto Open() -> FileProblem {
        constexpr uint16_t kDosMagic = 0x5A4D;
        constexpr uint16_t kIntel32 = 0x14C;
        constexpr uint16_t kIsDll = 0x2000;
        constexpr uint16_t kOptionalMagic32 = 0x10B;
        constexpr uint32_t kNtMagic = 0x4550;
        constexpr uint32_t kNtOffset = 0x3C;
        uint16_t dos_magic = 0;
        uint32_t nt_headers = 0;
        uint32_t nt_magic = 0;
        if (!Read(0, dos_magic) || dos_magic != kDosMagic || !Read(kNtOffset, nt_headers) || !Read(nt_headers, nt_magic) ||
            nt_magic != kNtMagic) {
            return FileProblem::kNotADll;
        }
        const uint64_t header = uint64_t{nt_headers} + sizeof(nt_magic);
        constexpr uint32_t kSectionCount = 2;
        constexpr uint32_t kOptionalSize = 16;
        constexpr uint32_t kFlags = 18;
        constexpr uint32_t kHeaderSize = 20;
        uint16_t machine = 0;
        uint16_t optional_size = 0;
        uint16_t flags = 0;
        uint16_t magic = 0;
        if (!Read(header, machine) || !Read(header + kSectionCount, section_count_) ||
            !Read(header + kOptionalSize, optional_size) || !Read(header + kFlags, flags) || (flags & kIsDll) == 0) {
            return FileProblem::kNotADll;
        }
        const uint64_t optional = header + kHeaderSize;
        if (machine != kIntel32 || !Read(optional, magic) || magic != kOptionalMagic32) {
            return FileProblem::kNot32Bit;
        }
        sections_ = optional + optional_size;
        constexpr uint32_t kExportDirectory = 96;
        if (!Read(optional + kExportDirectory, exports_) || exports_ == 0) {
            return FileProblem::kNotAnExtension;
        }
        return FileProblem::kNone;
    }

    // The RVA of an export, or 0.
    [[nodiscard]] auto Export(std::string_view wanted) const -> uint32_t {
        constexpr uint32_t kNameCount = 24;
        constexpr uint32_t kAddresses = 28;
        constexpr uint32_t kNames = 32;
        constexpr uint32_t kOrdinals = 36;
        constexpr uint32_t kMostNames = 0x10000;
        uint32_t count = 0;
        uint32_t addresses = 0;
        uint32_t names = 0;
        uint32_t ordinals = 0;
        if (!ReadLoaded(exports_ + kNameCount, count) || !ReadLoaded(exports_ + kAddresses, addresses) ||
            !ReadLoaded(exports_ + kNames, names) || !ReadLoaded(exports_ + kOrdinals, ordinals)) {
            return 0;
        }
        for (uint32_t i = 0; i < std::min(count, kMostNames); ++i) {
            uint32_t name = 0;
            uint32_t address = 0;
            uint16_t ordinal = 0;
            if (!ReadLoaded(names + (i * sizeof(name)), name)) {
                return 0;
            }
            if (IsName(name, wanted)) {
                return ReadLoaded(ordinals + (i * sizeof(ordinal)), ordinal) &&
                               ReadLoaded(addresses + (ordinal * sizeof(address)), address)
                           ? address
                           : 0;
            }
        }
        return 0;
    }

    // Copies `size` bytes that will be at `rva`. False if they aren't all in the file.
    auto CopyLoaded(uint64_t rva, void* target, uint64_t size) const -> bool {
        constexpr uint32_t kSectionSize = 40;
        constexpr uint32_t kRva = 12;
        constexpr uint32_t kFileSize = 16;
        constexpr uint32_t kFileOffset = 20;
        for (uint32_t i = 0; i < section_count_; ++i) {
            const uint64_t section = sections_ + (uint64_t{i} * kSectionSize);
            uint32_t start = 0;
            uint32_t in_file = 0;
            uint32_t offset = 0;
            if (!Read(section + kRva, start) || !Read(section + kFileSize, in_file) || !Read(section + kFileOffset, offset)) {
                return false;
            }
            if (rva >= start && rva - start < in_file) {
                return size <= in_file - (rva - start) && Copy(offset + (rva - start), target, size);
            }
        }
        return false;
    }

private:
    auto Copy(uint64_t offset, void* target, uint64_t size) const -> bool {
        if (offset > file_.size() || size > file_.size() - offset) {
            return false;
        }
        std::memcpy(target, file_.data() + offset, static_cast<size_t>(size));
        return true;
    }
    template <typename Number>
    auto Read(uint64_t offset, Number& number) const -> bool {
        return Copy(offset, &number, sizeof(number));
    }
    template <typename Number>
    auto ReadLoaded(uint64_t rva, Number& number) const -> bool {
        return CopyLoaded(rva, &number, sizeof(number));
    }
    [[nodiscard]] auto IsName(uint32_t rva, std::string_view wanted) const -> bool {
        for (size_t i = 0; i <= wanted.size(); ++i) {
            char letter = 0;
            if (!ReadLoaded(uint64_t{rva} + i, letter) || letter != (i < wanted.size() ? wanted[i] : '\0')) {
                return false;
            }
        }
        return true;
    }

    std::span<const char> file_;
    uint64_t sections_ = 0;
    uint32_t exports_ = 0;
    uint16_t section_count_ = 0;
};

}  // namespace extension_file

inline auto ReadExtensionFile(std::span<const char> file) -> ExtensionFile {
    static_assert(std::is_trivially_copyable_v<BsimDeclaration>);
    extension_file::Image image(file);
    if (const FileProblem problem = image.Open(); problem != FileProblem::kNone) {
        return {.problem = problem};
    }
    const uint32_t address = image.Export("BsimExtensionDeclaration");
    if (image.Export("BsimLoad") == 0) {
        return {.problem = FileProblem::kNotAnExtension};
    }
    if (address == 0) {
        // Interface 1, of version 0.5.0, had a function in its place.
        return {.problem = image.Export("BsimInterface") != 0 ? FileProblem::kTooOld : FileProblem::kNotAnExtension};
    }
    ExtensionFile result = {.problem = FileProblem::kBadDeclaration};
    BsimDeclaration& declaration = result.declaration;
    // Only these two are the same in every interface.
    if (!image.CopyLoaded(address, &declaration, sizeof(declaration.size) + sizeof(declaration.interface_version))) {
        return result;
    }
    if (declaration.interface_version != kBsimInterface) {
        result.problem = declaration.interface_version < kBsimInterface ? FileProblem::kTooOld : FileProblem::kTooNew;
        return result;
    }
    const uint32_t size = std::min<uint32_t>(declaration.size, sizeof(declaration));
    if (image.CopyLoaded(address, &declaration, size) && extension_file::ValidDeclaration(declaration)) {
        result.problem = FileProblem::kNone;
    }
    return result;
}

}  // namespace bsr
