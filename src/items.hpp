// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bettermule {

class GameTables;

struct ItemStat {
    unsigned id;
    unsigned layer;
    std::int64_t value;
    unsigned group; // 0 is the main list, 1–5 are set bonuses, 6 is the runeword.
};

struct ItemRecord {
    std::string code;
    unsigned mode;
    unsigned bodySlot;
    unsigned page;
    unsigned x;
    unsigned y;
    bool compact;
    unsigned quality;
    unsigned level;
    std::optional<unsigned> graphicVariant;
    std::optional<unsigned> namedItemId;
    std::optional<unsigned> stackSize;
    std::size_t stackFlagBit; // Relative to the record, including an unset v105 stack flag.
    std::optional<unsigned> quantity;
    std::optional<std::int64_t> defense;
    std::optional<std::int64_t> durability;
    std::optional<std::int64_t> maxDurability;
    std::optional<unsigned> sockets;
    std::vector<ItemStat> stats;
    std::vector<ItemRecord> socketedItems;
    std::size_t offset;
    std::size_t size;
};

struct ItemProperty {
    std::string key;
    std::int64_t value;
};

std::int64_t displayedStatValue(const ItemStat& stat, const GameTables& tables);
std::string statKey(unsigned id, const GameTables& tables);
std::int64_t parsePropertyBound(std::string_view text);
std::vector<ItemProperty> itemProperties(const ItemRecord& item, const GameTables& tables);
// Return the highest individual roll within the inclusive bounds for a lowercase key.
std::optional<std::int64_t> matchingProperty(std::span<const ItemProperty> properties, std::string_view key,
                                             std::optional<std::int64_t> minimum,
                                             std::optional<std::int64_t> maximum);

struct ItemList {
    unsigned declaredCount = 0;
    std::vector<ItemRecord> items;
    std::string_view stoppedAt;
    // Offsets are relative to the span passed to the reader.
    std::size_t countOffset = 0;
    std::size_t endOffset = 0;
};

struct CharacterOtherItems {
    std::vector<ItemList> corpses;
    std::optional<ItemList> mercenary;
};

using SaveBytes = std::span<const std::uint8_t>;

ItemList readCharacterItems(SaveBytes bytes, unsigned version, const GameTables* tables = nullptr);
CharacterOtherItems readCharacterOtherItems(SaveBytes bytes, unsigned version, const ItemList& character,
                                           const GameTables* tables = nullptr);
ItemList readStashItems(SaveBytes bytes, unsigned version, const GameTables* tables = nullptr);
ItemList readGoMuleItems(SaveBytes bytes, unsigned era, const GameTables& tables);
ItemRecord readArchivedItem(SaveBytes bytes, const GameTables* tables, unsigned version = 105);
bool canPlaceArchiveItem(const ItemRecord& item);

} // namespace bettermule
