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
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

namespace fs = std::filesystem;
using bettermule::SaveBuffer;
using bettermule::SaveBytes;

SaveBuffer readSave(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        throw std::runtime_error("Cannot open save file");
    }

    constexpr std::streamoff maxBytes = 32 * 1024 * 1024;
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > maxBytes) {
        throw std::runtime_error("Save file is empty, unreadable, or exceeds 32 MiB");
    }

    SaveBuffer bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), size)) {
        throw std::runtime_error("Cannot read complete save file");
    }
    return bytes;
}

void printRecord(const bettermule::ItemRecord& item, std::size_t index, unsigned depth,
                 const bettermule::GameTables* tables)
{
    const std::string indent(2 + 2 * depth, ' ');
    std::cout << indent << "item code=" << item.code << " mode=" << item.mode
              << " page_id=" << item.page << " x=" << item.x << " y=" << item.y
              << " index=" << index;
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
                constexpr auto headerSize = bettermule::stashHeaderSize;
                printItems(bettermule::readStashItems(
                    bytes.subspan(tab.offset + headerSize, tab.size - headerSize), tab.version,
                    tables), tables);
            } catch (const std::runtime_error& error) {
                throw std::runtime_error("Stash tab " + std::to_string(tabNumber) + ": " +
                                         error.what());
            }
        }
    }
}

int inspect(const fs::path& path, bool showItems, const fs::path& tableDirectory = {})
{
    try {
        std::optional<bettermule::GameTables> data;
        if (!tableDirectory.empty()) {
            data.emplace(bettermule::GameTables::fromDirectory(tableDirectory));
        }
        const auto* tables = data ? &*data : nullptr;
        const auto extension = path.extension();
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

void writeSave(const fs::path& path, SaveBytes bytes)
{
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) {
        throw std::runtime_error("Could not write an output save");
    }
}

struct SaveCopy {
    fs::path filename;
    SaveBytes bytes;
};

void publishCopies(const fs::path& output, std::span<const SaveCopy> copies)
{
    const auto staging = output / ".pending";
    if (!fs::create_directory(output)) {
        throw std::runtime_error("Output directory already exists");
    }
    try {
        fs::create_directory(staging);
        for (const auto& copy : copies) {
            writeSave(staging / copy.filename, copy.bytes);
        }
        fs::rename(staging, output / "saves");
    } catch (...) {
        std::error_code cleanupError;
        for (const auto& copy : copies) {
            fs::remove(staging / copy.filename, cleanupError);
        }
        fs::remove(staging, cleanupError);
        fs::remove(output, cleanupError);
        throw;
    }
}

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

int archiveDeposit(const fs::path& archive, const fs::path& character, const fs::path& selection,
                   const fs::path& tableDirectory = {})
{
    try {
        std::optional<bettermule::GameTables> data;
        if (!tableDirectory.empty()) {
            data.emplace(bettermule::GameTables::fromDirectory(tableDirectory));
        }
        const auto result = bettermule::depositCharacterItems(
            archive, readSave(character), character.filename(), parseIndexes(selection.string()),
            data ? &*data : nullptr);
        std::cout << "batch=" << result.batch << " deposited=" << result.count
                  << " already_stored=" << std::boolalpha << result.repeated << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archive deposit failed: " << error.what() << '\n';
        return 1;
    }
}

int archiveWithdraw(bool shared, const fs::path& archive, const fs::path& save,
                    const fs::path& container, const fs::path& selection,
                    const fs::path& tableDirectory = {})
{
    using bettermule::CharacterDestination;
    try {
        if (!shared && container != "inventory" && container != "personal-stash") {
            throw std::runtime_error("Destination must be inventory or personal-stash");
        }
        std::optional<bettermule::GameTables> data;
        if (!tableDirectory.empty()) {
            data.emplace(bettermule::GameTables::fromDirectory(tableDirectory));
        }
        const auto destination = container == "inventory" ? CharacterDestination::inventory
                                                           : CharacterDestination::personalStash;
        auto ids = parseIndexes(selection.string());
        const auto bytes = readSave(save);
        const auto* tables = data ? &*data : nullptr;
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
                        const fs::path& profileName, const fs::path& tableDirectory)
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
        const auto isGoMule = [](const fs::path& path) {
            auto extension = path.extension().string();
            std::ranges::transform(extension, extension.begin(),
                                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return extension == ".d2x";
        };
        std::vector<fs::path> stashes;
        if (fs::is_directory(source)) {
            for (const auto& entry : fs::directory_iterator(source)) {
                if (fs::is_regular_file(entry.symlink_status()) && isGoMule(entry.path())) {
                    stashes.push_back(entry.path());
                }
            }
        } else if (isGoMule(source) && fs::is_regular_file(source)) {
            stashes.push_back(source);
        }
        if (stashes.empty()) {
            throw std::runtime_error("No GoMule .d2x files found");
        }
        std::ranges::sort(stashes);
        std::size_t imported = 0;
        std::size_t repeated = 0;
        std::size_t empty = 0;
        std::size_t failed = 0;
        for (const auto& stash : stashes) {
            const auto filename = stash.filename().u8string();
            const std::string name(filename.begin(), filename.end());
            try {
                const auto result = bettermule::importGoMuleItems(
                    archive, readSave(stash), stash, profile, tables);
                std::cout << name << ": ";
                if (result.count == 0) {
                    ++empty;
                    std::cout << "empty\n";
                } else {
                    imported += result.repeated ? 0 : result.count;
                    repeated += result.repeated;
                    std::cout << "batch=" << result.batch << " items=" << result.count
                              << " already_imported=" << std::boolalpha << result.repeated << '\n';
                }
            } catch (const std::exception& error) {
                ++failed;
                std::cerr << name << ": " << error.what() << '\n';
            }
        }
        std::cout << "files=" << stashes.size() << " imported_items=" << imported
                  << " repeated_files=" << repeated << " empty_files=" << empty
                  << " failed_files=" << failed << '\n';
        return failed == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "GoMule import failed: " << error.what() << '\n';
        return 1;
    }
}

std::string_view trimRuleSpace(std::string_view text)
{
    const auto start = text.find_first_not_of(" \t\r");
    if (start == text.npos) {
        return {};
    }
    return text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
}

unsigned parseItemLevel(std::string_view text)
{
    unsigned level = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, level);
    if (parsed.ec != std::errc{} || parsed.ptr != end || level > 127) {
        throw std::runtime_error("Item level must be an integer from 0 to 127");
    }
    return level;
}

unsigned parseQuality(std::string_view text)
{
    constexpr std::array<std::string_view, 9> qualities{
        "low", "normal", "superior", "magic", "set", "rare", "unique", "crafted", "tempered"
    };
    const auto found = std::ranges::find(qualities, text);
    if (found == qualities.end()) {
        throw std::runtime_error("Unknown item quality: " + std::string{text});
    }
    return static_cast<unsigned>(found - qualities.begin() + 1);
}

bettermule::ArchiveRule parseArchiveRule(std::string_view line)
{
    const auto separator = line.find('|');
    if (separator == line.npos || trimRuleSpace(line.substr(0, separator)).empty()) {
        throw std::runtime_error("Expected a category followed by | and its conditions");
    }
    bettermule::ArchiveRule rule;
    rule.category = trimRuleSpace(line.substr(0, separator));
    const auto conditions = trimRuleSpace(line.substr(separator + 1));
    if (conditions == "*") {
        return rule;
    }
    if (conditions.empty()) {
        throw std::runtime_error("Expected a condition or *");
    }

    std::istringstream tokens{std::string{conditions}};
    std::unordered_set<std::string> seen;
    for (std::string token; tokens >> token;) {
        const auto equals = token.find('=');
        if (equals == token.npos || equals == 0 || equals + 1 == token.size()) {
            throw std::runtime_error("Expected a key=value condition");
        }
        const auto key = token.substr(0, equals);
        const auto value = std::string_view{token}.substr(equals + 1);
        if (!seen.insert(key).second) {
            throw std::runtime_error("Repeated condition: " + key);
        }
        if (key == "type") {
            rule.type = value;
        } else if (key == "code") {
            rule.code = value;
        } else if (key == "quality") {
            rule.quality = parseQuality(value);
        } else if (key == "min_level") {
            rule.minLevel = parseItemLevel(value);
        } else if (key == "max_level") {
            rule.maxLevel = parseItemLevel(value);
        } else {
            throw std::runtime_error("Unknown condition: " + key);
        }
    }
    return rule;
}

int archiveSetRules(const fs::path& archive, const fs::path& rulesPath, const fs::path& tableDirectory)
{
    try {
        std::ifstream input(rulesPath, std::ios::binary);
        if (!input) {
            throw std::runtime_error("Cannot open rules file");
        }
        std::vector<bettermule::ArchiveRule> rules;
        unsigned lineNumber = 0;
        for (std::string line; std::getline(input, line);) {
            std::string_view text = line;
            if (++lineNumber == 1 && text.starts_with("\xef\xbb\xbf")) {
                text.remove_prefix(3);
            }
            text = trimRuleSpace(text);
            if (!text.empty() && !text.starts_with('#')) {
                try {
                    rules.push_back(parseArchiveRule(text));
                } catch (const std::exception& error) {
                    throw std::runtime_error("Rules line " + std::to_string(lineNumber) + ": " + error.what());
                }
            }
        }
        if (input.bad()) {
            throw std::runtime_error("Cannot read complete rules file");
        }
        bettermule::setArchiveRules(archive, rules, bettermule::GameTables::fromDirectory(tableDirectory));
        std::cout << "rules=" << rules.size() << '\n';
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

int archiveList(const fs::path& archive, const fs::path& categoryName = {})
{
    try {
        const auto category = categoryName.u8string();
        const auto entries = bettermule::listArchive(archive, std::string(category.begin(), category.end()));
        std::cout << "archive items=" << entries.size() << '\n';
        for (const auto& entry : entries) {
            std::cout << "id=" << entry.id << " batch=" << entry.batch
                      << " source_index=" << entry.sourceIndex << " code=" << entry.code
                      << " quality=" << entry.quality << " level=" << entry.level
                      << " category=" << std::quoted(entry.category) << '\n';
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

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[])
#else
int main(int argc, char* argv[])
#endif
{
    const fs::path operation = argc > 1 ? fs::path{argv[1]} : fs::path{};
    if (argc == 2 && !operation.native().starts_with(fs::path{"--"}.native())) {
        return inspect(argv[1], false);
    }
    if (argc == 3 && operation == "--items") {
        return inspect(argv[2], true);
    }
    if (argc == 5 && operation == "--items" && fs::path{argv[3]} == "--tables") {
        return inspect(argv[2], true, argv[4]);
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
    if (argc == 7 && operation == "--archive-import-gomule" && fs::path{argv[5]} == "--tables") {
        return archiveImportGoMule(argv[2], argv[3], argv[4], argv[6]);
    }
    if (argc == 3 && operation == "--archive-list") {
        return archiveList(argv[2]);
    }
    if (argc == 5 && operation == "--archive-list" && fs::path{argv[3]} == "--category") {
        return archiveList(argv[2], argv[4]);
    }
    if (argc == 3 && operation == "--archive-categories") {
        return archiveCategories(argv[2]);
    }
    if (argc == 6 && operation == "--archive-set-rules" && fs::path{argv[4]} == "--tables") {
        return archiveSetRules(argv[2], argv[3], argv[5]);
    }
    if (argc == 5 && operation == "--archive-export") {
        return archiveExport(argv[2], argv[3], argv[4]);
    }
    if (operation == "--archive-withdraw" || operation == "--archive-withdraw-shared") {
        const bool shared = operation == "--archive-withdraw-shared";
        if (argc == 6) {
            return archiveWithdraw(shared, argv[2], argv[3], argv[4], argv[5]);
        }
        if (argc == 8 && fs::path{argv[6]} == "--tables") {
            return archiveWithdraw(shared, argv[2], argv[3], argv[4], argv[5], argv[7]);
        }
    }
    if (argc == 5 && operation == "--archive-export-withdrawal") {
        return archiveExport(argv[2], argv[3], argv[4], true);
    }
    std::cerr << "Usage: bettermule-inspect <save.d2s|stash.d2i>\n"
                 "       bettermule-inspect --items <save.d2s|stash.d2i> [--tables <directory>]\n"
                 "       bettermule-inspect --transfer <to-stash|to-character|to-personal-stash> "
                 "<character.d2s> <stash.d2i> <tab> <item> <new-directory> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-deposit <archive> <character.d2s> "
                 "<item-indexes> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-import-gomule <archive> <stash.d2x|directory> "
                 "<expansion-sc|expansion-hc|warlock-sc|warlock-hc> --tables <directory>\n"
                 "       bettermule-inspect --archive-set-rules <archive> <rules.txt> --tables <directory>\n"
                 "       bettermule-inspect --archive-categories <archive>\n"
                 "       bettermule-inspect --archive-list <archive> [--category <name>]\n"
                 "       bettermule-inspect --archive-export <archive> <batch> <new-directory>\n"
                 "       bettermule-inspect --archive-withdraw <archive> <character.d2s> "
                 "<inventory|personal-stash> <item-ids> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-withdraw-shared <archive> <stash.d2i> "
                 "<tab> <item-ids> [--tables <directory>]\n"
                 "       bettermule-inspect --archive-export-withdrawal "
                 "<archive> <batch> <new-directory>\n";
    return 2;
}
