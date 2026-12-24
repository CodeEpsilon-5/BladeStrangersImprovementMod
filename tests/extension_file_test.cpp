// Reading what a DLL says about itself: good files, wrong files, and damaged ones that must not crash it.
//   g++ -std=c++20 -fsanitize=address,undefined -Isrc/shared -Isrc/loader tests/extension_file_test.cpp -o test && ./test
#define __cdecl
#include "extension_file.h"

#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace bsr;

int g_failed = 0;
#define CHECK(x) \
    do { if (!(x)) { printf("line %d: %s is wrong\n", __LINE__, #x); ++g_failed; } } while (0)

// The smallest file that has what the reader looks at: one section, at RVA 0x1000 and offset 0x200.
struct File {
    std::vector<char> bytes = std::vector<char>(0x400);
    template <class T>
    void Put(size_t offset, T value) { memcpy(&bytes.at(offset), &value, sizeof(value)); }
    void Name(size_t offset, const std::string& text) { memcpy(&bytes.at(offset), text.c_str(), text.size() + 1); }
};
constexpr uint32_t kNt = 0x40, kOptional = kNt + 24, kSection = kOptional + 0xE0, kData = 0x200, kRva = 0x1000;
constexpr uint32_t kDeclaration = 0x100;

BsimDeclaration Good() {
    return {.size = sizeof(BsimDeclaration), .interface_version = kBsimInterface, .network_version = 3,
            .gameplay = BsimGameplay::kUnchanged, .switching = BsimSwitching::kAnytime, .id = BsimText<kBsimIdSize>("example"), .version = BsimText<kBsimVersionSize>("1.2.3")};
}
File Dll(const BsimDeclaration& declaration, std::vector<std::string> names = {"BsimExtensionDeclaration", "BsimLoad"}) {
    File file;
    file.Put<uint16_t>(0, 0x5A4D);
    file.Put<uint32_t>(0x3C, kNt);
    file.Put<uint32_t>(kNt, 0x4550);
    file.Put<uint16_t>(kNt + 4, 0x14C);
    file.Put<uint16_t>(kNt + 6, 1);
    file.Put<uint16_t>(kNt + 20, 0xE0);
    file.Put<uint16_t>(kNt + 22, 0x2102);
    file.Put<uint16_t>(kOptional, 0x10B);
    file.Put<uint32_t>(kOptional + 96, kRva);
    file.Put<uint32_t>(kSection + 12, kRva);
    file.Put<uint32_t>(kSection + 16, 0x200);
    file.Put<uint32_t>(kSection + 20, kData);
    file.Put<uint32_t>(kData + 24, uint32_t(names.size()));
    file.Put<uint32_t>(kData + 28, kRva + 0x30);
    file.Put<uint32_t>(kData + 32, kRva + 0x40);
    file.Put<uint32_t>(kData + 36, kRva + 0x50);
    for (uint32_t i = 0; i < names.size(); ++i) {
        const uint32_t at = 0x60 + i * 0x20;
        file.Put<uint32_t>(kData + 0x30 + i * 4, kRva + kDeclaration);
        file.Put<uint32_t>(kData + 0x40 + i * 4, kRva + at);
        file.Put<uint16_t>(kData + 0x50 + i * 2, uint16_t(i));
        file.Name(kData + at, names[i]);
    }
    file.Put(kData + kDeclaration, declaration);
    return file;
}
FileProblem Problem(const File& file) { return ReadExtensionFile(file.bytes).problem; }
FileProblem With(void (*change)(BsimDeclaration&)) {
    BsimDeclaration declaration = Good();
    change(declaration);
    return Problem(Dll(declaration));
}

int main() {
    const File good = Dll(Good());
    const ExtensionFile read = ReadExtensionFile(good.bytes);
    CHECK(read.problem == FileProblem::kNone);
    CHECK(extension_file::Text(read.declaration.id) == "example" && extension_file::Text(read.declaration.version) == "1.2.3");
    CHECK(read.declaration.network_version == 3 && read.declaration.gameplay == BsimGameplay::kUnchanged);

    CHECK(ReadExtensionFile({}).problem == FileProblem::kNotADll);
    const std::string text = "not a DLL";
    CHECK(ReadExtensionFile(text).problem == FileProblem::kNotADll);
    File file = good;
    file.Put<uint16_t>(kNt + 22, 0x102);  // a program
    CHECK(Problem(file) == FileProblem::kNotADll);
    file = good;
    file.Put<uint16_t>(kNt + 4, 0x8664);
    file.Put<uint16_t>(kOptional, 0x20B);
    CHECK(Problem(file) == FileProblem::kNot32Bit);
    file = good;
    file.Put<uint32_t>(kOptional + 96, 0);  // no exports
    CHECK(Problem(file) == FileProblem::kNotAnExtension);
    CHECK(Problem(Dll(Good(), {"BsimLoad", "Other"})) == FileProblem::kNotAnExtension);
    CHECK(Problem(Dll(Good(), {"BsimExtensionDeclaration", "BsimLoadMore"})) == FileProblem::kNotAnExtension);
    CHECK(Problem(Dll(Good(), {"BsimInterface", "BsimLoad"})) == FileProblem::kTooOld);

    CHECK(With([](BsimDeclaration& d) { d.interface_version = kBsimInterface - 1; }) == FileProblem::kTooOld);
    CHECK(With([](BsimDeclaration& d) { d.interface_version = kBsimInterface + 1; d.id = {}; }) == FileProblem::kTooNew);
    CHECK(With([](BsimDeclaration& d) { d.gameplay = BsimGameplay::kChanged; }) == FileProblem::kNone);
    CHECK(With([](BsimDeclaration& d) { d.gameplay = BsimGameplay::kOffline; d.network_version = 0; }) == FileProblem::kNone);
    CHECK(With([](BsimDeclaration& d) { d.size += 100; }) == FileProblem::kNone);  // new fields at the end
    for (const auto change : std::initializer_list<void (*)(BsimDeclaration&)>{
             [](BsimDeclaration& d) { d.gameplay = BsimGameplay::kUndeclared; },
             [](BsimDeclaration& d) { d.gameplay = BsimGameplay(4); },
             [](BsimDeclaration& d) { d.gameplay = BsimGameplay::kOffline; },  // with a network version
             [](BsimDeclaration& d) { d.gameplay = BsimGameplay::kOffline; d.network_version = 0; d.switching = BsimSwitching::kRestart; },
             [](BsimDeclaration& d) { d.switching = BsimSwitching(2); },
             [](BsimDeclaration& d) { d.network_version = -1; },
             [](BsimDeclaration& d) { d.size = 8; },
             [](BsimDeclaration& d) { d.id = {}; },
             [](BsimDeclaration& d) { d.id.fill('a'); },  // no end
             [](BsimDeclaration& d) { d.id = BsimText<kBsimIdSize>("Example"); },
             [](BsimDeclaration& d) { d.id = BsimText<kBsimIdSize>("loader"); },
             [](BsimDeclaration& d) { d.version = {}; },
             [](BsimDeclaration& d) { d.version = BsimText<kBsimVersionSize>("1 2"); },
             [](BsimDeclaration& d) { d.version = BsimText<kBsimVersionSize>("1/2"); }})
        CHECK(With(change) == FileProblem::kBadDeclaration);

    // Cut off anywhere, or damaged. Only that it ends and reads nothing outside the file, which the sanitizer sees.
    for (size_t size = 0; size < good.bytes.size(); ++size) {
        const std::vector<char> part(good.bytes.begin(), good.bytes.begin() + long(size));
        CHECK(ReadExtensionFile(part).problem != FileProblem::kNone || size >= kData + kDeclaration + sizeof(BsimDeclaration));
    }
    std::mt19937 random(1);
    for (int round = 0; round < 200000; ++round) {
        file = good;
        for (uint32_t i = 0; i <= round % 4; ++i) file.bytes[random() % file.bytes.size()] = char(random());
        ReadExtensionFile(file.bytes);
    }
    puts(g_failed ? "FAILED" : "PASS");
    return g_failed != 0;
}
