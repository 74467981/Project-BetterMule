// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "save_format.hpp"

namespace bettermule {

enum class TransferDirection { toStash, toCharacter, toPersonalStash };

struct TransferResult {
    SaveBuffer character;
    SaveBuffer stash;
    std::string itemCode;
};

std::string_view expectedStashName(SaveBytes character);
TransferResult transferItem(SaveBytes character, SaveBytes stash,
                            TransferDirection direction, std::size_t tabNumber,
                            std::size_t itemNumber, const GameTables* tables = nullptr);

} // namespace bettermule
