// SPDX-License-Identifier: GPL-3.0-or-later

#include "game_tables.hpp"
#include "transfer.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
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

std::size_t parseNumber(const fs::path& argument)
{
    const auto value = argument.string();
    std::size_t number = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end || number == 0) {
        throw std::runtime_error("Tab and item numbers must be positive integers");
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

void publishCopies(const fs::path& output, const fs::path& characterName,
                   const fs::path& stashName, const bettermule::TransferResult& result)
{
    const auto staging = output / ".pending";
    const auto character = staging / characterName;
    const auto stash = staging / stashName;
    if (!fs::create_directory(output)) {
        throw std::runtime_error("Output directory already exists");
    }
    try {
        fs::create_directory(staging);
        writeSave(character, result.character);
        writeSave(stash, result.stash);
        fs::rename(staging, output / "saves");
    } catch (...) {
        std::error_code cleanupError;
        fs::remove(character, cleanupError);
        fs::remove(stash, cleanupError);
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
        const auto tabNumber = parseNumber(tab);
        const auto itemNumber = parseNumber(item);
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
        publishCopies(output, characterPath.filename(), stashPath.filename(), result);
        std::cout << "Transferred " << result.itemCode
                  << " into the new save pair in the output directory's saves folder\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Transfer failed: " << error.what() << '\n';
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
    if (argc == 2 && fs::path{argv[1]} != "--items" && fs::path{argv[1]} != "--transfer") {
        return inspect(argv[1], false);
    }
    if (argc == 3 && fs::path{argv[1]} == "--items") {
        return inspect(argv[2], true);
    }
    if (argc == 5 && fs::path{argv[1]} == "--items" && fs::path{argv[3]} == "--tables") {
        return inspect(argv[2], true, argv[4]);
    }
    if (argc == 8 && fs::path{argv[1]} == "--transfer") {
        return transfer(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
    }
    if (argc == 10 && fs::path{argv[1]} == "--transfer" && fs::path{argv[8]} == "--tables") {
        return transfer(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7], argv[9]);
    }
    std::cerr << "Usage: bettermule-inspect <save.d2s|stash.d2i>\n"
                 "       bettermule-inspect --items <save.d2s|stash.d2i> [--tables <directory>]\n"
                 "       bettermule-inspect --transfer <to-stash|to-character|to-personal-stash> "
                 "<character.d2s> <stash.d2i> <tab> <item> <new-directory> [--tables <directory>]\n";
    return 2;
}
