// SPDX-License-Identifier: GPL-3.0-or-later

#include "game_tables.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace bettermule {
namespace {

std::vector<std::string_view> columns(std::string_view line)
{
    std::vector<std::string_view> result;
    for (auto tab = line.find('\t'); tab != line.npos; tab = line.find('\t')) {
        result.push_back(line.substr(0, tab));
        line.remove_prefix(tab + 1);
    }
    result.push_back(line);
    return result;
}

class Table {
public:
    Table(std::unique_ptr<std::istream> input, const char* filename)
        : input_(std::move(input)), filename_(filename)
    {
        if (!input_ || !std::getline(*input_, line_)) {
            throw std::runtime_error("Cannot read game table " + filename_);
        }
        trimCarriageReturn();
        std::string_view header = line_;
        if (header.starts_with("\xef\xbb\xbf")) {
            header.remove_prefix(3);
        }
        const auto names = columns(header);
        for (std::size_t index = 0; index < names.size(); ++index) {
            indices_.try_emplace(std::string{names[index]}, index);
        }
    }

    std::size_t column(const char* name) const
    {
        const auto index = findColumn(name);
        if (!index) {
            throw std::runtime_error(filename_ + ": missing column " + name);
        }
        return *index;
    }

    std::optional<std::size_t> findColumn(const char* name) const
    {
        const auto found = indices_.find(name);
        return found == indices_.end() ? std::nullopt : std::optional{found->second};
    }

    bool next()
    {
        while (std::getline(*input_, line_)) {
            trimCarriageReturn();
            if (!line_.empty()) {
                row_ = columns(line_);
                return true;
            }
        }
        if (input_->bad()) {
            throw std::runtime_error("Error reading " + filename_);
        }
        return false;
    }

    std::string_view value(std::size_t index) const
    {
        return index < row_.size() ? row_[index] : std::string_view{};
    }

    int number(std::size_t index) const
    {
        const auto field = value(index);
        if (field.empty()) {
            return 0;
        }
        int result = 0;
        const auto end = field.data() + field.size();
        const auto parsed = std::from_chars(field.data(), end, result);
        if (parsed.ec != std::errc{} || parsed.ptr != end) {
            throw std::runtime_error(filename_ + ": invalid numeric field");
        }
        return result;
    }

private:
    void trimCarriageReturn()
    {
        if (!line_.empty() && line_.back() == '\r') {
            line_.pop_back();
        }
    }

    std::unique_ptr<std::istream> input_;
    std::string filename_;
    std::string line_;
    std::vector<std::string_view> row_;
    std::unordered_map<std::string, std::size_t> indices_;
};

using TypeParents = std::unordered_map<std::string, std::array<std::string, 2>>;

std::unordered_set<std::string> itemAncestors(const TypeParents& types, std::string type)
{
    std::unordered_set<std::string> ancestors;
    std::vector<std::string> pending{std::move(type)};
    while (!pending.empty()) {
        auto value = std::move(pending.back());
        pending.pop_back();
        if (value.empty() || !ancestors.insert(value).second) {
            continue;
        }
        if (const auto found = types.find(value); found != types.end()) {
            pending.insert(pending.end(), found->second.begin(), found->second.end());
        }
    }
    return ancestors;
}

ItemLayout classify(const std::unordered_set<std::string>& ancestors, bool questItem,
                    bool questDifficulty, bool stackable, ItemSize size)
{
    ItemKind kind = ItemKind::other;
    if (ancestors.contains("armo")) {
        kind = ItemKind::armor;
    } else if (ancestors.contains("weap")) {
        kind = ItemKind::weapon;
    } else if (ancestors.contains("gold")) {
        kind = ItemKind::gold;
    }

    auto normal = NormalQualityFields::none;
    if (ancestors.contains("char")) {
        normal = NormalQualityFields::charm;
    } else if (ancestors.contains("body") && !ancestors.contains("play")) {
        normal = NormalQualityFields::bodyPart;
    } else if (ancestors.contains("scro") || ancestors.contains("book")) {
        normal = NormalQualityFields::scrollOrBook;
    }
    return {kind, normal, questDifficulty, questItem, stackable, size};
}

} // namespace

GameTables GameTables::fromDirectory(const std::filesystem::path& directory)
{
    return fromStreams([&](const char* filename) {
        return std::make_unique<std::ifstream>(directory / filename, std::ios::binary);
    });
}

GameTables GameTables::fromStreams(const std::function<std::unique_ptr<std::istream>(const char*)>& open)
{
    GameTables result;
    Table stats(open("itemstatcost.txt"), "itemstatcost.txt");
    const auto statName = stats.column("Stat");
    const auto valueBits = stats.column("Save Bits");
    const auto parameterBits = stats.column("Save Param Bits");
    const auto bias = stats.column("Save Add");
    const auto shift = stats.column("ValShift");
    // Stat IDs follow the compiled row order. The editor's *ID column is informational.
    while (stats.next()) {
        const auto bits = stats.number(valueBits);
        const auto params = stats.number(parameterBits);
        const auto scale = stats.number(shift);
        if (bits < 0 || bits > 32 || params < 0 || params > 32 || scale < 0 || scale > 24) {
            throw std::runtime_error("Unsupported stat layout in itemstatcost.txt");
        }
        result.stats_.push_back({std::string{stats.value(statName)}, static_cast<unsigned>(bits),
                                 static_cast<unsigned>(params), stats.number(bias),
                                 static_cast<unsigned>(scale)});
    }
    if (result.stats_.empty()) {
        throw std::runtime_error("itemstatcost.txt has no stat rows");
    }

    Table typeTable(open("itemtypes.txt"), "itemtypes.txt");
    const auto typeCode = typeTable.column("Code");
    const auto firstParent = typeTable.column("Equiv1");
    const auto secondParent = typeTable.column("Equiv2");
    TypeParents types;
    while (typeTable.next()) {
        if (!typeTable.value(typeCode).empty()) {
            types.try_emplace(std::string{typeTable.value(typeCode)},
                              std::array{std::string{typeTable.value(firstParent)},
                                         std::string{typeTable.value(secondParent)}});
            result.codesByType_.try_emplace(std::string{typeTable.value(typeCode)});
        }
    }

    for (const auto* filename : {"armor.txt", "weapons.txt", "misc.txt"}) {
        Table table(open(filename), filename);
        const auto code = table.column("code");
        const auto name = table.findColumn("name");
        const auto inventoryImage = table.findColumn("invfile");
        const auto type = table.column("type");
        const auto secondaryType = table.findColumn("type2");
        const auto quest = table.column("quest");
        const auto checkDifficulty = table.column("questdiffcheck");
        const auto stackable = table.findColumn("stackable");
        const auto advanced = table.findColumn("AdvancedStashStackable");
        const auto width = table.column("invwidth");
        const auto height = table.column("invheight");
        while (table.next()) {
            const auto key = table.value(code);
            if (key.empty() || key.size() > 4) {
                continue;
            }
            const auto category = std::string{table.value(type)};
            if (!types.contains(category)) {
                continue;
            }
            const bool isQuest = table.number(quest) != 0;
            const bool check = isQuest && table.number(checkDifficulty) != 0;
            const ItemSize size{static_cast<unsigned>(std::max(0, table.number(width))),
                                static_cast<unsigned>(std::max(0, table.number(height)))};
            auto ancestors = itemAncestors(types, category);
            const auto [item, inserted] = result.items_.try_emplace(
                std::string{key}, classify(ancestors, isQuest, check, stackable && table.number(*stackable) != 0, size));
            if (inserted) {
                item->second.advancedStackable = advanced && table.number(*advanced) == 1;
                if (name && !table.value(*name).empty()) {
                    result.itemNames_.emplace(item->first, table.value(*name));
                }
                if (inventoryImage && !table.value(*inventoryImage).empty()) {
                    result.inventoryImages_.emplace(item->first, table.value(*inventoryImage));
                }
                if (secondaryType) {
                    ancestors.merge(itemAncestors(types, std::string{table.value(*secondaryType)}));
                }
                for (const auto& ancestor : ancestors) {
                    result.codesByType_[ancestor].push_back(item->first);
                }
            }
        }
    }
    if (result.items_.empty()) {
        throw std::runtime_error("Game tables have no recognized item rows");
    }

    for (const bool unique : {false, true}) {
        const auto* filename = unique ? "uniqueitems.txt" : "setitems.txt";
        auto stream = open(filename);
        if (!stream || stream->peek() == std::istream::traits_type::eof()) continue;
        Table table(std::move(stream), filename);
        const auto index = table.findColumn("index");
        const auto base = table.findColumn(unique ? "code" : "item");
        if (!index || !base) continue;
        const auto level = table.findColumn("lvl req");
        const auto set = table.findColumn("set");
        const auto enabled = table.findColumn("enabled");
        const auto spawnable = table.findColumn("spawnable");
        const auto disabled = table.findColumn("disabled");
        const auto disableChronicle = table.findColumn("disableChronicle");
        auto& entries = unique ? result.uniqueItems_ : result.setItems_;
        while (table.next()) {
            const auto key = table.value(*index);
            const auto code = std::string{table.value(*base)};
            if (key == "Expansion" && code.empty()) continue;
            const bool catalogEntry = !key.empty() && result.items_.contains(code) &&
                (!enabled || table.value(*enabled) == "1") &&
                (!spawnable || table.value(*spawnable) == "1") &&
                (!disabled || table.value(*disabled) != "1") &&
                (!disableChronicle || table.value(*disableChronicle) != "1");
            entries.push_back({code, std::string{key}, std::string{key},
                set ? std::string{table.value(*set)} : std::string{},
                level ? static_cast<unsigned>(std::max(0, table.number(*level))) : 0u, catalogEntry});
        }
    }
    return result;
}

const NamedItem* GameTables::namedItem(unsigned quality, unsigned id, std::string_view code) const
{
    const auto entries = namedCatalog(quality);
    return id < entries.size() && entries[id].code == code && !entries[id].key.empty() ? &entries[id] : nullptr;
}

std::span<const NamedItem> GameTables::namedCatalog(unsigned quality) const
{
    if (quality == 5) return setItems_;
    if (quality == 7) return uniqueItems_;
    return {};
}

void GameTables::localizeNamedItems(const std::unordered_map<std::string, std::string>& names)
{
    for (auto* entries : {&uniqueItems_, &setItems_}) {
        for (auto& item : *entries) {
            if (const auto name = names.find(item.key); name != names.end()) item.name = name->second;
            if (const auto set = names.find(item.set); set != names.end()) item.set = set->second;
        }
    }
}

std::optional<ItemLayout> GameTables::item(const std::string& code) const
{
    if (const auto found = items_.find(code); found != items_.end()) {
        return found->second;
    }
    return std::nullopt;
}

std::string_view GameTables::itemName(const std::string& code) const
{
    const auto found = itemNames_.find(code);
    return found == itemNames_.end() ? std::string_view{code} : std::string_view{found->second};
}

std::string_view GameTables::inventoryImage(const std::string& code) const
{
    const auto found = inventoryImages_.find(code);
    return found == inventoryImages_.end() ? std::string_view{} : std::string_view{found->second};
}

const std::vector<std::string>* GameTables::codesForType(const std::string& type) const
{
    const auto found = codesByType_.find(type);
    return found == codesByType_.end() ? nullptr : &found->second;
}

const StatLayout* GameTables::stat(unsigned id) const
{
    if (id >= stats_.size() || stats_[id].name.empty()) {
        return nullptr;
    }
    return &stats_[id];
}

} // namespace bettermule
