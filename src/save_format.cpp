// SPDX-License-Identifier: GPL-3.0-or-later

#include "save_format.hpp"

#include <bit>
#include <fstream>
#include <stdexcept>

namespace bettermule {
namespace {

constexpr std::uint32_t saveMagic = 0xaa55aa55;
constexpr std::size_t characterHeaderSize = 16;
constexpr std::size_t characterSizeOffset = 8;
constexpr std::size_t checksumOffset = 12;
constexpr std::size_t stashGoldOffset = 12;
constexpr std::uint32_t sharedGoldLimit = 2'500'000;

} // namespace

SaveBuffer readSave(const std::filesystem::path& path)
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

void publishCopies(const std::filesystem::path& output, std::span<const SaveCopy> copies)
{
    namespace fs = std::filesystem;
    const auto staging = output / ".pending";
    if (!fs::create_directory(output)) {
        throw std::runtime_error("Output directory already exists");
    }
    try {
        fs::create_directory(staging);
        for (const auto& copy : copies) {
            if (fs::exists(staging / copy.filename)) throw std::runtime_error("Duplicate export filename");
            std::ofstream file(staging / copy.filename, std::ios::binary);
            file.write(reinterpret_cast<const char*>(copy.bytes.data()),
                       static_cast<std::streamsize>(copy.bytes.size()));
            file.close();
            if (!file) throw std::runtime_error("Could not write an output save");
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

std::uint32_t saveChecksum(SaveBytes bytes, std::size_t offset)
{
    std::uint32_t checksum = 0;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        const auto value = index >= offset && index - offset < 4
            ? 0u : bytes[index];
        checksum = std::rotl(checksum, 1) + value;
    }
    return checksum;
}

std::uint32_t readLittleEndian(SaveBytes bytes)
{
    std::uint32_t value = 0;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        value |= std::uint32_t{bytes[index]} << (8 * index);
    }
    return value;
}

void writeLittleEndian(std::span<std::uint8_t> bytes, std::uint32_t value)
{
    for (auto& byte : bytes) {
        byte = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}

unsigned validateCharacterHeader(SaveBytes bytes)
{
    if (bytes.size() < characterHeaderSize) {
        throw std::runtime_error("Truncated character header");
    }
    if (readLittleEndian(bytes.subspan(0, 4)) != saveMagic) {
        throw std::runtime_error("Invalid character signature");
    }
    if (readLittleEndian(bytes.subspan(characterSizeOffset, 4)) != bytes.size()) {
        throw std::runtime_error("Character size field does not match the file");
    }
    if (saveChecksum(bytes, checksumOffset) != readLittleEndian(bytes.subspan(checksumOffset, 4))) {
        throw std::runtime_error("Character checksum mismatch");
    }
    return readLittleEndian(bytes.subspan(4, 4));
}

CharacterProfile offlineCharacterProfile(SaveBytes bytes)
{
    constexpr std::size_t eraOffset = 248;
    if (validateCharacterHeader(bytes) != 105 || bytes.size() <= eraOffset) {
        throw std::runtime_error("Transfer requires a v105 offline character");
    }
    const auto flags = readLittleEndian(bytes.subspan(20, 4));
    if ((flags & 0x02) != 0) {
        throw std::runtime_error("Realm characters are unsupported");
    }
    const auto era = bytes[eraOffset];
    if (era != 2 && era != 3) {
        throw std::runtime_error("Transfer requires an Expansion or Warlock character");
    }
    return {era, (flags & 0x04) != 0};
}

void updateCharacterHeader(SaveBuffer& bytes)
{
    auto fields = std::span{bytes};
    writeLittleEndian(fields.subspan(characterSizeOffset, 4),
                      static_cast<std::uint32_t>(bytes.size()));
    writeLittleEndian(fields.subspan(checksumOffset, 4), saveChecksum(bytes, checksumOffset));
}

std::vector<StashTab> readStashTabs(SaveBytes bytes)
{
    std::vector<StashTab> tabs;
    for (std::size_t offset = 0; offset < bytes.size();) {
        const auto tab = bytes.subspan(offset);
        const auto context = "Stash tab " + std::to_string(tabs.size() + 1) + ": ";
        if (tab.size() < stashHeaderSize) {
            throw std::runtime_error(context + "truncated header");
        }
        if (readLittleEndian(tab.subspan(0, 4)) != saveMagic) {
            throw std::runtime_error(context + "invalid signature");
        }
        const auto format = readLittleEndian(tab.subspan(4, 4));
        if (format != 1 && format != 2) {
            throw std::runtime_error(context + "unsupported stash format");
        }
        const auto size = readLittleEndian(tab.subspan(16, 2));
        if (size <= stashHeaderSize || size > tab.size()) {
            throw std::runtime_error(context + "invalid size");
        }
        tabs.push_back({
            .offset = offset,
            .size = size,
            .format = format,
            .version = readLittleEndian(tab.subspan(8, 4)),
            .type = format == 1 ? 0u : tab[20],
            .withdrawOnly = readLittleEndian(tab.subspan(24, 4)) != 0,
        });
        offset += size;
    }
    return tabs;
}

SaveBytes stashTabContents(SaveBytes bytes, const StashTab& tab)
{
    return bytes.subspan(tab.offset + stashHeaderSize, tab.size - stashHeaderSize);
}

std::vector<SharedGoldTab> readSharedGoldTabs(SaveBytes bytes)
{
    const auto tabs = readStashTabs(bytes);
    std::uint64_t modernGold = 0;
    for (const auto& tab : tabs) {
        if (tab.format == 2 && tab.version == 105 && tab.type == 0 && !tab.withdrawOnly) {
            modernGold += readLittleEndian(bytes.subspan(tab.offset + stashGoldOffset, 4));
        }
    }
    std::vector<SharedGoldTab> result;
    for (std::size_t index = 0; index < tabs.size(); ++index) {
        const auto& tab = tabs[index];
        const bool legacy = tab.format == 1 && tab.version == 99;
        const bool modern = index == 0 && tab.format == 2 && tab.version == 105;
        const auto header = bytes.subspan(tab.offset, stashHeaderSize);
        const auto season = readLittleEndian(header.subspan(18, 2));
        if ((!legacy && !modern) || tab.type != 0 || tab.withdrawOnly || season != 0) continue;
        const auto gold = readLittleEndian(header.subspan(stashGoldOffset, 4));
        const auto total = modern ? modernGold : gold;
        const auto room = total < sharedGoldLimit ? static_cast<std::uint32_t>(sharedGoldLimit - total) : 0u;
        result.push_back({index + 1, tab.offset, gold, room});
    }
    return result;
}

SaveBuffer replaceSharedGold(SaveBytes bytes, const SharedGoldTab& tab, std::uint32_t gold)
{
    SaveBuffer edited(bytes.begin(), bytes.end());
    writeLittleEndian(std::span{edited}.subspan(tab.offset + stashGoldOffset, 4), gold);
    return edited;
}

} // namespace bettermule
