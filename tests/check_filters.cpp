// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive.hpp"
#include "game_tables.hpp"

#include <cassert>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace bettermule;

template<typename Action>
void expectError(Action action)
{
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Expected filter change to be rejected");
}

int main()
{
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() /
        ("BetterMule-filters-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) return 1;
    const auto db = root / "collection.sqlite3";
    setArchiveRules(db, {}, GameTables{});
    const auto original = readSave(db);
    assert(readArchiveFilters(db).empty());
    assert(readSave(db) == original);

    const ArchiveFilter rings{"Кольца 'маг'", "Rings", "rin", 5,
        {{"fireresist", 25, {}}, {"item_fastercastrate", 10, 10}, {"maxhp", {}, 30}}};
    const std::vector<ItemProperty> props{{"maxhp", 12}, {"maxhp", 31}, {"item_fastercastrate", 10},
                                          {"fireresist", 25}};
    assert(matchRanges(props, rings.ranges) == 12);
    assert(!matchRanges(std::span{props}.first(3), rings.ranges));
    changeArchiveFilter(db, rings.name, nullptr, &rings);
    const auto stored = readArchiveFilters(db);
    assert(stored.size() == 1 && stored.front() == rings);
    assert(matchRanges(props, stored.front().ranges) == 12);
    expectError([&] { changeArchiveFilter(db, rings.name, nullptr, &rings); });

    auto updated = rings;
    updated.ranges.front().minimum = 26;
    changeArchiveFilter(db, rings.name, &rings, &updated);
    expectError([&] { changeArchiveFilter(db, rings.name, &rings, nullptr); });
    expectError([&] { changeArchiveFilter(db, rings.name, &rings, &rings); });
    auto invalid = updated;
    invalid.ranges.front().maximum = -1;
    expectError([&] { changeArchiveFilter(db, rings.name, &updated, &invalid); });
    assert(readArchiveFilters(db).at(0) == updated);
    assert(!matchRanges(props, updated.ranges));

    const ArchiveFilter plain{"All", "", "", 0, {}};
    changeArchiveFilter(db, plain.name, nullptr, &plain);
    const auto backup = backupArchive(db, root / "backup");
    changeArchiveFilter(db, rings.name, &updated, nullptr);
    assert(readArchiveFilters(db) == std::vector{plain});
    assert(readArchiveFilters(backup) == (std::vector{plain, updated}));
    fs::remove(backup);
    fs::remove(root / "backup");
    fs::remove(db);
    fs::remove(root);
    std::cout << "Saved filter checks passed\n";
}
