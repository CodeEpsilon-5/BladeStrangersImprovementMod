#include "replay_file.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace bsr {
namespace {

constexpr std::string_view kMagic = "BSREPLAY";
constexpr uint32_t kFormat = 1;
constexpr uint32_t kMostRounds = 9;  // the game's own code for spectators has room for so many
// Of both fighters, in the whole match: an hour. Equal inputs take no room in a file, but each one does in memory, twice.
constexpr uint32_t kMostInputs = 2 * 60 * 60 * 60;
constexpr uint32_t kMostVersionBytes = 32;

constexpr uint32_t kBits = 32, kByteBits = 8;
constexpr uint32_t kHashStart = 2166136261U, kHashPrime = 16777619U;  // FNV-1a

// The game's own names, by the number of the character.
constexpr std::array<const char*, 18> kCharacters = {
    nullptr, "Solange", "Ali",         "Liongate", "Kawase", "Noko",         "Master", "Helen", "Emiko",
    "Curly", "Lina",    "ShovelKnight", "Quote",    "Isaac",  "Gunvolt",      "Sexy Kawase", "Pia", "Aban",
};

// What the game keeps in a round's header: docs/replays.md.
enum HeaderPlace : uint8_t {
    kKind = 0x00,
    kStage = 0x01,
    kRound = 0x02,
    kRoundsToWin = 0x03,
    kTimeSetting = 0x04,
    kDamageSetting = 0x05,
    kFirstPlayer = 0x06,  // the lower 4 bits
    kLastRound = 0x07,
    kIntroTicks = 0x08,
    kRandomState = 0x10,
    kFighters = 0x20,
};
enum FighterPlace : uint8_t {
    kPlayedBy = 0x00,
    kCharacter = 0x01,
    kColor = 0x02,
    kWins = 0x03,
    kPosition = 0x08,
    kGauges = 0x14,
    kFighterSize = 0x18,
};

auto FighterHeader(const ReplayRound& round, size_t fighter) -> std::span<const uint8_t> {
    return std::span(round.header).subspan(kFighters + (fighter * kFighterSize), kFighterSize);
}

auto CharacterOf(const ReplayRound& round, size_t fighter) -> const char* {
    const size_t character = FighterHeader(round, fighter)[kCharacter];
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

// `room` is for how many inputs there still is room in this match.
auto UnpackInputs(Reader& reader, std::vector<ReplayInput>& inputs, uint32_t& room) -> bool {
    const uint32_t count = reader.Count(room);
    room -= count;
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

auto FighterMakesSense(const ReplayRound& round, size_t fighter) -> bool {
    constexpr uint8_t kMostPlayedBy = 2;  // the computer
    constexpr uint8_t kMostColor = 7;
    constexpr uint32_t kMostGauge = 3000;
    constexpr float kFarthest = 100;  // they start at 1.5, and no stage is wider than this
    const std::span<const uint8_t> header = FighterHeader(round, fighter);
    if (CharacterOf(round, fighter) == nullptr || header[kPlayedBy] > kMostPlayedBy || header[kColor] > kMostColor ||
        header[kWins] >= round.header[kRoundsToWin]) {
        return false;
    }
    Reader position(header.subspan(kPosition, 3 * sizeof(float)));
    for (int i = 0; i < 3; ++i) {
        const auto place = std::bit_cast<float>(position.Number());
        if (!std::isfinite(place) || std::abs(place) > kFarthest) { return false; }
    }
    const uint32_t gauges = Reader(header.subspan(kGauges)).Number();  // two of 16 bits
    constexpr uint32_t kHalf = 16;
    constexpr uint32_t kLowHalf = 0xFFFF;
    return (gauges & kLowHalf) <= kMostGauge && (gauges >> kHalf) <= kMostGauge;
}

// The game looks most of these numbers up in tables without checking them.
auto HeaderMakesSense(const ReplayRound& round) -> bool {
    constexpr std::array<uint8_t, 4> kKinds = {5, 0xB, 0xC, 0xD};  // versus, ranked, room, casual
    constexpr uint8_t kMostStage = 18;
    constexpr uint8_t kMostRoundsToWin = 5;
    constexpr uint8_t kMostTimeSetting = 3;
    constexpr uint8_t kMostDamageSetting = 4;
    constexpr uint8_t kPlayerBits = 0xF;
    constexpr uint8_t kNoFirstPlayer = 2;
    constexpr uint32_t kMostIntroTicks = 60 * 60;
    const auto& header = round.header;
    const auto between = [&](HeaderPlace place, uint8_t lowest, uint8_t highest) -> bool {
        return header[place] >= lowest && header[place] <= highest;
    };
    if (std::ranges::find(kKinds, header[kKind]) == kKinds.end() || !between(kStage, 1, kMostStage) ||
        !between(kRound, 0, kMostRounds - 1) || !between(kRoundsToWin, 1, kMostRoundsToWin) ||
        !between(kTimeSetting, 0, kMostTimeSetting) || !between(kDamageSetting, 0, kMostDamageSetting) ||
        (header[kFirstPlayer] & kPlayerBits) > kNoFirstPlayer || !between(kLastRound, 0, 1)) {
        return false;
    }
    const uint32_t intro = Reader(std::span(header).subspan(kIntroTicks)).Number();
    if (intro > kMostIntroTicks && intro != UINT32_MAX) { return false; }
    // Random numbers that start from only zeros stay zero.
    const auto random_state = std::span(header).subspan(kRandomState, kFighters - kRandomState);
    if (std::ranges::all_of(random_state, [](uint8_t byte) -> bool { return byte == 0; })) { return false; }
    return FighterMakesSense(round, 0) && FighterMakesSense(round, 1);
}

auto UnpackRound(Reader& reader, uint32_t& room) -> std::optional<ReplayRound> {
    ReplayRound round;
    std::ranges::copy(reader.Bytes(round.header.size()), round.header.begin());
    if (!reader.good() || !HeaderMakesSense(round)) { return std::nullopt; }
    for (auto& values : round.unset) {
        for (uint32_t& value : values) { value = reader.Number(); }
    }
    for (std::vector<ReplayInput>& inputs : round.inputs) {
        if (!UnpackInputs(reader, inputs, room)) { return std::nullopt; }
    }
    const uint32_t checks = reader.Count(kMostInputs);
    for (uint32_t i = 0; i < checks && reader.good(); ++i) {
        const uint32_t input = reader.Number();
        if (!round.checks.empty() && input <= round.checks.back().input) { return std::nullopt; }
        round.checks.push_back({.input = input, .hash = reader.Number()});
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
        if (letter < ' ' || letter > '~') { return std::nullopt; }  // it goes into the log
        replay.version.push_back(static_cast<char>(letter));
    }
    replay.online = reader.Number() != 0;
    const uint32_t rounds = reader.Count(kMostRounds);
    uint32_t room = kMostInputs;
    for (uint32_t i = 0; i < rounds; ++i) {
        std::optional<ReplayRound> round = UnpackRound(reader, room);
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
