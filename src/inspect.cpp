// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive.hpp"
#include "game_tables.hpp"
#include "transfer.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using bettermule::SaveBuffer;
using bettermule::SaveBytes;

using bettermule::readSave;

void printRecord(const bettermule::ItemRecord& item, std::size_t index, unsigned depth,
                 const bettermule::GameTables* tables)
{
    const std::string indent(2 + 2 * depth, ' ');
    std::cout << indent << "item code=" << item.code << " mode=" << item.mode
              << " page_id=" << item.page << " x=" << item.x << " y=" << item.y
              << " index=" << index;
    if (item.mode == 1) std::cout << " body_slot=" << item.bodySlot;
    if (item.mode == 2) std::cout << " belt_slot=" << item.x;
    if (item.stackSize) {
        std::cout << " stack=" << *item.stackSize;
    }
    if (!item.compact) {
        std::cout << " quality=" << item.quality << " level=" << item.level
                  << " sockets_filled=" << item.socketedItems.size();
    }
    if (item.quantity) {
        std::cout << " quantity=" << *item.quantity;
    }
    if (item.defense) {
        std::cout << " defense=" << *item.defense;
    }
    if (item.maxDurability) {
        std::cout << " durability=" << item.durability.value_or(0) << '/' << *item.maxDurability;
    }
    if (tables) {
        const auto layout = tables->item(item.code);
        if (layout && layout->size.width != 0 && layout->size.height != 0) {
            std::cout << " size=" << layout->size.width << 'x' << layout->size.height;
        }
    }
    if (item.graphicVariant) std::cout << " graphic_variant=" << *item.graphicVariant;
    if (item.namedItemId) std::cout << " named_item_id=" << *item.namedItemId;
    std::cout << '\n';
    for (const auto& stat : item.stats) {
        std::cout << indent << "  stat id=" << stat.id
                  << " name=" << tables->stat(stat.id)->name << " layer=" << stat.layer
                  << " value=" << stat.value << " group=" << stat.group << '\n';
    }
    std::size_t childIndex = 0;
    for (const auto& child : item.socketedItems) {
        printRecord(child, ++childIndex, depth + 1, tables);
    }
}

void printItems(const bettermule::ItemList& list, const bettermule::GameTables* tables)
{
    if (list.stoppedAt == "unsupported_save_version" && list.declaredCount == 0) {
        std::cout << "items stopped=" << list.stoppedAt << '\n';
        return;
    }

    std::cout << "items declared=" << list.declaredCount
              << " decoded=" << list.items.size();
    if (!list.stoppedAt.empty()) {
        std::cout << " stopped=" << list.stoppedAt;
    }
    std::cout << '\n';
    std::size_t itemNumber = 0;
    for (const auto& item : list.items) {
        printRecord(item, ++itemNumber, 0, tables);
    }
}

void inspectCharacter(SaveBytes bytes, bool showItems, const bettermule::GameTables* tables)
{
    const auto version = bettermule::validateCharacterHeader(bytes);
    std::cout << "character version=" << version << " bytes=" << bytes.size()
              << " checksum=valid\n";
    if (showItems) {
        printItems(bettermule::readCharacterItems(bytes, version, tables), tables);
    }
}

std::string_view tabTypeName(std::uint8_t type)
{
    switch (type) {
    case 0:
        return "normal";
    case 1:
        return "advanced";
    case 2:
        return "chronicle";
    default:
        return "unknown";
    }
}

void inspectSharedStash(SaveBytes bytes, bool showItems, const bettermule::GameTables* tables)
{
    std::size_t tabNumber = 0;
    for (const auto& tab : bettermule::readStashTabs(bytes)) {
        ++tabNumber;
        std::cout << "stash tab=" << tabNumber << " format=" << tab.format
                  << " version=" << tab.version
                  << " type=" << tabTypeName(tab.type) << " type_id=" << tab.type
                  << " bytes=" << tab.size << " withdraw_only=" << std::boolalpha
                  << tab.withdrawOnly << '\n';
        if (showItems && (tab.type == 0 || tab.type == 1)) {
            try {
                printItems(bettermule::readStashItems(
                    bettermule::stashTabContents(bytes, tab), tab.version,
                    tables), tables);
            } catch (const std::runtime_error& error) {
                throw std::runtime_error("Stash tab " + std::to_string(tabNumber) + ": " +
                                         error.what());
            }
        }
    }
}

int inspect(const fs::path& path, bool showItems, const fs::path& tableDirectory = {}, bool otherGear = false)
{
    try {
        std::optional<bettermule::GameTables> data;
        if (!tableDirectory.empty()) {
            data.emplace(bettermule::GameTables::fromDirectory(tableDirectory));
        }
        const auto* tables = data ? &*data : nullptr;
        const auto extension = path.extension();
        if (otherGear) {
            if (extension != ".d2s") throw std::runtime_error("Character gear requires a .d2s file");
            const auto bytes = readSave(path);
            const auto version = bettermule::validateCharacterHeader(bytes);
            const auto main = bettermule::readCharacterItems(bytes, version, tables);
            const auto gear = bettermule::readCharacterOtherItems(bytes, version, main, tables);
            std::cout << "corpses=" << gear.corpses.size() << '\n';
            std::size_t index = 0;
            for (const auto& corpse : gear.corpses) {
                std::cout << "corpse=" << ++index << '\n';
                printItems(corpse, tables);
            }
            if (gear.mercenary) {
                std::cout << "mercenary\n";
                printItems(*gear.mercenary, tables);
            }
            return 0;
        }
        if (extension == ".d2s") {
            inspectCharacter(readSave(path), showItems, tables);
        } else if (extension == ".d2i") {
            inspectSharedStash(readSave(path), showItems, tables);
        } else {
            throw std::runtime_error("Expected a .d2s or .d2i file");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Inspection failed: " << error.what() << '\n';
        return 1;
    }
}

std::size_t parseNumber(std::string_view value)
{
    std::size_t number = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end || number == 0) {
        throw std::runtime_error("Indexes must be positive integers");
    }
    return number;
}

using bettermule::SaveCopy;
using bettermule::publishCopies;

int transfer(const fs::path& direction, const fs::path& characterPath, const fs::path& stashPath,
             const fs::path& tab, const fs::path& item, const fs::path& output,
             const fs::path& tableDirectory = {})
{
    using bettermule::TransferDirection;
    try {
        auto transferDirection = TransferDirection::toCharacter;
        if (direction == "to-stash") {
            transferDirection = TransferDirection::toStash;
        } else if (direction == "to-personal-stash") {
            transferDirection = TransferDirection::toPersonalStash;
        } else if (direction != "to-character") {
            throw std::runtime_error("Direction must be to-stash, to-character, or to-personal-stash");
        }
        if (characterPath.extension() != ".d2s") {
            throw std::runtime_error("Expected a .d2s character file");
        }
        const auto tabNumber = parseNumber(tab.string());
        const auto itemNumber = parseNumber(item.string());
        const auto character = readSave(characterPath);
        const auto expected = bettermule::expectedStashName(character);
        const auto name = stashPath.filename().string();
        if (!std::ranges::equal(name, expected, [](unsigned char a, unsigned char b) {
                return std::tolower(a) == std::tolower(b);
            })) {
            throw std::runtime_error("Shared stash filename must match the character mode and era: " +
                                     std::string{expected});
        }
        const auto stash = readSave(stashPath);
        std::optional<bettermule::GameTables> data;
        if (!tableDirectory.empty()) {
            data.emplace(bettermule::GameTables::fromDirectory(tableDirectory));
        }
        const auto result = bettermule::transferItem(
            character, stash, transferDirection, tabNumber, itemNumber, data ? &*data : nullptr);
        const std::array copies{SaveCopy{characterPath.filename(), result.character},
                                SaveCopy{stashPath.filename(), result.stash}};
        publishCopies(output, copies);
        std::cout << "Transferred " << result.itemCode
                  << " into the new save pair in the output directory's saves folder\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Transfer failed: " << error.what() << '\n';
        return 1;
    }
}

std::vector<std::size_t> parseIndexes(std::string_view selection)
{
    std::vector<std::size_t> indexes;
    for (auto comma = selection.find(','); comma != selection.npos; comma = selection.find(',')) {
        indexes.push_back(parseNumber(selection.substr(0, comma)));
        selection.remove_prefix(comma + 1);
    }
    indexes.push_back(parseNumber(selection));
    return indexes;
}

int archiveDeposit(const fs::path& archive, const fs::path& save, const fs::path& selection,
                   const fs::path& tableDirectory = {}, const std::optional<fs::path>& tab = std::nullopt,
                   const std::optional<fs::path>& quantity = std::nullopt)
{
    try {
        std::optional<bettermule::GameTables> data;
        if (!tableDirectory.empty()) {
            data.emplace(bettermule::GameTables::fromDirectory(tableDirectory));
        }
        const auto bytes = readSave(save);
        const auto* tables = data ? &*data : nullptr;
        bettermule::ArchiveBatch result{};
        if (quantity) {
            if (!data) throw std::runtime_error("Stack deposits require the matching game tables");
            result = bettermule::depositSharedStack(archive, bytes, save.filename(), parseNumber(tab->string()),
                                                    parseNumber(selection.string()), parseNumber(quantity->string()), *data);
        } else if (!tab) {
            result = bettermule::depositCharacterItems(archive, bytes, save.filename(),
                                                       parseIndexes(selection.string()), tables);
        } else {
            result = bettermule::depositSharedItems(archive, bytes, save.filename(), parseNumber(tab->string()),
                                                    parseIndexes(selection.string()), tables);
        }
        std::cout << "batch=" << result.batch << " deposited=" << result.count
                  << " already_stored=" << std::boolalpha << result.repeated << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archive deposit failed: " << error.what() << '\n';
        return 1;
    }
}

int archiveWithdraw(bool shared, bool preview, const fs::path& archive, const fs::path& save,
                    const fs::path& container, const fs::path& selection,
                    const fs::path& tableDirectory = {})
{
    using bettermule::CharacterDestination;
    try {
        if (!shared && container != "inventory" && container != "personal-stash" && container != "cube") {
            throw std::runtime_error("Destination must be inventory, personal-stash, or cube");
        }
        std::optional<bettermule::GameTables> data;
        if (!tableDirectory.empty()) {
            data.emplace(bettermule::GameTables::fromDirectory(tableDirectory));
        }
        const auto destination = container == "cube" ? CharacterDestination::cube
            : container == "inventory" ? CharacterDestination::inventory : CharacterDestination::personalStash;
        auto ids = parseIndexes(selection.string());
        const auto bytes = readSave(save);
        const auto* tables = data ? &*data : nullptr;
        if (preview) {
            const auto slot = shared ? static_cast<std::int64_t>(parseNumber(container.string())) :
                                       static_cast<std::int64_t>(destination);
            const auto plan = bettermule::previewArchiveWithdrawal(archive, bytes, save.filename(), slot,
                                                                  shared, std::move(ids), tables);
            if (!plan.stacks.empty()) {
                for (const auto& stack : plan.stacks) {
                    std::cout << "stack=" << stack.code << " before=" << stack.before << " added=" << stack.added
                              << " after=" << stack.before + stack.added << '\n';
                }
                return 0;
            }
            std::cout << "grid=" << plan.columns << 'x' << plan.rows << " incoming=" << plan.incoming.size() << '\n';
            for (const auto& item : plan.incoming) {
                std::cout << "item=" << item.code << " x=" << item.x << " y=" << item.y
                          << " size=" << item.width << 'x' << item.height << '\n';
            }
            return 0;
        }
        const auto result = shared
            ? bettermule::withdrawSharedItems(archive, bytes, save.filename(),
                                             parseNumber(container.string()), std::move(ids), tables)
            : bettermule::withdrawCharacterItems(archive, bytes, save.filename(), destination,
                                                std::move(ids), tables);
        std::cout << "batch=" << result.batch << " withdrawn=" << result.count
                  << " already_withdrawn=" << std::boolalpha << result.repeated << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archive withdrawal failed: " << error.what() << '\n';
        return 1;
    }
}

int archiveImportGoMule(const fs::path& archive, const fs::path& source,
                        const fs::path& profileName, const fs::path& tableDirectory, bool preview)
{
    try {
        const auto mode = profileName.string();
        const bool expansion = mode == "expansion-sc" || mode == "expansion-hc";
        const bool warlock = mode == "warlock-sc" || mode == "warlock-hc";
        if (!expansion && !warlock) {
            throw std::runtime_error("Choose expansion-sc, expansion-hc, warlock-sc, or warlock-hc");
        }
        const bettermule::CharacterProfile profile{expansion ? 2u : 3u, mode.ends_with("-hc")};
        const auto tables = bettermule::GameTables::fromDirectory(tableDirectory);
        const auto report = bettermule::importGoMuleCollection(archive, source, profile, tables, preview);
        for (const auto& file : report.files) {
            const auto filename = file.source.filename().u8string();
            const std::string name(filename.begin(), filename.end());
            if (!file.error.empty()) {
                std::cerr << name << ": " << file.error << '\n';
            } else if (file.batch.count == 0) {
                std::cout << name << ": empty\n";
            } else if (preview && !file.batch.repeated) {
                std::cout << name << ": ready_items=" << file.batch.count << '\n';
            } else {
                std::cout << name << ": batch=" << file.batch.batch << " items=" << file.batch.count
                          << " already_imported=" << std::boolalpha << file.batch.repeated << '\n';
            }
        }
        std::cout << "files=" << report.files.size() << (preview ? " ready_items=" : " imported_items=") << report.imported
                  << " repeated_files=" << report.repeated << " empty_files=" << report.empty
                  << " failed_files=" << report.failed << '\n';
        return report.failed == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "GoMule import failed: " << error.what() << '\n';
        return 1;
    }
}

int archiveSetRules(const fs::path& archive, const fs::path& rulesPath, const fs::path& tableDirectory, bool preview)
{
    try {
        std::ifstream input(rulesPath, std::ios::binary);
        if (!input) {
            throw std::runtime_error("Cannot open rules file");
        }
        const auto tables = tableDirectory.empty() ? std::nullopt :
            std::optional{bettermule::GameTables::fromDirectory(tableDirectory)};
        if (preview) {
            const auto rules = bettermule::parseArchiveRules(input);
            for (const auto& category : bettermule::previewArchiveRules(archive, rules, tables ? &*tables : nullptr).categories) {
                std::cout << "category=" << std::quoted(category.name) << " items=" << category.count << '\n';
            }
        } else {
            input.seekg(0, std::ios::end);
            const auto size = input.tellg();
            if (size < 0) throw std::runtime_error("Cannot measure rules file");
            std::string text(static_cast<std::size_t>(size), '\0');
            input.seekg(0);
            if (!input.read(text.data(), static_cast<std::streamsize>(size)))
                throw std::runtime_error("Cannot read complete rules file");
            const auto count = bettermule::setArchiveRules(archive, text, tables ? &*tables : nullptr);
            std::cout << "rules=" << count << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archive rules failed: " << error.what() << '\n';
        return 1;
    }
}

int archiveCategories(const fs::path& archive)
{
    try {
        for (const auto& category : bettermule::listArchiveCategories(archive)) {
            std::cout << "category=" << std::quoted(category.name) << " items=" << category.count << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archive categories failed: " << error.what() << '\n';
        return 1;
    }
}

struct ArchiveListOptions {
    std::string category, property;
    fs::path tables;
    std::optional<std::int64_t> minimum, maximum;
    unsigned itemVersion = 0;
};

ArchiveListOptions parseListOptions(std::span<const fs::path> options)
{
    ArchiveListOptions result;
    while (!options.empty()) {
        if (options.size() < 2 || options[1].empty()) {
            throw std::runtime_error("Missing archive list option value");
        }
        const auto& flag = options[0];
        const auto& value = options[1];
        if (flag == "--category" && result.category.empty()) {
            const auto category = value.u8string();
            result.category.assign(category.begin(), category.end());
        } else if (flag == "--property" && result.property.empty()) {
            result.property = value.string();
            if (!std::ranges::all_of(result.property, [](unsigned char ch) { return std::isalnum(ch) || ch == '_'; })) {
                throw std::runtime_error("Expected a property key such as item_fastercastrate");
            }
            std::ranges::transform(result.property, result.property.begin(),
                                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        } else if (flag == "--tables" && result.tables.empty()) {
            result.tables = value;
        } else if (flag == "--item-version" && !result.itemVersion) {
            if (value != "99" && value != "105") throw std::runtime_error("Expected item version 99 or 105");
            result.itemVersion = value == "99" ? 99 : 105;
        } else if (flag == "--min" && !result.minimum) {
            result.minimum = bettermule::parsePropertyBound(value.string());
        } else if (flag == "--max" && !result.maximum) {
            result.maximum = bettermule::parsePropertyBound(value.string());
        } else {
            throw std::runtime_error("Unknown or repeated archive list option: " + flag.string());
        }
        options = options.subspan(2);
    }
    if (result.property.empty() && (result.minimum || result.maximum || !result.tables.empty())) {
        throw std::runtime_error("--min, --max and --tables require --property");
    }
    if (!result.property.empty() && result.tables.empty()) {
        throw std::runtime_error("Property search requires --tables");
    }
    if (result.minimum && result.maximum && *result.minimum > *result.maximum) {
        throw std::runtime_error("--min cannot exceed --max");
    }
    return result;
}

void printArchiveEntry(const bettermule::ArchiveEntry& entry)
{
    std::cout << "id=" << entry.id << " batch=" << entry.batch
              << " source_index=" << entry.sourceIndex << " code=" << entry.code
              << " quality=" << entry.quality << " level=" << entry.level
              << " category=" << std::quoted(entry.category);
    if (entry.itemVersion != 105) std::cout << " item_version=" << entry.itemVersion;
}

int archiveList(const fs::path& archive, std::span<const fs::path> options)
{
    try {
        const auto filter = parseListOptions(options);
        auto entries = bettermule::listArchive(archive, filter.category, !filter.property.empty());
        if (filter.itemVersion) {
            std::erase_if(entries, [&](const auto& entry) { return entry.itemVersion != filter.itemVersion; });
        }
        if (filter.property.empty()) {
            std::cout << "archive items=" << entries.size() << '\n';
            for (const auto& entry : entries) {
                printArchiveEntry(entry);
                std::cout << '\n';
            }
            return 0;
        }

        if (!entries.empty() && std::ranges::any_of(entries, [&](const auto& entry) {
                return entry.itemVersion != entries.front().itemVersion;
            })) {
            throw std::runtime_error("Select --item-version 99 or 105 and supply its matching game tables");
        }
        const auto tables = bettermule::GameTables::fromDirectory(filter.tables);
        struct Match { std::size_t index; std::int64_t value; };
        std::vector<Match> matches;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            try {
                const auto item = bettermule::readArchivedItem(entries[i].record, &tables, entries[i].itemVersion);
                const auto value = bettermule::matchingProperty(bettermule::itemProperties(item, tables),
                    filter.property, filter.minimum, filter.maximum);
                if (value) matches.push_back({i, *value});
            } catch (const std::runtime_error& error) {
                throw std::runtime_error("Archive item " + std::to_string(entries[i].id) + ": " + error.what());
            }
        }
        // The archive query returns ascending IDs. Keep this order for tied values.
        std::ranges::stable_sort(matches, std::ranges::greater{}, &Match::value);
        std::cout << "archive items=" << matches.size() << '\n';
        for (const auto& match : matches) {
            printArchiveEntry(entries[match.index]);
            std::cout << " property=" << filter.property << " value=" << match.value << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archive list failed: " << error.what() << '\n';
        return 1;
    }
}

int archiveExport(const fs::path& archive, const fs::path& batch, const fs::path& output,
                  bool withdrawal = false)
{
    try {
        const auto number = parseNumber(batch.string());
        if (number > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            throw std::runtime_error("Batch number is too large");
        }
        const auto id = static_cast<std::int64_t>(number);
        const auto result = withdrawal ? bettermule::readWithdrawalExport(archive, id)
                                       : bettermule::readArchiveExport(archive, id);
        const std::array copies{SaveCopy{result.filename, result.character}};
        publishCopies(output, copies);
        std::cout << "Exported batch " << number << " save copy into the new directory's saves folder\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archive export failed: " << error.what() << '\n';
        return 1;
    }
}

int archiveGold(std::string_view action, const fs::path& archive, const fs::path& file,
                 const fs::path& tab = {}, const fs::path& direction = {}, const fs::path& amount = {})
{
    try {
        if (action == "balance") {
            const auto filename = file.filename().u8string();
            const auto profile = file.extension() == ".d2s" ? bettermule::offlineCharacterProfile(readSave(file))
                : bettermule::sharedStashProfile(std::string{filename.begin(), filename.end()});
            std::cout << "balance=" << bettermule::readGoldBalance(archive, profile) << '\n';
        } else if (action == "export") {
            const auto batch = parseNumber(file.string());
            if (batch > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                throw std::runtime_error("Batch number is too large");
            }
            const auto saved = bettermule::readGoldExport(archive, static_cast<std::int64_t>(batch));
            const std::array copies{SaveCopy{saved.filename, saved.character}};
            publishCopies(tab, copies);
            std::cout << "Exported gold batch " << batch << '\n';
        } else {
            if (direction != "deposit" && direction != "withdraw") {
                throw std::runtime_error("Gold direction must be deposit or withdraw");
            }
            const auto gold = parseNumber(amount.string());
            if (gold > std::numeric_limits<std::uint32_t>::max()) {
                throw std::runtime_error("Gold amount exceeds the save field size");
            }
            const auto movement = direction == "deposit" ? bettermule::GoldDirection::deposit
                                                         : bettermule::GoldDirection::withdraw;
            const auto save = readSave(file);
            const bool character = file.extension() == ".d2s";
            if (character && tab != "wallet" && tab != "personal-stash") {
                throw std::runtime_error("Choose wallet or personal-stash for a character save");
            }
            const auto result = character
                ? bettermule::transferCharacterGold(archive, save, file.filename(), tab == "wallet"
                    ? bettermule::CharacterGoldSlot::wallet : bettermule::CharacterGoldSlot::personalStash,
                    static_cast<std::uint32_t>(gold), movement)
                : bettermule::transferSharedGold(archive, save, file.filename(), parseNumber(tab.string()),
                    static_cast<std::uint32_t>(gold), movement);
            std::cout << "batch=" << result.batch << " balance=" << result.balance
                      << (character ? " character_gold=" : " stash_gold=") << result.saveGold
                      << " repeated=" << std::boolalpha << result.repeated << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Gold bank failed: " << error.what() << '\n';
        return 1;
    }
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[])
#else
int main(int argc, char* argv[])
#endif
{
    const fs::path operation = argc > 1 ? fs::path{argv[1]} : fs::path{};
    if (argc == 11 && operation == "--move-batch" && fs::path(argv[9]) == "--tables") {
        try {
            using bettermule::CharacterDestination;
            const auto source = fs::path(argv[3]).string(), dest = fs::path(argv[7]).string();
            auto page = CharacterDestination::inventory;
            std::size_t tab = 0;
            if (dest == "cube") page = CharacterDestination::cube;
            else if (dest == "personal-stash") page = CharacterDestination::personalStash;
            else if (dest != "inventory") tab = parseNumber(dest);
            const auto plan = bettermule::planDirectMove(argv[2], source == "character" ? 0 : parseNumber(source),
                parseIndexes(fs::path(argv[4]).string()), parseNumber(fs::path(argv[5]).string()), argv[6], tab,
                page, bettermule::GameTables::fromDirectory(argv[10]));
            for (const auto& p : plan.preview.incoming)
                std::cout << p.code << " x=" << p.x << " y=" << p.y << '\n';
            for (const auto& s : plan.preview.stacks)
                std::cout << s.code << " before=" << s.before << " after=" << s.before + s.added << '\n';
            if (fs::path(argv[8]) != "--preview") plan.publish(argv[8]);
            return 0;
        } catch (const std::exception& error) {
            std::cerr << "Move failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc == 2 && !operation.native().starts_with(fs::path{"--"}.native())) {
        return inspect(argv[1], false);
    }
    if (argc == 3 && operation == "--items") {
        return inspect(argv[2], true);
    }
    if (argc == 5 && operation == "--items" && fs::path{argv[3]} == "--tables") {
        return inspect(argv[2], true, argv[4]);
    }
    if (argc == 3 && operation == "--character-gear") return inspect(argv[2], false, {}, true);
    if (argc == 5 && operation == "--character-gear" && fs::path{argv[3]} == "--tables") {
        return inspect(argv[2], false, argv[4], true);
    }
    if (argc == 8 && operation == "--transfer") {
        return transfer(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
    }
    if (argc == 10 && operation == "--transfer" && fs::path{argv[8]} == "--tables") {
        return transfer(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[9]);
    }
    if (argc == 5 && operation == "--archive-deposit") {
        return archiveDeposit(argv[2], argv[3], argv[4]);
    }
    if (argc == 7 && operation == "--archive-deposit" && fs::path{argv[5]} == "--tables") {
        return archiveDeposit(argv[2], argv[3], argv[4], argv[6]);
    }
    if (operation == "--archive-deposit-shared") {
        if (argc == 6) return archiveDeposit(argv[2], argv[3], argv[5], {}, argv[4]);
        if (argc == 8 && fs::path{argv[6]} == "--tables") {
            return archiveDeposit(argv[2], argv[3], argv[5], argv[7], argv[4]);
        }
    }
    if (argc == 9 && operation == "--archive-deposit-stack" && fs::path{argv[7]} == "--tables") {
        return archiveDeposit(argv[2], argv[3], argv[5], argv[8], argv[4], argv[6]);
    }
    if (argc == 7 && (operation == "--archive-import-gomule" || operation == "--archive-preview-gomule") &&
        fs::path{argv[5]} == "--tables") {
        return archiveImportGoMule(argv[2], argv[3], argv[4], argv[6], operation == "--archive-preview-gomule");
    }
    if (argc >= 3 && operation == "--archive-list") {
        return archiveList(argv[2], std::vector<fs::path>(argv + 3, argv + argc));
    }
    if (argc == 3 && operation == "--archive-categories") {
        return archiveCategories(argv[2]);
    }
    if ((operation == "--archive-set-rules" || operation == "--archive-preview-rules") &&
        (argc == 4 || (argc == 6 && fs::path{argv[4]} == "--tables"))) {
        return archiveSetRules(argv[2], argv[3], argc == 6 ? fs::path{argv[5]} : fs::path{},
                               operation == "--archive-preview-rules");
    }
    if (argc == 5 && operation == "--archive-export") {
        return archiveExport(argv[2], argv[3], argv[4]);
    }
    if (argc == 4 && operation == "--archive-backup") {
        try {
            const auto copy = bettermule::backupArchive(argv[2], argv[3]).u8string();
            std::cout << "Backed up archive to " << std::string{copy.begin(), copy.end()} << '\n';
            return 0;
        } catch (const std::exception& error) {
            std::cerr << "Archive backup failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc == 4 && operation == "--archive-gold-balance") {
        return archiveGold("balance", argv[2], argv[3]);
    }
    if (argc == 5 && operation == "--archive-export-gold") {
        return archiveGold("export", argv[2], argv[3], argv[4]);
    }
    if (argc == 7 && operation == "--archive-gold-transfer") {
        return archiveGold("transfer", argv[2], argv[3], argv[4], argv[5], argv[6]);
    }
    if (operation == "--archive-withdraw" || operation == "--archive-withdraw-shared" ||
        operation == "--archive-preview-withdrawal" || operation == "--archive-preview-withdrawal-shared") {
        const bool shared = operation == "--archive-withdraw-shared" || operation == "--archive-preview-withdrawal-shared";
        const bool preview = operation == "--archive-preview-withdrawal" || operation == "--archive-preview-withdrawal-shared";
        if (argc == 6) {
            return archiveWithdraw(shared, preview, argv[2], argv[3], argv[4], argv[5]);
        }
        if (argc == 8 && fs::path{argv[6]} == "--tables") {
            return archiveWithdraw(shared, preview, argv[2], argv[3], argv[4], argv[5], argv[7]);
        }
    }
    if (argc == 5 && operation == "--archive-export-withdrawal") {
        return archiveExport(argv[2], argv[3], argv[4], true);
    }
    std::cerr << "Usage: bettermule-inspect <save.d2s|stash.d2i>\n"
                 "       bettermule-inspect --items <save.d2s|stash.d2i> [--tables <directory>]\n"
                 "       bettermule-inspect --character-gear <save.d2s> [--tables <directory>]\n"
                 "       bettermule-inspect --transfer <to-stash|to-character|to-personal-stash> "
                 "<character.d2s> <stash.d2i> <tab> <item> <new-directory> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-deposit <archive> <character.d2s> "
                 "<item-indexes> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-deposit-shared <archive> <stash.d2i> "
                 "<tab> <item-indexes> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-deposit-stack <archive> <stash.d2i> "
                 "<tab> <item-index> <quantity> --tables <directory>\n"
                 "       bettermule-inspect --archive-import-gomule <archive> <stash.d2x|directory> "
                 "<expansion-sc|expansion-hc|warlock-sc|warlock-hc> --tables <directory>\n"
                 "       bettermule-inspect --archive-preview-gomule <archive> <stash.d2x|directory> "
                 "<expansion-sc|expansion-hc|warlock-sc|warlock-hc> --tables <directory>\n"
                 "       bettermule-inspect --archive-set-rules <archive> <rules.txt> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-preview-rules <archive> <rules.txt> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-categories <archive>\n"
                 "       bettermule-inspect --archive-list <archive> [--category <name>] [--item-version <99|105>] "
                 "[--property <key> [--min <integer>] [--max <integer>] --tables <directory>]\n"
                 "       bettermule-inspect --move-batch <source> <character|tab> <indexes> <quantity> "
                 "<target> <inventory|personal-stash|cube|tab> <--preview|new-directory> --tables <directory>\n"
                 "       bettermule-inspect --archive-export <archive> <batch> <new-directory>\n"
                 "       bettermule-inspect --archive-backup <archive> <new-directory>\n"
                 "       bettermule-inspect --archive-gold-balance <archive> <stash-filename.d2i|character.d2s>\n"
                 "       bettermule-inspect --archive-gold-transfer <archive> <stash.d2i|character.d2s> "
                 "<tab|wallet|personal-stash> <deposit|withdraw> <amount>\n"
                 "       bettermule-inspect --archive-export-gold <archive> <batch> <new-directory>\n"
                 "       bettermule-inspect --archive-withdraw <archive> <character.d2s> "
                 "<inventory|personal-stash|cube> <item-ids> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-withdraw-shared <archive> <stash.d2i> "
                 "<tab> <item-ids> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-preview-withdrawal <archive> <character.d2s> "
                 "<inventory|personal-stash|cube> <item-ids> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-preview-withdrawal-shared <archive> <stash.d2i> "
                 "<tab> <item-ids> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-export-withdrawal "
                 "<archive> <batch> <new-directory>\n";
    return 2;
}
