// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "items.hpp"
#include <filesystem>

namespace bettermule {

using SaveBuffer = std::vector<std::uint8_t>;
SaveBuffer readSave(const std::filesystem::path& path);

struct SaveCopy {
    std::filesystem::path filename;
    SaveBytes bytes;
};

void publishCopies(const std::filesystem::path& output, std::span<const SaveCopy> copies);

inline constexpr std::size_t stashHeaderSize = 64;

struct StashTab {
    std::size_t offset;
    std::size_t size;
    unsigned format;
    unsigned version;
    unsigned type;
    bool withdrawOnly;
};

constexpr bool writableSharedTab(const StashTab& tab)
{
    if (tab.withdrawOnly) return false;
    return (tab.format == 2 && tab.version == 105 && tab.type <= 1) ||
           (tab.format == 1 && tab.version == 99 && tab.type == 0);
}

struct CharacterProfile {
    unsigned era;
    bool hardcore;

    bool operator==(const CharacterProfile&) const = default;
};

constexpr bool writableSharedTab(const StashTab& tab, CharacterProfile profile)
{
    return writableSharedTab(tab) && (tab.version != 99 || profile.era == 2) &&
           (tab.type != 1 || profile.era == 3);
}

struct SharedGoldTab {
    std::size_t number;
    std::size_t offset;
    std::uint32_t gold;
    std::uint32_t room;
};

enum class CharacterGoldSlot { wallet = 0, personalStash = -1 };

struct CharacterGold {
    std::uint32_t wallet;
    std::uint32_t personalStash;
    std::uint32_t walletLimit;
    static constexpr std::uint32_t personalStashLimit = 2'500'000;
};

std::uint32_t readLittleEndian(SaveBytes bytes);
void writeLittleEndian(std::span<std::uint8_t> bytes, std::uint32_t value);
std::uint32_t saveChecksum(SaveBytes bytes, std::size_t checksumOffset);
unsigned validateCharacterHeader(SaveBytes bytes);
CharacterProfile offlineCharacterProfile(SaveBytes bytes);
void updateCharacterHeader(SaveBuffer& bytes);
std::vector<StashTab> readStashTabs(SaveBytes bytes);
SaveBytes stashTabContents(SaveBytes bytes, const StashTab& tab);
std::vector<SharedGoldTab> readSharedGoldTabs(SaveBytes bytes);
SaveBuffer replaceSharedGold(SaveBytes bytes, const SharedGoldTab& tab, std::uint32_t gold);
CharacterGold readCharacterGold(SaveBytes bytes);
SaveBuffer replaceCharacterGold(SaveBytes bytes, CharacterGoldSlot slot, std::uint32_t gold);

} // namespace bettermule
