// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "save_format.hpp"

#include <filesystem>

namespace bettermule {

struct ArchiveDeposit {
    std::int64_t batch;
    std::size_t count;
    bool alreadyStored;
};

struct ArchiveEntry {
    std::int64_t id;
    std::int64_t batch;
    std::size_t sourceIndex;
    std::string code;
    unsigned quality;
    unsigned level;
};

struct ArchiveExport {
    std::filesystem::path filename;
    SaveBuffer character;
};

ArchiveDeposit depositCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                     const std::filesystem::path& filename,
                                     std::vector<std::size_t> indices, const GameTables* tables);
std::vector<ArchiveEntry> listArchive(const std::filesystem::path& archive);
ArchiveExport readArchiveExport(const std::filesystem::path& archive, std::int64_t batch);

} // namespace bettermule
