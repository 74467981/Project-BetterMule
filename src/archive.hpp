// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "transfer.hpp"

#include <filesystem>

namespace bettermule {

struct ArchiveBatch {
    std::int64_t batch;
    std::size_t count;
    bool repeated;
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

ArchiveBatch depositCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                     const std::filesystem::path& filename,
                                     std::vector<std::size_t> indices, const GameTables* tables);
ArchiveBatch importGoMuleItems(const std::filesystem::path& archive, SaveBytes stash,
                              const std::filesystem::path& source, CharacterProfile profile,
                              const GameTables& tables);
ArchiveBatch withdrawCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                    const std::filesystem::path& filename,
                                    CharacterDestination destination,
                                    std::vector<std::size_t> ids, const GameTables* tables);
ArchiveBatch withdrawSharedItems(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::vector<std::size_t> ids, const GameTables* tables);
std::vector<ArchiveEntry> listArchive(const std::filesystem::path& archive);
ArchiveExport readArchiveExport(const std::filesystem::path& archive, std::int64_t batch);
ArchiveExport readWithdrawalExport(const std::filesystem::path& archive, std::int64_t batch);

} // namespace bettermule
