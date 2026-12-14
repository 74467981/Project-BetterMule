// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "game_tables.hpp"

namespace bettermule::desktop {

std::unordered_map<std::string, std::string> readJsonPairs(std::string_view json, const char* sql);

class GameArchive {
public:
    explicit GameArchive(const std::filesystem::path& directory);
    std::string read(const std::string& path, unsigned maxBytes) const;

private:
    struct Close {
        void operator()(void* handle) const;
    };
    std::unique_ptr<void, Close> handle_;
};

// An explicit path may point to a D2R installation or a matching set of exported tables.
GameTables loadGameTables(const std::filesystem::path& directory, unsigned version = 105,
                          std::filesystem::path* sourceInstallation = nullptr);

// Artwork discovery can use an installation independently of the selected tables.
std::vector<std::filesystem::path> gameArtworkLocations();

// Archive choices are independent of stock game installation discovery.
std::filesystem::path readArchiveDataLocation(unsigned version);
bool saveArchiveDataLocation(unsigned version, const std::filesystem::path& location);

} // namespace bettermule::desktop
