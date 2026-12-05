// SPDX-License-Identifier: GPL-3.0-or-later

#include "transfer.hpp"

#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

namespace bettermule {
namespace {

constexpr unsigned transferVersion = 105;
constexpr unsigned inventoryPage = 1;
constexpr unsigned stashPage = 5;
constexpr unsigned storedMode = 0;
constexpr unsigned gridWidth = 10;

struct Cell {
    unsigned x;
    unsigned y;
};

std::optional<Cell> findFreeCell(const ItemList& list, unsigned page, unsigned height)
{
    // Every item in the supported compact list occupies one cell.
    std::array<bool, gridWidth * 10> occupied{};
    for (const auto& item : list.compactItems) {
        if (item.page != page && page == inventoryPage) {
            continue;
        }
        if (item.mode != storedMode || item.page != page || item.x >= gridWidth ||
            item.y >= height || item.stackSize.value_or(0) != 0) {
            throw std::runtime_error("Unsupported item placement in transfer grid");
        }
        const auto index = item.y * gridWidth + item.x;
        if (occupied[index]) {
            throw std::runtime_error("Overlapping items in transfer grid");
        }
        occupied[index] = true;
    }

    for (unsigned index = 0; index < height * gridWidth; ++index) {
        if (!occupied[index]) {
            return Cell{index % gridWidth, index / gridWidth};
        }
    }
    return std::nullopt;
}

void requireComplete(const ItemList& list, std::string_view name)
{
    if (!list.stoppedAt.empty()) {
        throw std::runtime_error(std::string{name} + ": item list is incomplete (" +
                                 std::string{list.stoppedAt} + ")");
    }
}

void placeItem(SaveBuffer& item, unsigned page, Cell cell)
{
    // Stored item coordinates start after flags, item version, mode and body slot.
    constexpr unsigned coordinateBit = 42;
    const unsigned position = cell.x | (cell.y << 4) | (page << 8);
    for (unsigned index = 0; index < 11; ++index) {
        const auto bit = coordinateBit + index;
        const auto mask = 1u << (bit % 8);
        auto& byte = item[bit / 8];
        byte = static_cast<std::uint8_t>((byte & ~mask) |
                                       (((position >> index) & 1u) << (bit % 8)));
    }
}

void removeItem(SaveBuffer& bytes, const ItemList& list, const CompactItem& item)
{
    bytes.erase(bytes.begin() + item.offset, bytes.begin() + item.offset + item.size);
    writeLittleEndian(std::span{bytes}.subspan(list.countOffset, 2), list.declaredCount - 1);
}

void appendItem(SaveBuffer& bytes, const ItemList& list, SaveBytes item)
{
    if (list.declaredCount == std::numeric_limits<std::uint16_t>::max()) {
        throw std::runtime_error("Destination item count is at the format limit");
    }
    bytes.insert(bytes.begin() + list.endOffset, item.begin(), item.end());
    writeLittleEndian(std::span{bytes}.subspan(list.countOffset, 2), list.declaredCount + 1);
}

} // namespace

std::string_view expectedStashName(SaveBytes character)
{
    if (validateCharacterHeader(character) != transferVersion || character.size() <= 248) {
        throw std::runtime_error("Transfer requires a v105 offline character");
    }
    const auto flags = readLittleEndian(character.subspan(20, 4));
    if ((flags & 0x02) != 0) {
        throw std::runtime_error("Realm characters are unsupported");
    }
    const bool hardcore = (flags & 0x04) != 0;
    switch (character[248]) {
    case 2:
        return hardcore ? "SharedStashHardCoreV2.d2i" : "SharedStashSoftCoreV2.d2i";
    case 3:
        return hardcore ? "ModernSharedStashHardCoreV2.d2i" : "ModernSharedStashSoftCoreV2.d2i";
    default:
        throw std::runtime_error("Transfer requires an Expansion or Warlock character");
    }
}

TransferResult transferCompactItem(SaveBytes character, SaveBytes stash,
                                   TransferDirection direction,
                                   std::size_t tabNumber, std::size_t itemNumber)
{
    if (validateCharacterHeader(character) != transferVersion) {
        throw std::runtime_error("Transfer requires a v105 character");
    }
    const auto tabs = readStashTabs(stash);
    if (tabNumber == 0 || tabNumber > tabs.size()) {
        throw std::runtime_error("Shared stash tab number is out of range");
    }
    const auto& tab = tabs[tabNumber - 1];
    if (tab.format != 2 || tab.version != transferVersion || tab.type != 0 || tab.withdrawOnly) {
        throw std::runtime_error("Select a writable normal tab in a format-2 v105 shared stash");
    }

    const auto tabBody = stash.subspan(tab.offset + stashHeaderSize, tab.size - stashHeaderSize);
    const auto characterItems = readCharacterItems(character, transferVersion);
    const auto stashItems = readStashItems(tabBody, transferVersion);
    requireComplete(characterItems, "Character");
    requireComplete(stashItems, "Shared stash tab");

    const auto inventoryCell = findFreeCell(characterItems, inventoryPage, 4);
    const auto stashCell = findFreeCell(stashItems, stashPage, 10);
    const bool toStash = direction == TransferDirection::toStash;
    const auto& source = toStash ? characterItems : stashItems;
    if (itemNumber == 0 || itemNumber > source.compactItems.size()) {
        throw std::runtime_error("Source item number is out of range");
    }
    const auto& item = source.compactItems[itemNumber - 1];
    if (item.mode != storedMode || item.page != (toStash ? inventoryPage : stashPage) ||
        item.stackSize.value_or(0) != 0) {
        throw std::runtime_error("Select a single stored item in the source grid");
    }
    const auto cell = toStash ? stashCell : inventoryCell;
    if (!cell) {
        throw std::runtime_error("Destination grid is full");
    }

    const auto record = (toStash ? character : tabBody).subspan(item.offset, item.size);
    SaveBuffer moved(record.begin(), record.end());
    placeItem(moved, toStash ? stashPage : inventoryPage, *cell);
    SaveBuffer newCharacter(character.begin(), character.end());
    SaveBuffer newTabBody(tabBody.begin(), tabBody.end());
    if (toStash) {
        removeItem(newCharacter, characterItems, item);
        appendItem(newTabBody, stashItems, moved);
    } else {
        removeItem(newTabBody, stashItems, item);
        appendItem(newCharacter, characterItems, moved);
    }
    updateCharacterHeader(newCharacter);

    const auto newTabSize = stashHeaderSize + newTabBody.size();
    if (newTabSize > std::numeric_limits<std::uint16_t>::max()) {
        throw std::runtime_error("Shared stash tab size is at the format limit");
    }
    const auto prefix = stash.first(tab.offset + stashHeaderSize);
    const auto suffix = stash.subspan(tab.offset + tab.size);
    SaveBuffer newStash(prefix.begin(), prefix.end());
    newStash.insert(newStash.end(), newTabBody.begin(), newTabBody.end());
    newStash.insert(newStash.end(), suffix.begin(), suffix.end());
    writeLittleEndian(std::span{newStash}.subspan(tab.offset + 16, 2),
                      static_cast<std::uint32_t>(newTabSize));
    return {std::move(newCharacter), std::move(newStash), item.code};
}

} // namespace bettermule
