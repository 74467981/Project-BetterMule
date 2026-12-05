// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bettermule {

enum class ItemKind { other, armor, weapon, gold };
enum class NormalQualityFields { none, charm, bodyPart, scrollOrBook };

struct ItemLayout {
    ItemKind kind;
    NormalQualityFields normalQuality;
    bool questDifficulty;
};

struct StatLayout {
    std::string name;
    unsigned valueBits;
    unsigned parameterBits;
    int bias;
    unsigned shift;
};

class GameTables {
public:
    static GameTables fromDirectory(const std::filesystem::path& directory);
    std::optional<ItemLayout> item(const std::string& code) const;
    const StatLayout* stat(unsigned id) const;

private:
    std::unordered_map<std::string, ItemLayout> items_;
    std::vector<StatLayout> stats_;
};

} // namespace bettermule
