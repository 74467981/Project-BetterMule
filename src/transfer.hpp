// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "save_format.hpp"
#include <array>
#include <stdexcept>

namespace bettermule {

enum class TransferDirection { toStash, toCharacter, toPersonalStash };
enum class CharacterDestination { inventory = 1, cube = 4, personalStash = 5 };

struct TransferResult {
    SaveBuffer character;
    SaveBuffer stash;
    std::string itemCode;
};

struct WithdrawalPlacement {
    std::string code;
    unsigned x, y, width, height;
    std::size_t recordIndex;
};

inline constexpr unsigned advancedStackLimit = 99;

struct StackChange {
    std::string code;
    unsigned before, added;
};

struct WithdrawalPreview {
    unsigned columns = 0, rows = 0;
    std::array<unsigned, 10> occupied{};
    std::vector<WithdrawalPlacement> incoming;
    std::vector<StackChange> stacks;
};

class WithdrawalSpaceError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct SharedStashExtraction {
    SaveBytes originalTab;
    ItemList items;
    SaveBuffer edited;
};

struct SharedStackExtraction {
    SaveBuffer unit;
    SaveBuffer edited;
};

std::string_view expectedStashName(SaveBytes character);
CharacterProfile transferableCharacterProfile(SaveBytes character);
CharacterProfile sharedStashProfile(std::string_view filename);
TransferResult transferItem(SaveBytes character, SaveBytes stash,
                            TransferDirection direction, std::size_t tabNumber,
                            std::size_t itemNumber, const GameTables* tables = nullptr);
SaveBuffer insertArchivedItems(SaveBytes character, std::span<const SaveBuffer> records,
                               CharacterDestination destination, const GameTables* tables,
                               WithdrawalPreview* preview = nullptr, unsigned version = 105);
SaveBuffer insertArchivedItemsInSharedStash(SaveBytes stash, std::span<const SaveBuffer> records,
                                            std::size_t tabNumber, const GameTables* tables,
                                            WithdrawalPreview* preview = nullptr, unsigned version = 105,
                                            bool allowPartialPreview = false);
SharedStashExtraction extractSharedStashItems(SaveBytes stash, std::size_t tabNumber,
                                               std::span<const std::size_t> indices, const GameTables* tables,
                                               unsigned version = 105);
bool canExtractSharedStack(const ItemRecord& item, const GameTables* tables);
bool canAddToSharedStack(const ItemRecord& item, const GameTables& tables);
SharedStackExtraction extractSharedStack(SaveBytes stash, std::size_t tabNumber, std::size_t itemNumber,
                                         std::size_t quantity, const GameTables* tables);

} // namespace bettermule
