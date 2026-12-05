// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bettermule {

struct CompactItem {
    std::string code;
    unsigned mode;
    unsigned page;
    unsigned x;
    unsigned y;
    std::optional<unsigned> stackSize;
};

struct ItemList {
    unsigned declaredCount = 0;
    std::vector<CompactItem> compactItems;
    std::string_view stoppedAt;
};

using SaveBytes = std::span<const std::uint8_t>;

ItemList readCharacterItems(SaveBytes bytes, unsigned version);
ItemList readStashItems(SaveBytes bytes, unsigned version);

} // namespace bettermule
