// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "game_tables.hpp"

namespace bettermule::desktop {

// An explicit path may point to a D2R installation or a matching set of exported tables.
GameTables loadGameTables(const std::filesystem::path& directory, unsigned version = 105);

} // namespace bettermule::desktop
