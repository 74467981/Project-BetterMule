// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <functional>
#include <istream>
#include <memory>
#include <optional>
#include <span>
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
    bool advancedStackable = false;
};

struct StatLayout {
    std::string name;
    unsigned valueBits;
    unsigned parameterBits;
    int bias;
    unsigned shift;
};

struct NamedItem {
    std::string code, key, name, set;
    unsigned requiredLevel;
    bool catalogEntry = false;
};

class GameTables {
public:
    static GameTables fromDirectory(const std::filesystem::path& directory);
    static GameTables fromStreams(const std::function<std::unique_ptr<std::istream>(const char*)>& open);
    std::optional<ItemLayout> item(const std::string& code) const;
    std::string_view itemName(const std::string& code) const;
    std::string_view inventoryImage(const std::string& code) const;
    const std::vector<std::string>* codesForType(const std::string& type) const;
    const StatLayout* stat(unsigned id) const;
    const NamedItem* namedItem(unsigned quality, unsigned id, std::string_view code) const;
    // Positions are the named item IDs, including excluded rows so existing IDs stay stable.
    std::span<const NamedItem> namedCatalog(unsigned quality) const;
    void localizeNamedItems(const std::unordered_map<std::string, std::string>& names);

private:
    std::unordered_map<std::string, ItemLayout> items_;
    std::unordered_map<std::string, std::string> itemNames_;
    std::unordered_map<std::string, std::string> inventoryImages_;
    std::unordered_map<std::string, std::vector<std::string>> codesByType_;
    std::vector<StatLayout> stats_;
    std::vector<NamedItem> setItems_, uniqueItems_;
};

} // namespace bettermule
