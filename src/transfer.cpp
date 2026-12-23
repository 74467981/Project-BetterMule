// SPDX-License-Identifier: GPL-3.0-or-later

#include "transfer.hpp"
#include "game_tables.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace bettermule {
namespace {

constexpr unsigned transferVersion = 105;
constexpr unsigned inventoryPage = 1;
constexpr unsigned cubePage = 4;
constexpr unsigned stashPage = 5;
constexpr unsigned storedMode = 0;
constexpr unsigned gridWidth = 10;
constexpr unsigned inventoryHeight = 4;
constexpr unsigned stashHeight = 10;

struct Cell {
    unsigned x;
    unsigned y;
};

ItemSize readSize(const ItemRecord& item, const GameTables* tables)
{
    if (!tables) {
        return {1, 1}; // The built-in compact-only reader recognizes one-cell items.
    }
    const auto layout = tables->item(item.code);
    if (!layout || layout->size.width == 0 || layout->size.width > gridWidth ||
        layout->size.height == 0 || layout->size.height > stashHeight) {
        throw std::runtime_error("Missing or invalid grid dimensions for " + item.code);
    }
    return layout->size;
}

class Grid {
public:
    Grid(const ItemList& list, unsigned page, unsigned height,
         bool shared, const GameTables* tables, unsigned width = gridWidth) : width_(width), height_(height)
    {
        for (const auto& item : list.items) {
            if (!shared && item.page != page) {
                continue;
            }
            if (item.mode != storedMode || item.page != page || item.stackSize.value_or(0) != 0) {
                throw std::runtime_error("Unsupported item placement in transfer grid");
            }
            const auto size = readSize(item, tables);
            const Cell cell{item.x, item.y};
            if (cell.x + size.width > width_ || cell.y + size.height > height_) {
                throw std::runtime_error("Item extends beyond its transfer grid: " + item.code);
            }
            const auto bits = mask(cell.x, size.width);
            for (auto y = cell.y; y < cell.y + size.height; ++y) {
                if ((rows_[y] & bits) != 0) {
                    throw std::runtime_error("Overlapping items in transfer grid");
                }
                rows_[y] |= bits;
            }
        }
    }

    std::optional<Cell> reserveFirstFit(ItemSize size)
    {
        for (unsigned y = 0; y + size.height <= height_; ++y) {
            const auto rows = std::span{rows_}.subspan(y, size.height);
            for (unsigned x = 0; x + size.width <= width_; ++x) {
                const auto bits = mask(x, size.width);
                if (std::ranges::none_of(rows, [bits](unsigned row) { return (row & bits) != 0; })) {
                    for (auto& row : rows) {
                        row |= bits;
                    }
                    return Cell{x, y};
                }
            }
        }
        return std::nullopt;
    }

    WithdrawalPreview preview() const { return {width_, height_, rows_, {}, {}}; }

private:
    static unsigned mask(unsigned x, unsigned width) { return ((1u << width) - 1) << x; }

    std::array<unsigned, stashHeight> rows_{};
    unsigned width_;
    unsigned height_;
};

void requireComplete(const ItemList& list, std::string_view name)
{
    if (!list.stoppedAt.empty()) {
        throw std::runtime_error(std::string{name} + ": item list is incomplete (" +
                                 std::string{list.stoppedAt} + ")");
    }
}

void writeBits(std::span<std::uint8_t> bytes, std::size_t start, unsigned length, unsigned value)
{
    for (unsigned index = 0; index < length; ++index) {
        const auto bit = start + index;
        const auto mask = 1u << (bit % 8);
        auto& byte = bytes[bit / 8];
        byte = static_cast<std::uint8_t>((byte & ~mask) |
                                       (((value >> index) & 1u) << (bit % 8)));
    }
}

void placeItem(SaveBuffer& item, unsigned page, Cell cell)
{
    // Stored item coordinates start after flags, item version, mode and body slot.
    constexpr unsigned coordinateBit = 42;
    writeBits(item, coordinateBit, 11, cell.x | (cell.y << 4) | (page << 8));
}

void clearEquipmentPosition(SaveBuffer& record)
{
    // Bits 35–41 hold the location mode and body slot before the grid coordinates.
    record[4] &= 0x07;
    record[5] &= 0xfc;
}

void removeItem(SaveBuffer& bytes, const ItemList& list, const ItemRecord& item)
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

std::string_view stashName(CharacterProfile profile)
{
    if (profile.era == 2) {
        return profile.hardcore ? "SharedStashHardCoreV2.d2i" : "SharedStashSoftCoreV2.d2i";
    }
    return profile.hardcore ? "ModernSharedStashHardCoreV2.d2i" : "ModernSharedStashSoftCoreV2.d2i";
}

StashTab selectedStashTab(SaveBytes stash, std::size_t tabNumber)
{
    const auto tabs = readStashTabs(stash);
    if (tabNumber == 0 || tabNumber > tabs.size()) {
        throw std::runtime_error("Shared stash tab number is out of range");
    }
    return tabs[tabNumber - 1];
}

void requireWritableNormalTab(const StashTab& tab, unsigned version)
{
    const unsigned format = version == 99 ? 1 : 2;
    if (tab.format != format || tab.version != version || tab.type != 0 || tab.withdrawOnly) {
        throw std::runtime_error("Select a writable normal tab matching the character or archive item format");
    }
}

SaveBuffer replaceStashContents(SaveBytes stash, StashTab tab, SaveBytes body)
{
    const auto newTabSize = stashHeaderSize + body.size();
    if (newTabSize > std::numeric_limits<std::uint16_t>::max()) {
        throw std::runtime_error("Shared stash tab size is at the format limit");
    }
    const auto prefix = stash.first(tab.offset + stashHeaderSize);
    const auto suffix = stash.subspan(tab.offset + tab.size);
    SaveBuffer result(prefix.begin(), prefix.end());
    result.insert(result.end(), body.begin(), body.end());
    result.insert(result.end(), suffix.begin(), suffix.end());
    writeLittleEndian(std::span{result}.subspan(tab.offset + 16, 2),
                      static_cast<std::uint32_t>(newTabSize));
    return result;
}

bool writableStackTab(const StashTab& tab)
{
    return tab.format == 2 && tab.version == transferVersion && tab.type == 1 && !tab.withdrawOnly;
}

SaveBuffer unpackStackUnit(SaveBytes body, const ItemRecord& item)
{
    const auto source = body.subspan(item.offset, item.size);
    // Compact v105 records end with an optional 8-bit stack count and byte padding.
    SaveBuffer moved(source.begin(), source.end() - 1);
    writeBits(moved, item.stackFlagBit, 8 - static_cast<unsigned>(item.stackFlagBit % 8), 0);
    clearEquipmentPosition(moved);
    return moved;
}

SaveBuffer reduceStack(SaveBytes body, const ItemList& list, const ItemRecord& item, unsigned quantity)
{
    SaveBuffer newBody(body.begin(), body.end());
    if (*item.stackSize == quantity) {
        removeItem(newBody, list, item);
    } else {
        writeBits(std::span{newBody}.subspan(item.offset, item.size), item.stackFlagBit + 1, 8,
                  *item.stackSize - quantity);
    }
    return newBody;
}

TransferResult takeStackItem(SaveBytes character, SaveBytes stash, const StashTab& tab,
                             const ItemList& characterItems, const ItemList& stashItems,
                             const ItemRecord& item, unsigned page, const GameTables* tables)
{
    if (!canExtractSharedStack(item, tables)) {
        throw std::runtime_error("Select a stacked rune or gem and supply the matching game tables");
    }
    Grid destination(characterItems, page, page == inventoryPage ? inventoryHeight : stashHeight, false, tables);
    const auto cell = destination.reserveFirstFit(readSize(item, tables));
    if (!cell) {
        throw std::runtime_error("Destination grid is full or has no contiguous space for this item");
    }

    const auto body = stashTabContents(stash, tab);
    auto moved = unpackStackUnit(body, item);
    placeItem(moved, page, *cell);
    SaveBuffer newCharacter(character.begin(), character.end());
    appendItem(newCharacter, characterItems, moved);
    updateCharacterHeader(newCharacter);

    return {std::move(newCharacter), replaceStashContents(stash, tab, reduceStack(body, stashItems, item, 1)),
            item.code};
}

} // namespace

CharacterProfile transferableCharacterProfile(SaveBytes character)
{
    if (validateCharacterHeader(character) == 99) {
        constexpr std::size_t legacyFlags = 36;
        if (character.size() <= legacyFlags || (character[legacyFlags] & 0x22) != 0x20) {
            throw std::runtime_error("Legacy shared stash transfers require an offline Expansion character");
        }
        return {2, (character[legacyFlags] & 0x04) != 0};
    }
    return offlineCharacterProfile(character);
}

std::string_view expectedStashName(SaveBytes character)
{
    return stashName(transferableCharacterProfile(character));
}

CharacterProfile sharedStashProfile(std::string_view filename)
{
    constexpr std::array profiles{CharacterProfile{2, false}, CharacterProfile{2, true},
                                  CharacterProfile{3, false}, CharacterProfile{3, true}};
    for (const auto profile : profiles) {
        if (std::ranges::equal(filename, stashName(profile), [](unsigned char a, unsigned char b) {
                return std::tolower(a) == std::tolower(b);
            })) {
            return profile;
        }
    }
    throw std::runtime_error("Use the original shared stash filename to identify era and hardcore mode");
}

TransferResult transferItem(SaveBytes character, SaveBytes stash,
                            TransferDirection direction, std::size_t tabNumber,
                            std::size_t itemNumber, const GameTables* tables)
{
    const auto version = validateCharacterHeader(character);
    if (version != 99 && version != transferVersion) {
        throw std::runtime_error("Transfer requires a v99 or v105 character");
    }
    const auto tab = selectedStashTab(stash, tabNumber);
    const bool toStash = direction == TransferDirection::toStash;
    const bool takeStack = !toStash && version == transferVersion && writableStackTab(tab);
    if (!takeStack) requireWritableNormalTab(tab, version);

    const auto tabBody = stashTabContents(stash, tab);
    const auto characterItems = readCharacterItems(character, version, tables);
    const auto stashItems = readStashItems(tabBody, version, tables);
    requireComplete(characterItems, "Character");
    requireComplete(stashItems, "Shared stash tab");

    const auto& source = toStash ? characterItems : stashItems;
    if (itemNumber == 0 || itemNumber > source.items.size()) {
        throw std::runtime_error("Source item number is out of range");
    }
    const auto& item = source.items[itemNumber - 1];
    if (takeStack) {
        return takeStackItem(character, stash, tab, characterItems, stashItems, item,
                             direction == TransferDirection::toPersonalStash ? stashPage : inventoryPage, tables);
    }
    const bool sourcePage = item.page == stashPage || (toStash && item.page == inventoryPage);
    if (item.mode != storedMode || !sourcePage || item.stackSize.value_or(0) != 0) {
        throw std::runtime_error("Select a single stored item in the source grid");
    }
    if (tables) {
        const auto layout = tables->item(item.code);
        if (!layout || layout->questItem || layout->kind == ItemKind::gold || item.code == "ear") {
            throw std::runtime_error("This item type is excluded from transfers: " + item.code);
        }
    }
    const auto characterPage = toStash ? item.page :
        (direction == TransferDirection::toPersonalStash ? stashPage : inventoryPage);
    const auto characterHeight = characterPage == inventoryPage ? inventoryHeight : stashHeight;
    Grid heroGrid(characterItems, characterPage, characterHeight, false, tables);
    Grid sharedGrid(stashItems, stashPage, stashHeight, true, tables);
    const auto size = readSize(item, tables);
    const auto cell = (toStash ? sharedGrid : heroGrid).reserveFirstFit(size);
    if (!cell) {
        throw std::runtime_error("Destination grid is full or has no contiguous space for this item");
    }

    const auto record = (toStash ? character : tabBody).subspan(item.offset, item.size);
    SaveBuffer moved(record.begin(), record.end());
    placeItem(moved, toStash ? stashPage : characterPage, *cell);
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

    return {std::move(newCharacter), replaceStashContents(stash, tab, newTabBody), item.code};
}

namespace {

bool runeOrGem(const std::string& code, const GameTables& tables)
{
    for (const auto* type : {"rune", "gem"}) {
        const auto* codes = tables.codesForType(type);
        if (codes && std::ranges::find(*codes, code) != codes->end()) return true;
    }
    return false;
}

void normalizeStackUnit(SaveBuffer& unit)
{
    // The v105 writer clears Init and sets JustSaved. Neither distinguishes stack members.
    writeBits(unit, 19, 1, 0);
    writeBits(unit, 23, 1, 1);
    clearEquipmentPosition(unit);
    placeItem(unit, stashPage, {0, 0});
}

SaveBuffer fillStacks(SaveBytes stash, const StashTab& tab, SaveBytes body, const ItemList& list,
                      std::span<const SaveBuffer> records, const GameTables& tables, WithdrawalPreview* preview)
{
    struct Group {
        SaveBuffer unit;
        std::size_t flag;
        unsigned added;
    };
    std::map<std::string, Group> groups;
    for (const auto& record : records) {
        const auto item = readArchivedItem(record, &tables);
        if (!canAddToSharedStack(item, tables)) {
            throw std::runtime_error("Only stackable runes and gems belong here. Choose a writable normal tab for " +
                                     item.code);
        }
        auto unit = record;
        normalizeStackUnit(unit);
        auto [it, inserted] = groups.try_emplace(item.code, std::move(unit), item.stackFlagBit, 0u);
        if (!inserted && it->second.unit != unit) {
            throw std::runtime_error("Different item data for stack " + item.code);
        }
        if (++it->second.added > advancedStackLimit) {
            throw std::runtime_error(item.code + " exceeds the stack limit of 99");
        }
    }

    WithdrawalPreview plan;
    SaveBuffer edited(body.begin(), body.end());
    auto count = list.declaredCount;
    for (auto& [code, group] : groups) {
        const ItemRecord* existing = nullptr;
        for (const auto& item : list.items) {
            if (item.code != code) continue;
            if (existing || !canExtractSharedStack(item, &tables)) {
                throw std::runtime_error("Duplicate or invalid destination stack: " + code);
            }
            existing = &item;
        }
        const unsigned before = existing ? *existing->stackSize : 0;
        const auto total = before + group.added;
        if (total > advancedStackLimit) {
            throw std::runtime_error(code + " exceeds the stack limit of 99 (" + std::to_string(before) +
                                     " + " + std::to_string(group.added) + ")");
        }
        plan.stacks.push_back({code, before, group.added});
        if (existing) {
            auto unit = unpackStackUnit(body, *existing);
            normalizeStackUnit(unit);
            if (unit != group.unit) throw std::runtime_error("Incompatible destination stack: " + code);
            writeBits(std::span{edited}.subspan(existing->offset, existing->size), existing->stackFlagBit + 1, 8, total);
        } else {
            // A compact unit ends in a flag and padding. Adding the count consumes exactly one more byte.
            group.unit.push_back(0);
            writeBits(group.unit, group.flag, 1, 1);
            writeBits(group.unit, group.flag + 1, 8, total);
            edited.insert(edited.end(), group.unit.begin(), group.unit.end());
            ++count;
        }
    }
    if (count > std::numeric_limits<std::uint16_t>::max()) throw std::runtime_error("Too many stacks");
    writeLittleEndian(std::span{edited}.subspan(list.countOffset, 2), count);
    auto result = replaceStashContents(stash, tab, edited);
    if (!preview) return result;
    *preview = std::move(plan);
    return {};
}

SaveBuffer fillFromArchive(SaveBytes destination, const ItemList& list,
                           std::span<const SaveBuffer> records, unsigned page,
                           bool shared, const GameTables* tables, WithdrawalPreview* preview, unsigned version,
                           bool allowPartialPreview = false)
{
    if (records.size() > std::numeric_limits<std::uint16_t>::max() - list.declaredCount) {
        throw std::runtime_error("Destination item count is at the format limit");
    }
    const auto height = page == stashPage ? stashHeight : inventoryHeight;
    const Grid grid(list, page, height, shared, tables, page == cubePage ? 3 : gridWidth);
    auto placement = preview ? grid.preview() : WithdrawalPreview{};

    struct IncomingItem {
        std::string code;
        ItemSize size;
        bool clearEquipment;
    };
    std::vector<IncomingItem> incoming;
    incoming.reserve(records.size());
    for (const auto& record : records) {
        auto item = readArchivedItem(record, tables, version);
        if (!canPlaceArchiveItem(item)) {
            throw std::runtime_error("Archived item position or stack is unsupported: " + item.code);
        }
        const auto size = readSize(item, tables);
        incoming.push_back({std::move(item.code), size, item.mode != storedMode});
    }

    struct Arrangement {
        std::vector<std::optional<Cell>> cells;
        std::size_t count = 0;
    };
    const auto arrange = [&](std::span<const std::size_t> order) {
        auto available = grid;
        Arrangement result{std::vector<std::optional<Cell>>(incoming.size())};
        for (const auto index : order) {
            auto& cell = result.cells[index];
            cell = available.reserveFirstFit(incoming[index].size);
            if (cell) ++result.count;
        }
        return result;
    };
    std::vector<std::size_t> order(incoming.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    auto best = arrange(order);
    if (best.count < records.size()) {
        auto largestFirst = order;
        std::ranges::stable_sort(largestFirst, std::greater{}, [&](std::size_t index) {
            const auto size = incoming[index].size;
            return size.width * size.height;
        });
        auto alternate = arrange(largestFirst);
        if (alternate.count > best.count) {
            best = std::move(alternate);
            if (preview && allowPartialPreview && best.count < records.size()) {
                // A confirmed subset starts in archive order. Reproduce that layout when it fits.
                std::erase_if(order, [&](std::size_t index) { return !best.cells[index]; });
                auto confirmed = arrange(order);
                if (confirmed.count == best.count) best = std::move(confirmed);
            }
        }
    }
    if (best.count < records.size() && !(preview && allowPartialPreview)) {
        throw WithdrawalSpaceError("Destination has no contiguous space for all selected items");
    }

    SaveBuffer edited;
    if (!preview) edited.assign(destination.begin(), destination.begin() + list.endOffset);
    for (std::size_t index = 0; index < records.size(); ++index) {
        const auto& cell = best.cells[index];
        if (!cell) continue;
        const auto& item = incoming[index];
        if (preview) {
            placement.incoming.push_back({item.code, cell->x, cell->y, item.size.width, item.size.height, index});
            continue;
        }
        auto placed = records[index];
        if (item.clearEquipment) clearEquipmentPosition(placed);
        placeItem(placed, page, *cell);
        edited.insert(edited.end(), placed.begin(), placed.end());
    }
    if (preview) {
        *preview = std::move(placement);
        return {};
    }
    edited.insert(edited.end(), destination.begin() + list.endOffset, destination.end());
    writeLittleEndian(std::span{edited}.subspan(list.countOffset, 2),
                     list.declaredCount + static_cast<unsigned>(records.size()));
    return edited;
}

} // namespace

SaveBuffer insertArchivedItems(SaveBytes character, std::span<const SaveBuffer> records,
                               CharacterDestination destination, const GameTables* tables, WithdrawalPreview* preview,
                               unsigned version)
{
    const auto list = readCharacterItems(character, version, tables);
    requireComplete(list, "Character");
    const auto page = static_cast<unsigned>(destination);
    if (destination == CharacterDestination::cube &&
        !std::ranges::any_of(list.items, [](const ItemRecord& item) {
            return item.code == "box" && item.mode == storedMode &&
                   (item.page == inventoryPage || item.page == stashPage);
        })) {
        throw std::runtime_error("The character must have the Horadric Cube in inventory or personal stash");
    }
    auto edited = fillFromArchive(character, list, records, page, false, tables, preview, version);
    if (!preview) updateCharacterHeader(edited);
    return edited;
}

SaveBuffer insertArchivedItemsInSharedStash(SaveBytes stash, std::span<const SaveBuffer> records,
                                            std::size_t tabNumber, const GameTables* tables, WithdrawalPreview* preview,
                                            unsigned version, bool allowPartialPreview)
{
    const auto tab = selectedStashTab(stash, tabNumber);
    const bool stacks = version == transferVersion && writableStackTab(tab);
    if (!stacks) requireWritableNormalTab(tab, version);
    if (stacks && !tables) throw std::runtime_error("Stack withdrawals require matching game tables");
    const auto body = stashTabContents(stash, tab);
    const auto list = readStashItems(body, version, tables);
    requireComplete(list, "Shared stash tab");
    if (stacks) return fillStacks(stash, tab, body, list, records, *tables, preview);
    auto edited = fillFromArchive(body, list, records, stashPage, true, tables, preview, version, allowPartialPreview);
    return preview ? SaveBuffer{} : replaceStashContents(stash, tab, edited);
}

SharedStashExtraction extractSharedStashItems(SaveBytes stash, std::size_t tabNumber,
                                               std::span<const std::size_t> indices, const GameTables* tables,
                                               unsigned version)
{
    const auto tab = selectedStashTab(stash, tabNumber);
    requireWritableNormalTab(tab, version);
    const auto body = stashTabContents(stash, tab);
    auto list = readStashItems(body, version, tables);
    requireComplete(list, "Shared stash tab");
    if (indices.empty() || indices.front() == 0 || indices.back() > list.items.size() ||
        !std::ranges::is_sorted(indices) || std::ranges::adjacent_find(indices) != indices.end()) {
        throw std::runtime_error("Select distinct, existing shared stash item indexes");
    }
    const Grid source(list, stashPage, stashHeight, true, tables);

    SaveBuffer edited;
    edited.reserve(body.size());
    auto keptFrom = body.begin();
    for (const auto index : indices) {
        const auto& item = list.items[index - 1];
        edited.insert(edited.end(), keptFrom, body.begin() + item.offset);
        keptFrom = body.begin() + item.offset + item.size;
    }
    edited.insert(edited.end(), keptFrom, body.end());
    writeLittleEndian(std::span{edited}.subspan(list.countOffset, 2),
                     list.declaredCount - static_cast<unsigned>(indices.size()));
    return {body, std::move(list), replaceStashContents(stash, tab, edited)};
}

bool canAddToSharedStack(const ItemRecord& item, const GameTables& tables)
{
    const auto layout = tables.item(item.code);
    return item.compact && canPlaceArchiveItem(item) && !item.stackSize && layout &&
           layout->advancedStackable && !layout->questItem && runeOrGem(item.code, tables);
}

bool canExtractSharedStack(const ItemRecord& item, const GameTables* tables)
{
    return item.compact && item.stackSize.value_or(0) > 0 && item.page == stashPage &&
           (item.mode == storedMode || item.mode == 4) && tables && runeOrGem(item.code, *tables);
}

SharedStackExtraction extractSharedStack(SaveBytes stash, std::size_t tabNumber, std::size_t itemNumber,
                                         std::size_t quantity, const GameTables* tables)
{
    const auto tab = selectedStashTab(stash, tabNumber);
    if (!writableStackTab(tab)) throw std::runtime_error("Select a writable v105 stacked items tab");
    const auto body = stashTabContents(stash, tab);
    const auto list = readStashItems(body, transferVersion, tables);
    requireComplete(list, "Shared stash tab");
    if (itemNumber == 0 || itemNumber > list.items.size()) {
        throw std::runtime_error("Shared stack item number is out of range");
    }
    const auto& item = list.items[itemNumber - 1];
    if (!canExtractSharedStack(item, tables)) {
        throw std::runtime_error("Select a stacked rune or gem and supply the matching game tables");
    }
    if (quantity == 0 || quantity > *item.stackSize) {
        throw std::runtime_error("Quantity must be between 1 and the selected stack count");
    }
    auto unit = unpackStackUnit(body, item);
    placeItem(unit, stashPage, {0, 0});
    return {std::move(unit), replaceStashContents(stash, tab,
        reduceStack(body, list, item, static_cast<unsigned>(quantity)))};
}

} // namespace bettermule
