#include "replay_file.h"

#include <algorithm>
#include <cstdio>
#include <string_view>

namespace bsr {
namespace {

constexpr std::string_view kMagic = "BSREPLAY";
constexpr uint32_t kFormat = 1;
constexpr uint32_t kMostRounds = 64;
constexpr uint32_t kMostInputs = 60 * 60 * 60;  // an hour
constexpr uint32_t kMostVersionBytes = 32;

constexpr uint32_t kBits = 32, kByteBits = 8;
constexpr uint32_t kHashStart = 2166136261U, kHashPrime = 16777619U;  // FNV-1a

// The game's own names, by the number of the character.
constexpr std::array<const char*, 18> kCharacters = {
    nullptr, "Solange", "Ali",         "Liongate", "Kawase", "Noko",         "Master", "Helen", "Emiko",
    "Curly", "Lina",    "ShovelKnight", "Quote",    "Isaac",  "Gunvolt",      "Sexy Kawase", "Pia", "Aban",
};
constexpr size_t kFirstCharacter = 0x21, kFighterSize = 0x18;  // in a round's header

auto CharacterOf(const ReplayRound& round, size_t fighter) -> const char* {
    const size_t character = round.header[kFirstCharacter + (fighter * kFighterSize)];
    return character < kCharacters.size() ? kCharacters[character] : nullptr;
}

auto Hash(uint32_t hash, uint32_t value) -> uint32_t {
    constexpr uint32_t kByte = 0xFF;
    for (uint32_t shift = 0; shift < kBits; shift += kByteBits) { hash = (hash ^ ((value >> shift) & kByte)) * kHashPrime; }
    return hash;
}
auto HashBytes(std::span<const uint8_t> bytes) -> uint32_t {
    uint32_t hash = kHashStart;
    for (const uint8_t byte : bytes) { hash = (hash ^ byte) * kHashPrime; }
    return hash;
}

// Numbers are little endian.
class Writer {
public:
    void Number(uint32_t value) {
        for (uint32_t shift = 0; shift < kBits; shift += kByteBits) { m_bytes.push_back(static_cast<uint8_t>(value >> shift)); }
    }
    template <typename Range>
    void Bytes(const Range& range) {
        for (const auto value : range) { m_bytes.push_back(static_cast<uint8_t>(value)); }
    }
    [[nodiscard]] auto bytes() const -> const std::vector<uint8_t>& { return m_bytes; }

private:
    std::vector<uint8_t> m_bytes;
};

// Gives zeros after the end, and remembers that it did.
class Reader {
public:
    explicit Reader(std::span<const uint8_t> bytes) : m_rest(bytes) {}

    auto Number() -> uint32_t {
        uint32_t value = 0;
        uint32_t shift = 0;
        for (const uint8_t byte : Bytes(sizeof(value))) {
            value |= uint32_t{byte} << shift;
            shift += kByteBits;
        }
        return value;
    }
    // Zero if it is above `most`.
    auto Count(uint32_t most) -> uint32_t {
        const uint32_t count = Number();
        if (count > most) { m_good = false; }
        return m_good ? count : 0;
    }
    auto Bytes(size_t count) -> std::span<const uint8_t> {
        if (count > m_rest.size()) {
            m_good = false;
            m_rest = {};
            return {};
        }
        const auto taken = m_rest.first(count);
        m_rest = m_rest.subspan(count);
        return taken;
    }
    [[nodiscard]] auto good() const -> bool { return m_good; }
    [[nodiscard]] auto rest() const -> std::span<const uint8_t> { return m_rest; }

private:
    std::span<const uint8_t> m_rest;
    bool m_good = true;
};

// Players hold a button for many ticks, so equal inputs in a row are kept once, with their number.
void PackInputs(Writer& writer, const std::vector<ReplayInput>& inputs) {
    writer.Number(static_cast<uint32_t>(inputs.size()));
    for (auto first = inputs.begin(); first != inputs.end();) {
        const auto end = std::find_if(first, inputs.end(), [&](const ReplayInput& input) -> bool { return input != *first; });
        writer.Number(static_cast<uint32_t>(end - first));
        for (const uint32_t value : {first->held, first->pressed, first->released, first->repeated}) { writer.Number(value); }
        writer.Number(first->more ? 1 : 0);
        first = end;
    }
}

auto UnpackInputs(Reader& reader, std::vector<ReplayInput>& inputs) -> bool {
    const uint32_t count = reader.Count(kMostInputs);
    while (reader.good() && inputs.size() < count) {
        const uint32_t equal = reader.Count(count - static_cast<uint32_t>(inputs.size()));
        ReplayInput input;
        input.held = reader.Number();
        input.pressed = reader.Number();
        input.released = reader.Number();
        input.repeated = reader.Number();
        input.more = reader.Number() != 0;
        if (equal == 0) { return false; }
        inputs.insert(inputs.end(), equal, input);
    }
    // The game goes on to the next input of the same tick without looking whether there is one.
    return reader.good() && (inputs.empty() || !inputs.back().more);
}

auto UnpackRound(Reader& reader) -> std::optional<ReplayRound> {
    ReplayRound round;
    std::ranges::copy(reader.Bytes(round.header.size()), round.header.begin());
    for (auto& values : round.unset) {
        for (uint32_t& value : values) { value = reader.Number(); }
    }
    for (std::vector<ReplayInput>& inputs : round.inputs) {
        if (!UnpackInputs(reader, inputs)) { return std::nullopt; }
    }
    const uint32_t checks = reader.Count(kMostInputs);
    for (uint32_t i = 0; i < checks && reader.good(); ++i) {
        const uint32_t input = reader.Number();
        round.checks.push_back({.input = input, .hash = reader.Number()});
    }
    for (size_t i = 0; i < kReplayFighters; ++i) {
        if (CharacterOf(round, i) == nullptr) { return std::nullopt; }
    }
    if (!reader.good()) { return std::nullopt; }
    return round;
}

}  // namespace

auto ReplayRound::Length() const -> uint32_t {
    return static_cast<uint32_t>(std::max(inputs[0].size(), inputs[1].size()));
}

auto Replay::Length() const -> uint32_t {
    uint32_t length = 0;
    for (const ReplayRound& round : rounds) { length += round.Length(); }
    return length;
}

auto PackReplay(const Replay& replay) -> std::vector<uint8_t> {
    Writer body;
    const std::string_view version = std::string_view(replay.version).substr(0, kMostVersionBytes);
    body.Number(static_cast<uint32_t>(version.size()));
    body.Bytes(version);
    body.Number(replay.online ? 1 : 0);
    body.Number(static_cast<uint32_t>(replay.rounds.size()));
    for (const ReplayRound& round : replay.rounds) {
        body.Bytes(round.header);
        for (const auto& values : round.unset) {
            for (const uint32_t value : values) { body.Number(value); }
        }
        for (const std::vector<ReplayInput>& inputs : round.inputs) { PackInputs(body, inputs); }
        body.Number(static_cast<uint32_t>(round.checks.size()));
        for (const ReplayCheck& check : round.checks) {
            body.Number(check.input);
            body.Number(check.hash);
        }
    }
    Writer file;
    file.Bytes(kMagic);
    file.Number(kFormat);
    file.Number(HashBytes(body.bytes()));
    file.Bytes(body.bytes());
    return file.bytes();
}

auto UnpackReplay(std::span<const uint8_t> bytes) -> std::optional<Replay> {
    Reader reader(bytes);
    if (!std::ranges::equal(reader.Bytes(kMagic.size()), kMagic,
                            [](uint8_t byte, char letter) -> bool { return byte == static_cast<uint8_t>(letter); })) {
        return std::nullopt;
    }
    if (reader.Number() != kFormat || reader.Number() != HashBytes(reader.rest())) { return std::nullopt; }
    Replay replay;
    for (const uint8_t letter : reader.Bytes(reader.Count(kMostVersionBytes))) {
        replay.version.push_back(static_cast<char>(letter));
    }
    replay.online = reader.Number() != 0;
    const uint32_t rounds = reader.Count(kMostRounds);
    for (uint32_t i = 0; i < rounds; ++i) {
        std::optional<ReplayRound> round = UnpackRound(reader);
        if (!round) { return std::nullopt; }
        replay.rounds.push_back(std::move(*round));
    }
    if (!reader.good() || !reader.rest().empty() || replay.rounds.empty()) { return std::nullopt; }
    return replay;
}

auto HashInputs(const ReplayRound& round) -> uint32_t {
    uint32_t hash = kHashStart;
    for (const std::vector<ReplayInput>& inputs : round.inputs) {
        hash = Hash(hash, static_cast<uint32_t>(inputs.size()));
        for (const ReplayInput& input : inputs) {
            for (const uint32_t value : {input.held, input.pressed, input.released, input.repeated}) { hash = Hash(hash, value); }
            hash = Hash(hash, input.more ? 1 : 0);
        }
    }
    return hash;
}

auto DescribeReplay(const Replay& replay) -> std::string {
    if (replay.rounds.empty()) { return "Empty"; }
    constexpr uint32_t kTicksPerSecond = 60;
    constexpr uint32_t kSecondsPerMinute = 60;
    constexpr size_t kLongest = 32;
    const auto name = [&](size_t fighter) -> std::string {
        const char* const character = CharacterOf(replay.rounds.front(), fighter);
        return character != nullptr ? character : "Unknown";
    };
    const uint32_t seconds = replay.Length() / kTicksPerSecond;
    std::array<char, kLongest> length = {};
    static_cast<void>(std::snprintf(length.data(), length.size(), " %um%02us", static_cast<unsigned>(seconds / kSecondsPerMinute),
                                    static_cast<unsigned>(seconds % kSecondsPerMinute)));
    return name(0) + " vs " + name(1) + length.data();
}

}  // namespace bsr
