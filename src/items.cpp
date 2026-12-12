// SPDX-License-Identifier: GPL-3.0-or-later

#include "items.hpp"
#include "game_tables.hpp"
#include "save_format.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <stdexcept>
#include <utility>

namespace bettermule {
namespace {

constexpr unsigned itemListMagic = 0x4d4a; // JM
constexpr unsigned compactFlag = 1u << 21;
constexpr unsigned earFlag = 1u << 16;
constexpr unsigned socketedFlag = 1u << 11;
constexpr unsigned personalizedFlag = 1u << 24;
constexpr unsigned gambleFlag = 1u << 25;
constexpr unsigned runewordFlag = 1u << 26;
constexpr unsigned chronicleFlag = 1u << 28;
constexpr unsigned shortChronicleFlag = 1u << 29;
constexpr unsigned armorClassStat = 31;
constexpr unsigned durabilityStat = 72;
constexpr unsigned maxDurabilityStat = 73;
constexpr unsigned socketsStat = 194;
constexpr unsigned questDifficultyStat = 356;
constexpr std::array playerStatWidths{10u, 10u, 10u, 10u, 10u, 8u, 21u, 21u,
                                      21u, 21u, 21u, 21u, 7u, 32u, 25u, 25u};
constexpr unsigned playerLevelStat = 12;
constexpr unsigned playerGoldStat = 14;
constexpr unsigned stashGoldStat = 15;
constexpr unsigned playerStatsEnd = 511;
constexpr std::size_t modernPlayerStats = 833;

class BitReader {
public:
    explicit BitReader(SaveBytes data, std::size_t start = 0)
        : data_(data), position_(start * 8) {}

    unsigned read(unsigned count)
    {
        if (count > 32 || count > data_.size() * 8 - position_) {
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
    std::size_t bitPosition() const { return position_; }
    std::size_t bytePosition() const { return position_ / 8; }

private:
    SaveBytes data_;
    std::size_t position_ = 0;
};

template<typename Handler>
void readPlayerStats(BitReader& reader, Handler entry)
{
    if (reader.read(16) != 0x6667) throw std::runtime_error("Missing player stats marker");
    for (auto id = reader.read(9); id != playerStatsEnd; id = reader.read(9)) {
        if (id >= playerStatWidths.size()) throw std::runtime_error("Unsupported player stat ID");
        entry(id, reader.read(playerStatWidths[id]));
    }
    reader.align();
}

struct PlayerStats {
    std::array<std::optional<unsigned>, playerStatWidths.size()> values;
    std::vector<unsigned> order;
    std::size_t end;
};

PlayerStats readGoldStats(SaveBytes bytes)
{
    offlineCharacterProfile(bytes);
    if (bytes.size() < modernPlayerStats) throw std::runtime_error("Truncated character before player stats");
    BitReader reader(bytes, modernPlayerStats);
    PlayerStats stats{};
    readPlayerStats(reader, [&](unsigned id, unsigned value) {
        if (stats.values[id]) throw std::runtime_error("Repeated player stat ID");
        stats.values[id] = value;
        stats.order.push_back(id);
    });
    stats.end = reader.bytePosition();
    if (reader.read(16) != 0x6669) throw std::runtime_error("Missing player skills marker");
    return stats;
}

void appendBits(SaveBuffer& bytes, std::size_t& bit, unsigned count, unsigned value)
{
    for (unsigned index = 0; index < count; ++index, ++bit) {
        if (bit % 8 == 0) bytes.push_back(0);
        bytes.back() |= static_cast<std::uint8_t>(((value >> index) & 1u) << (bit % 8));
    }
}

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

struct UnsupportedRecord {
    std::string_view reason;
};

const StatLayout& statLayout(const GameTables& tables, unsigned id)
{
    if (const auto* layout = tables.stat(id)) {
        return *layout;
    }
    throw UnsupportedRecord{"unknown_item_stat"};
}

std::int64_t readBaseStat(BitReader& reader, const GameTables& tables, unsigned id)
{
    const auto& layout = statLayout(tables, id);
    return std::int64_t{reader.read(layout.valueBits)} - layout.bias;
}

void readStatList(BitReader& reader, ItemRecord& item, const GameTables& tables, unsigned group)
{
    for (auto id = reader.read(9); id != 511; id = reader.read(9)) {
        const auto& layout = statLayout(tables, id);
        const auto layer = reader.read(layout.parameterBits);
        const auto raw = std::int64_t{reader.read(layout.valueBits)} - layout.bias;
        item.stats.push_back({id, layer, raw * (std::int64_t{1} << layout.shift), group});

        unsigned extraValues = 0;
        switch (id) {
        case 17: // Enhanced damage.
        case 48: // Fire damage.
        case 50: // Lightning damage.
        case 52: // Magic damage.
            extraValues = 1;
            break;
        case 54: // Cold damage and duration.
        case 57: // Poison damage and duration.
            extraValues = 2;
            break;
        }
        for (auto pair = id + 1; pair <= id + extraValues; ++pair) {
            const auto& paired = statLayout(tables, pair);
            const auto value = std::int64_t{reader.read(paired.valueBits)} - paired.bias;
            item.stats.push_back({pair, 0, value * (std::int64_t{1} << paired.shift), group});
        }
    }
}

void readQualityFields(BitReader& reader, ItemRecord& item, NormalQualityFields normal)
{
    switch (item.quality) {
    case 1: // Inferior.
    case 3: // Superior.
        reader.read(3);
        break;
    case 2: // Normal.
        switch (normal) {
        case NormalQualityFields::charm: reader.read(12); break;
        case NormalQualityFields::bodyPart: reader.read(10); break;
        case NormalQualityFields::scrollOrBook: reader.read(5); break;
        case NormalQualityFields::none: break;
        }
        break;
    case 4: // Magic prefix and suffix.
        reader.read(22);
        break;
    case 5: // Set.
    case 7: // Unique.
        item.namedItemId = reader.read(12);
        break;
    case 6: // Rare.
    case 8: // Crafted.
        reader.read(16);
        for (int affix = 0; affix < 6; ++affix) {
            if (reader.read(1) != 0) {
                reader.read(11);
            }
        }
        break;
    case 9: // Tempered.
        reader.read(16);
        break;
    default:
        throw UnsupportedRecord{"unknown_item_quality"};
    }
}

void readRealmFields(BitReader& reader, bool hasTables)
{
    if (reader.read(1) == 0) {
        return;
    }
    if (!hasTables) {
        throw UnsupportedRecord{"realm_data"};
    }
    for (int word = 0; word < 4; ++word) {
        reader.read(32);
    }
}

void readGoldFields(BitReader& reader)
{
    const auto amountBits = reader.read(1) != 0 ? 32u : 12u;
    reader.read(amountBits);
    reader.read(1); // Player gold flag.
}

void skipName(BitReader& reader)
{
    for (unsigned length = 0; length < 256; ++length) {
        if (reader.read(8) == 0) {
            return;
        }
    }
    throw std::runtime_error("Unterminated item name");
}

void skipEar(BitReader& reader)
{
    reader.read(10); // Owner class and level.
    skipName(reader);
}

void readPosition(BitReader& reader, ItemRecord& item, bool hasTables)
{
    item.mode = reader.read(3);
    if (item.mode == 7) {
        throw UnsupportedRecord{"unsupported_position"};
    }
    if (item.mode == 3 || item.mode == 5) {
        if (!hasTables) {
            throw UnsupportedRecord{"unsupported_position"};
        }
        item.x = reader.read(16);
        item.y = reader.read(16);
        return;
    }
    item.bodySlot = reader.read(4);
    item.x = reader.read(4);
    item.y = reader.read(4);
    item.page = reader.read(3);
}

std::string readCode(BitReader& reader)
{
    std::string code;
    for (int character = 0; character < 4; ++character) {
        code += readCodeCharacter(reader);
    }
    while (!code.empty() && code.back() == ' ') {
        code.pop_back();
    }
    return code;
}

void readStackField(BitReader& reader, ItemRecord& item, unsigned version)
{
    if (version < 104) return;
    const auto flag = reader.bitPosition();
    if (reader.read(1) != 0) {
        item.stackFlagBit = flag - item.offset * 8;
        item.stackSize = reader.read(8);
    }
}

void readCompactFields(BitReader& reader, ItemRecord& item, unsigned flags,
                       unsigned version, const GameTables* tables)
{
    item.quality = 2;
    item.level = 1;
    const bool ear = (flags & earFlag) != 0;
    if (ear) {
        item.code = "ear";
        skipEar(reader);
    } else {
        item.code = readCode(reader);
    }
    if (tables) {
        const auto layout = tables->item(item.code);
        if (!layout) {
            throw UnsupportedRecord{"unknown_item_code"};
        }
        if (layout->kind == ItemKind::gold && !ear) {
            readGoldFields(reader);
        }
        if (layout->questDifficulty) {
            readBaseStat(reader, *tables, questDifficultyStat);
        }
    } else if (!hasKnownCompactLayout(item.code)) {
        throw UnsupportedRecord{"unsupported_compact_code"};
    }
    readRealmFields(reader, tables != nullptr);
    readStackField(reader, item, version);
}

void skipChronicle(BitReader& reader, unsigned flags)
{
    if ((flags & chronicleFlag) == 0) {
        return;
    }
    reader.read(16);
    unsigned count = 1;
    if ((flags & shortChronicleFlag) == 0) {
        reader.read(32);
        count = reader.read(4);
        if (count > 8) {
            throw std::runtime_error("Invalid Chronicle recipient count");
        }
    }
    for (unsigned index = 0; index < count; ++index) {
        reader.read(32);
        reader.read(32);
    }
}

unsigned readExtendedFields(BitReader& reader, ItemRecord& item, unsigned flags,
                            unsigned version, const GameTables& tables)
{
    item.code = readCode(reader);
    if ((flags & gambleFlag) != 0) {
        item.quality = 1;
        item.level = 1;
        return 0;
    }
    const auto layout = tables.item(item.code);
    if (!layout) {
        throw UnsupportedRecord{"unknown_item_code"};
    }
    const auto children = reader.read(3);
    reader.read(32); // Item seed.
    item.level = std::max(1u, reader.read(7));
    item.quality = reader.read(4);
    if (reader.read(1) != 0) {
        item.graphicVariant = reader.read(3);
    }
    if (reader.read(1) != 0) {
        reader.read(11); // Auto affix ID.
    }
    readQualityFields(reader, item, layout->normalQuality);
    const bool runeword = (flags & runewordFlag) != 0;
    if (runeword) {
        reader.read(16);
    }
    if ((flags & earFlag) != 0) {
        skipEar(reader);
    } else if ((flags & personalizedFlag) != 0) {
        skipName(reader);
    }
    readRealmFields(reader, true);

    if (layout->kind == ItemKind::armor) {
        item.defense = readBaseStat(reader, tables, armorClassStat);
    }
    if (layout->kind == ItemKind::armor || layout->kind == ItemKind::weapon) {
        item.maxDurability = readBaseStat(reader, tables, maxDurabilityStat);
        if (*item.maxDurability > 0) {
            item.durability = readBaseStat(reader, tables, durabilityStat);
        }
    } else if (layout->kind == ItemKind::gold) {
        readGoldFields(reader);
    }
    if ((version >= 105 && reader.read(1) != 0) || (version == 99 && layout->stackable)) {
        item.quantity = reader.read(9);
    }
    if ((flags & socketedFlag) != 0) {
        const auto sockets = reader.read(statLayout(tables, socketsStat).valueBits);
        if (sockets < children) {
            throw std::runtime_error("Item has more socketed records than sockets");
        }
        item.sockets = sockets;
    }
    const auto setMask = item.quality == 5 ? reader.read(5) : 0u;
    readStatList(reader, item, tables, 0);
    for (unsigned index = 0; index < 5; ++index) {
        if ((setMask & (1u << index)) != 0) {
            readStatList(reader, item, tables, index + 1);
        }
    }
    if (runeword) {
        readStatList(reader, item, tables, 6);
    }
    if (version >= 105) {
        skipChronicle(reader, flags);
        readStackField(reader, item, version);
    }
    return children;
}

ItemRecord readRecord(BitReader& reader, unsigned version, const GameTables* tables, unsigned depth)
{
    if (depth > 8) {
        throw std::runtime_error("Socket nesting exceeds the supported depth");
    }
    ItemRecord item{};
    item.offset = reader.bytePosition();
    const auto flags = reader.read(32);
    item.compact = (flags & compactFlag) != 0;
    if (!tables) {
        if (!item.compact) {
            throw UnsupportedRecord{"extended_item"};
        }
        if ((flags & (earFlag | socketedFlag)) != 0) {
            throw UnsupportedRecord{"unsupported_compact_flags"};
        }
    }
    reader.read(3); // Item-format version field.
    readPosition(reader, item, tables != nullptr);
    unsigned children = 0;
    if (item.compact) {
        readCompactFields(reader, item, flags, version, tables);
    } else {
        children = readExtendedFields(reader, item, flags, version, *tables);
    }
    reader.align();
    for (unsigned index = 0; index < children; ++index) {
        item.socketedItems.push_back(readRecord(reader, version, tables, depth + 1));
    }
    item.size = reader.bytePosition() - item.offset;
    return item;
}

void readRecords(BitReader& reader, ItemList& result, unsigned version, const GameTables* tables)
{
    for (unsigned index = 0; index < result.declaredCount; ++index) {
        try {
            result.items.push_back(readRecord(reader, version, tables, 0));
        } catch (const UnsupportedRecord& error) {
            result.stoppedAt = error.reason;
            break;
        }
    }
    result.endOffset = reader.bytePosition();
}

ItemList readItemList(BitReader& reader, unsigned version, const GameTables* tables)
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
    readRecords(reader, result, version, version == 104 ? nullptr : tables);
    return result;
}

} // namespace

std::int64_t displayedStatValue(const ItemStat& stat, const GameTables& tables)
{
    const auto* layout = tables.stat(stat.id);
    return layout ? stat.value / (std::int64_t{1} << layout->shift) : stat.value;
}

std::string statKey(unsigned id, const GameTables& tables)
{
    const auto* layout = tables.stat(id);
    auto key = layout ? layout->name : "stat_" + std::to_string(id);
    for (auto& ch : key) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return key;
}

std::int64_t parsePropertyBound(std::string_view text)
{
    if (text.starts_with('+') && text.size() > 1 && text[1] >= '0' && text[1] <= '9') text.remove_prefix(1);
    std::int64_t value = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
        throw std::runtime_error("Property bounds must be signed integers");
    }
    return value;
}

std::vector<ItemProperty> itemProperties(const ItemRecord& item, const GameTables& tables)
{
    std::vector<ItemProperty> properties;
    properties.reserve(item.stats.size() + 1 + item.defense.has_value() + item.quantity.has_value() +
                       (item.sockets ? 3 : 0));
    if (item.level) properties.push_back({"item_level", item.level});
    if (item.defense) properties.push_back({"defense", *item.defense});
    if (item.quantity) properties.push_back({"quantity", *item.quantity});
    const auto occupied = static_cast<std::int64_t>(item.socketedItems.size());
    if (item.sockets) {
        properties.push_back({"sockets", *item.sockets});
        properties.push_back({"empty_sockets", *item.sockets - occupied});
    }
    if (item.sockets || occupied) properties.push_back({"occupied_sockets", occupied});
    // Set bonuses depend on other equipment. Socket contents have their own stat lists.
    for (const auto& stat : item.stats) {
        if (stat.group != 0 && stat.group != 6) continue;
        properties.push_back({statKey(stat.id, tables), displayedStatValue(stat, tables)});
    }
    return properties;
}

std::optional<std::int64_t> matchingProperty(std::span<const ItemProperty> properties, std::string_view key,
                                             std::optional<std::int64_t> minimum,
                                             std::optional<std::int64_t> maximum)
{
    std::optional<std::int64_t> best;
    for (const auto& property : properties) {
        if (property.key != key || (minimum && property.value < *minimum) ||
            (maximum && property.value > *maximum)) continue;
        if (!best || property.value > *best) best = property.value;
    }
    return best;
}

ItemList readCharacterItems(SaveBytes bytes, unsigned version, const GameTables* tables)
{
    if (version != 99 && version != 104 && version != 105) {
        return {.declaredCount = 0, .items = {}, .stoppedAt = "unsupported_save_version"};
    }
    // Fixed header, character, quests, waypoints, and dialog history.
    const std::size_t statsOffset = version >= 104 ? modernPlayerStats : 765;
    if (bytes.size() < statsOffset) {
        throw std::runtime_error("Truncated character before player stats");
    }
    BitReader reader(bytes, statsOffset);
    readPlayerStats(reader, [](unsigned, unsigned) {});
    if (reader.read(16) != 0x6669) { // if
        throw std::runtime_error("Missing player skills marker");
    }
    const auto skillCount = bytes[version >= 104 ? 26 : 42];
    for (unsigned index = 0; index < skillCount; ++index) {
        reader.read(8);
    }
    auto result = readItemList(reader, version, tables);
    if (result.stoppedAt.empty() && reader.read(16) != itemListMagic) {
        throw std::runtime_error("Missing corpse marker after character items");
    }
    return result;
}

CharacterOtherItems readCharacterOtherItems(SaveBytes bytes, unsigned version, const ItemList& character,
                                           const GameTables* tables)
{
    if (version != 99 && version != 105) {
        throw std::runtime_error("Corpse and mercenary inspection supports versions 99 and 105");
    }
    if (!character.stoppedAt.empty() || character.endOffset > bytes.size()) {
        throw std::runtime_error("Cannot locate corpse data after an incomplete character item list");
    }
    BitReader reader(bytes, character.endOffset);
    if (reader.read(16) != itemListMagic) throw std::runtime_error("Missing corpse marker");
    CharacterOtherItems result;
    const auto count = reader.read(16);
    for (unsigned index = 0; index < count; ++index) {
        // The fixed corpse record precedes its own JM item list.
        for (int field = 0; field < 3; ++field) reader.read(32);
        result.corpses.push_back(readItemList(reader, version, tables));
        if (!result.corpses.back().stoppedAt.empty()) return result;
    }
    if (reader.atEnd() || reader.read(16) != 0x666a) return result; // jf
    const auto gearOffset = reader.bytePosition();
    const auto marker = reader.read(16);
    if (marker == 0x666b) return result; // kf follows immediately when no mercenary is hired.
    if (marker != itemListMagic) throw std::runtime_error("Missing mercenary item-list marker");
    BitReader gearReader(bytes, gearOffset);
    result.mercenary = readItemList(gearReader, version, tables);
    return result;
}

CharacterGold readCharacterGold(SaveBytes bytes)
{
    const auto stats = readGoldStats(bytes);
    const auto level = stats.values[playerLevelStat].value_or(0);
    if (level < 1 || level > 99) throw std::runtime_error("Character level must be between 1 and 99");
    return {stats.values[playerGoldStat].value_or(0), stats.values[stashGoldStat].value_or(0), level * 10'000};
}

SaveBuffer replaceCharacterGold(SaveBytes bytes, CharacterGoldSlot slot, std::uint32_t gold)
{
    auto stats = readGoldStats(bytes);
    const auto id = slot == CharacterGoldSlot::wallet ? playerGoldStat : stashGoldStat;
    if (gold >= (1u << playerStatWidths[id])) throw std::runtime_error("Character gold exceeds the save field size");
    if (!stats.values[id]) {
        const auto position = std::ranges::find_if(stats.order, [id](unsigned field) { return field > id; });
        stats.order.insert(position, id);
    }
    stats.values[id] = gold;
    SaveBuffer edited(bytes.begin(), bytes.begin() + modernPlayerStats + 2);
    auto bit = edited.size() * 8;
    for (const auto field : stats.order) {
        appendBits(edited, bit, 9, field);
        appendBits(edited, bit, playerStatWidths[field], *stats.values[field]);
    }
    appendBits(edited, bit, 9, playerStatsEnd);
    edited.insert(edited.end(), bytes.begin() + stats.end, bytes.end());
    updateCharacterHeader(edited);
    return edited;
}

ItemList readStashItems(SaveBytes bytes, unsigned version, const GameTables* tables)
{
    BitReader reader(bytes);
    auto result = readItemList(reader, version, tables);
    if (result.stoppedAt.empty() && !reader.atEnd()) {
        throw std::runtime_error("Unexpected bytes after stash item list");
    }
    return result;
}

ItemRecord readArchivedItem(SaveBytes bytes, const GameTables* tables)
{
    BitReader reader(bytes);
    try {
        auto item = readRecord(reader, 105, tables, 0);
        if (!reader.atEnd()) {
            throw std::runtime_error("Unexpected bytes after archived item");
        }
        return item;
    } catch (const UnsupportedRecord& error) {
        throw std::runtime_error("Archived item is unsupported (" + std::string{error.reason} + ")");
    }
}

bool canPlaceArchiveItem(const ItemRecord& item)
{
    const bool stored = item.mode == 0 && (item.page == 1 || item.page == 4 || item.page == 5);
    const bool equippedOrBelt = (item.mode == 1 || item.mode == 2) && item.page == 0;
    return (stored || equippedOrBelt) && item.stackSize.value_or(0) == 0;
}

ItemList readGoMuleItems(SaveBytes bytes, unsigned era, const GameTables& tables)
{
    constexpr std::size_t headerSize = 13;
    constexpr std::size_t checksumOffset = 9;
    if (bytes.size() < 7 || bytes[0] != 'D' || bytes[1] != '2' || bytes[2] != 'X') {
        throw std::runtime_error("Invalid GoMule D2X header");
    }
    const auto version = readLittleEndian(bytes.subspan(5, 2));
    if (version != 105) {
        throw std::runtime_error("GoMule import requires D2R 3.x D2X version 105");
    }
    if (bytes.size() < headerSize) {
        throw std::runtime_error("Truncated GoMule D2X header");
    }
    if (saveChecksum(bytes, checksumOffset) != readLittleEndian(bytes.subspan(checksumOffset, 4))) {
        throw std::runtime_error("GoMule D2X checksum mismatch");
    }
    if (readLittleEndian(bytes.subspan(7, 2)) != era) {
        throw std::runtime_error("GoMule stash era does not match the selected profile");
    }
    ItemList result;
    result.countOffset = 3;
    result.declaredCount = readLittleEndian(bytes.subspan(3, 2));
    BitReader reader(bytes, headerSize);
    readRecords(reader, result, version, &tables);
    if (!result.stoppedAt.empty()) {
        throw std::runtime_error("Unsupported GoMule item (" + std::string{result.stoppedAt} + ")");
    }
    if (!reader.atEnd()) {
        throw std::runtime_error("Unexpected bytes after GoMule item list");
    }
    return result;
}

} // namespace bettermule
