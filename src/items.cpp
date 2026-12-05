// SPDX-License-Identifier: GPL-3.0-or-later

#include "items.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace bettermule {
namespace {

constexpr unsigned itemListMagic = 0x4d4a; // JM
constexpr unsigned compactFlag = 1u << 21;
constexpr unsigned earFlag = 1u << 16;
constexpr unsigned socketedFlag = 1u << 11;

class BitReader {
public:
    explicit BitReader(SaveBytes data, std::size_t start = 0)
        : data_(data), position_(start * 8) {}

    unsigned read(unsigned count)
    {
        if (count > data_.size() * 8 - position_) {
            throw std::runtime_error("Truncated bit field in save");
        }
        unsigned value = 0;
        for (unsigned index = 0; index < count; ++index, ++position_) {
            const auto bit = (data_[position_ / 8] >> (position_ % 8)) & 1u;
            value |= bit << index;
        }
        return value;
    }

    void align() { position_ = (position_ + 7) & ~std::size_t{7}; }
    bool atEnd() const { return position_ == data_.size() * 8; }
    std::size_t bytePosition() const { return position_ / 8; }

private:
    SaveBytes data_;
    std::size_t position_ = 0;
};

// D2R's on-disk prefix codes, verified against D2SSharp/HuffmanEncoding.cs.
constexpr std::array codewords{
    "11111011", "1111100", "001100", "1101101", "11111010",
    "00010110", "1101111", "01111", "000100", "01110",
    "11110", "0101", "01000", "110001", "110000", "010011",
    "11010", "00011", "1111110", "000101110", "010010", "11101",
    "01101", "001101", "1111111", "11001", "11011001", "11100",
    "0010", "01100", "00001", "1101110", "00000", "00111",
    "0001010", "11011000", "10",
};
constexpr std::string_view alphabet = "0123456789abcdefghijklmnopqrstuvwxyz ";
static_assert(codewords.size() == alphabet.size());

constexpr auto symbols = [] {
    std::array<char, 1024> table{};
    for (std::size_t index = 0; index < codewords.size(); ++index) {
        unsigned node = 1;
        for (const char bit : std::string_view{codewords[index]}) {
            node = node * 2 + static_cast<unsigned>(bit - '0');
        }
        table[node] = alphabet[index];
    }
    return table;
}();

char readCodeCharacter(BitReader& reader)
{
    for (unsigned node = 1; node < symbols.size() / 2;) {
        node = node * 2 + reader.read(1);
        if (symbols[node] != '\0') {
            return symbols[node];
        }
    }
    throw std::runtime_error("Invalid D2R item code");
}

bool hasKnownCompactLayout(std::string_view code)
{
    if (code.size() != 3) {
        return false;
    }
    if (code[0] == 'r' && code.substr(1) >= "01" && code.substr(1) <= "33" &&
        code[2] >= '0' && code[2] <= '9') {
        return true;
    }
    constexpr std::array<std::string_view, 49> codes{
        "hp1", "hp2", "hp3", "hp4", "hp5", "mp1", "mp2", "mp3", "mp4", "mp5",
        "rvs", "rvl", "tsc", "isc",
        "gcv", "gfv", "gsv", "gzv", "gpv", "gcy", "gfy", "gsy", "gly", "gpy",
        "gcb", "gfb", "gsb", "glb", "gpb", "gcg", "gfg", "gsg", "glg", "gpg",
        "gcr", "gfr", "gsr", "glr", "gpr", "gcw", "gfw", "gsw", "glw", "gpw",
        "skc", "skf", "sku", "skl", "skz",
    };
    return std::ranges::find(codes, code) != codes.end();
}

ItemList readItemList(BitReader& reader, unsigned version)
{
    if (reader.read(16) != itemListMagic) {
        throw std::runtime_error("Missing JM item-list marker");
    }
    ItemList result;
    result.countOffset = reader.bytePosition();
    result.declaredCount = reader.read(16);
    if (version != 99 && version != 104 && version != 105) {
        result.stoppedAt = "unsupported_save_version";
        return result;
    }

    for (unsigned index = 0; index < result.declaredCount; ++index) {
        const auto recordOffset = reader.bytePosition();
        const auto flags = reader.read(32);
        if ((flags & compactFlag) == 0) {
            result.stoppedAt = "extended_item";
            break;
        }
        if ((flags & (earFlag | socketedFlag)) != 0) {
            result.stoppedAt = "unsupported_compact_flags";
            break;
        }

        reader.read(3); // Item-format version field.
        CompactItem item{};
        item.mode = reader.read(3);
        if (item.mode == 3 || item.mode == 5 || item.mode == 7) {
            result.stoppedAt = "unsupported_position";
            break;
        }
        reader.read(4); // Body slot.
        item.x = reader.read(4);
        item.y = reader.read(4);
        item.page = reader.read(3);
        for (int character = 0; character < 4; ++character) {
            item.code += readCodeCharacter(reader);
        }
        while (!item.code.empty() && item.code.back() == ' ') {
            item.code.pop_back();
        }
        if (!hasKnownCompactLayout(item.code)) {
            result.stoppedAt = "unsupported_compact_code";
            break;
        }

        if (reader.read(1) != 0) {
            result.stoppedAt = "realm_data";
            break;
        }
        if (version >= 104 && reader.read(1) != 0) {
            item.stackSize = reader.read(8);
        }
        reader.align();
        item.offset = recordOffset;
        item.size = reader.bytePosition() - recordOffset;
        result.compactItems.push_back(std::move(item));
    }
    result.endOffset = reader.bytePosition();
    return result;
}

} // namespace

ItemList readCharacterItems(SaveBytes bytes, unsigned version)
{
    if (version != 99 && version != 104 && version != 105) {
        return {.declaredCount = 0, .compactItems = {}, .stoppedAt = "unsupported_save_version"};
    }
    // Fixed header, character, quests, waypoints, and dialog history.
    const std::size_t statsOffset = version >= 104 ? 833 : 765;
    if (bytes.size() < statsOffset) {
        throw std::runtime_error("Truncated character before player stats");
    }
    BitReader reader(bytes, statsOffset);
    if (reader.read(16) != 0x6667) { // gf
        throw std::runtime_error("Missing player stats marker");
    }
    constexpr std::array statWidths{10u, 10u, 10u, 10u, 10u, 8u, 21u, 21u,
                                    21u, 21u, 21u, 21u, 7u, 32u, 25u, 25u};
    for (auto id = reader.read(9); id != 511; id = reader.read(9)) {
        if (id >= statWidths.size()) {
            throw std::runtime_error("Unsupported player stat ID");
        }
        reader.read(statWidths[id]);
    }
    reader.align();
    if (reader.read(16) != 0x6669) { // if
        throw std::runtime_error("Missing player skills marker");
    }
    const auto skillCount = bytes[version >= 104 ? 26 : 42];
    for (unsigned index = 0; index < skillCount; ++index) {
        reader.read(8);
    }
    auto result = readItemList(reader, version);
    if (result.stoppedAt.empty() && reader.read(16) != itemListMagic) {
        throw std::runtime_error("Missing corpse marker after character items");
    }
    return result;
}

ItemList readStashItems(SaveBytes bytes, unsigned version)
{
    BitReader reader(bytes);
    auto result = readItemList(reader, version);
    if (result.stoppedAt.empty() && !reader.atEnd()) {
        throw std::runtime_error("Unexpected bytes after stash item list");
    }
    return result;
}

} // namespace bettermule
