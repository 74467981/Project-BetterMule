// SPDX-License-Identifier: GPL-3.0-or-later

#include <bit>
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
using Bytes = std::span<const std::uint8_t>;

constexpr std::uint32_t saveMagic = 0xaa55aa55;
constexpr std::size_t characterHeaderSize = 16;
constexpr std::size_t stashHeaderSize = 64;

std::uint32_t readLittleEndian(Bytes bytes)
{
    std::uint32_t value = 0;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        value |= std::uint32_t{bytes[index]} << (8 * index);
    }
    return value;
}

std::vector<std::uint8_t> readSave(const fs::path& path)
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

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), size)) {
        throw std::runtime_error("Cannot read complete save file");
    }
    return bytes;
}

void inspectCharacter(Bytes bytes)
{
    if (bytes.size() < characterHeaderSize) {
        throw std::runtime_error("Truncated character header");
    }
    if (readLittleEndian(bytes.subspan(0, 4)) != saveMagic) {
        throw std::runtime_error("Invalid character signature");
    }
    if (readLittleEndian(bytes.subspan(8, 4)) != bytes.size()) {
        throw std::runtime_error("Character size field does not match the file");
    }

    std::uint32_t checksum = 0;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        const auto value = index >= 12 && index < 16 ? 0u : bytes[index];
        checksum = std::rotl(checksum, 1) + value;
    }
    if (checksum != readLittleEndian(bytes.subspan(12, 4))) {
        throw std::runtime_error("Character checksum mismatch");
    }

    std::cout << "character version=" << readLittleEndian(bytes.subspan(4, 4))
              << " bytes=" << bytes.size() << " checksum=valid\n";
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

void inspectSharedStash(Bytes bytes)
{
    std::size_t tabNumber = 0;
    while (!bytes.empty()) {
        ++tabNumber;
        const auto tab = "Stash tab " + std::to_string(tabNumber) + ": ";
        if (bytes.size() < stashHeaderSize) {
            throw std::runtime_error(tab + "truncated header");
        }
        if (readLittleEndian(bytes.subspan(0, 4)) != saveMagic) {
            throw std::runtime_error(tab + "invalid signature");
        }

        const auto format = readLittleEndian(bytes.subspan(4, 4));
        if (format != 1 && format != 2) {
            throw std::runtime_error(tab + "unsupported stash format");
        }
        const auto size = readLittleEndian(bytes.subspan(16, 2));
        if (size <= stashHeaderSize || size > bytes.size()) {
            throw std::runtime_error(tab + "invalid size");
        }

        const auto type = format == 1 ? std::uint8_t{0} : bytes[20];
        const bool withdrawOnly = readLittleEndian(bytes.subspan(24, 4)) != 0;
        std::cout << "stash tab=" << tabNumber << " format=" << format
                  << " version=" << readLittleEndian(bytes.subspan(8, 4))
                  << " type=" << tabTypeName(type) << " type_id=" << unsigned{type}
                  << " bytes=" << size << " withdraw_only=" << std::boolalpha
                  << withdrawOnly << '\n';
        bytes = bytes.subspan(size);
    }
}

int inspect(const fs::path& path)
{
    try {
        const auto extension = path.extension();
        if (extension == ".d2s") {
            inspectCharacter(readSave(path));
        } else if (extension == ".d2i") {
            inspectSharedStash(readSave(path));
        } else {
            throw std::runtime_error("Expected a .d2s or .d2i file");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Inspection failed: " << error.what() << '\n';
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
    if (argc != 2) {
        std::cerr << "Usage: bettermule-inspect <save.d2s|stash.d2i>\n";
        return 2;
    }
    return inspect(argv[1]);
}
