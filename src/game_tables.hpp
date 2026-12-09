// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bettermule {

enum class ItemKind { other, armor, weapon, gold };
enum class NormalQualityFields { none, charm, bodyPart, scrollOrBook };

struct ItemSize {
    unsigned width;
    unsigned height;
};

struct ItemLayout {
    ItemKind kind;
    NormalQualityFields normalQuality;
    bool questDifficulty;
    bool questItem;
    bool stackable;
    ItemSize size;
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
    std::string_view itemName(const std::string& code) const;
    std::string_view inventoryImage(const std::string& code) const;
    const std::vector<std::string>* codesForType(const std::string& type) const;
    const StatLayout* stat(unsigned id) const;

private:
    std::unordered_map<std::string, ItemLayout> items_;
    std::unordered_map<std::string, std::string> itemNames_;
    std::unordered_map<std::string, std::string> inventoryImages_;
    std::unordered_map<std::string, std::vector<std::string>> codesByType_;
    std::vector<StatLayout> stats_;
};

} // namespace bettermule
