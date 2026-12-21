// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive.hpp"
#include "game_tables.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace bettermule {
namespace {

class Database {
public:
    Database(const std::filesystem::path& path, int flags)
    {
        sqlite3* connection = nullptr;
        const auto name = path.u8string();
        const auto status = sqlite3_open_v2(reinterpret_cast<const char*>(name.c_str()),
                                            &connection, flags, nullptr);
        connection_.reset(connection);
        if (status != SQLITE_OK) {
            throw std::runtime_error(std::string{"Cannot open archive: "} + sqlite3_errstr(status));
        }
        check(sqlite3_busy_timeout(connection, 5000));
        execute("PRAGMA foreign_keys = ON");
    }

    sqlite3* get() const { return connection_.get(); }

    void check(int status) const
    {
        if (status != SQLITE_OK) {
            throw std::runtime_error(std::string{"Archive database: "} + sqlite3_errmsg(get()));
        }
    }

    void execute(const char* sql) const
    {
        check(sqlite3_exec(get(), sql, nullptr, nullptr, nullptr));
    }

private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection_{nullptr, sqlite3_close};
};

class Statement {
public:
    Statement(const Database& database, const char* sql) : database_(database)
    {
        sqlite3_stmt* statement = nullptr;
        const auto status = sqlite3_prepare_v2(database.get(), sql, -1, &statement, nullptr);
        statement_.reset(statement);
        database.check(status);
    }

    void bind(int index, std::int64_t value)
    {
        database_.check(sqlite3_bind_int64(get(), index, value));
    }

    void bind(int index, const std::string& value)
    {
        database_.check(sqlite3_bind_text64(get(), index, value.data(), value.size(),
                                            SQLITE_TRANSIENT, SQLITE_UTF8));
    }

    void bind(int index, SaveBytes value)
    {
        if (value.empty()) {
            database_.check(sqlite3_bind_zeroblob(get(), index, 0));
        } else {
            database_.check(sqlite3_bind_blob64(get(), index, value.data(), value.size(), SQLITE_TRANSIENT));
        }
    }

    bool next()
    {
        const auto status = sqlite3_step(get());
        if (status == SQLITE_ROW) {
            return true;
        }
        if (status != SQLITE_DONE) {
            database_.check(status);
        }
        return false;
    }

    void reset() { database_.check(sqlite3_reset(get())); }
    std::int64_t integer(int column) const { return sqlite3_column_int64(get(), column); }

    std::string string(int column) const
    {
        const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(get(), column));
        if (!value) {
            throw std::runtime_error("Missing text in archive");
        }
        return {value, static_cast<std::size_t>(sqlite3_column_bytes(get(), column))};
    }

    SaveBuffer bytes(int column) const
    {
        const auto* value = static_cast<const std::uint8_t*>(sqlite3_column_blob(get(), column));
        const auto size = sqlite3_column_bytes(get(), column);
        if (!value || size <= 0) {
            throw std::runtime_error("Missing save data in archive");
        }
        return {value, value + size};
    }

private:
    sqlite3_stmt* get() const { return statement_.get(); }
    const Database& database_;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement_{nullptr, sqlite3_finalize};
};

class Transaction {
public:
    explicit Transaction(const Database& database) : database_(database)
    {
        database_.execute("BEGIN IMMEDIATE");
    }

    ~Transaction()
    {
        if (sqlite3_get_autocommit(database_.get()) == 0) {
            sqlite3_exec(database_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        }
    }

    void commit() { database_.execute("COMMIT"); }

private:
    const Database& database_;
};

std::int64_t readInteger(const Database& db, const char* sql)
{
    Statement statement(db, sql);
    if (!statement.next()) {
        throw std::runtime_error("Missing archive metadata");
    }
    return statement.integer(0);
}

int checkSchema(const Database& db, bool write)
{
    constexpr int applicationId = 0x424d554c; // BMUL
    const auto identity = readInteger(db, "PRAGMA application_id");
    const auto version = readInteger(db, "PRAGMA user_version");
    constexpr int latestVersion = 10;
    const bool supported = identity == applicationId && version >= 1 && version <= latestVersion;
    if (supported && (!write || version == latestVersion)) {
        return static_cast<int>(version);
    }
    if (!supported && (!write || identity != 0 || version != 0 ||
                       readInteger(db, "SELECT count(*) FROM sqlite_schema") != 0)) {
        throw std::runtime_error("Not a supported BetterMule archive");
    }
    if (version == 0) {
        db.execute(R"sql(
        CREATE TABLE deposits (
            id INTEGER PRIMARY KEY,
            filename TEXT NOT NULL,
            original BLOB NOT NULL UNIQUE,
            edited BLOB NOT NULL,
            selection TEXT NOT NULL,
            era INTEGER NOT NULL,
            hardcore INTEGER NOT NULL
        );
        CREATE TABLE items (
            id INTEGER PRIMARY KEY,
            deposit_id INTEGER NOT NULL REFERENCES deposits(id),
            source_index INTEGER NOT NULL,
            code TEXT NOT NULL,
            quality INTEGER NOT NULL,
            level INTEGER NOT NULL,
            record BLOB NOT NULL,
            UNIQUE(deposit_id, source_index)
        );
        )sql");
        const auto setApplicationId = "PRAGMA application_id = " + std::to_string(applicationId);
        db.execute(setApplicationId.c_str());
    }
    if (version <= 1) {
        db.execute(R"sql(
        CREATE TABLE withdrawals (
            id INTEGER PRIMARY KEY,
            filename TEXT NOT NULL,
            original BLOB NOT NULL UNIQUE,
            edited BLOB NOT NULL,
            selection TEXT NOT NULL,
            destination INTEGER NOT NULL
        );
        CREATE TABLE withdrawn_items (
            item_id INTEGER PRIMARY KEY REFERENCES items(id),
            withdrawal_id INTEGER NOT NULL REFERENCES withdrawals(id)
        );
        )sql");
    }
    if (version <= 2) {
        db.execute("ALTER TABLE withdrawals ADD COLUMN shared INTEGER NOT NULL DEFAULT 0 "
                   "CHECK(shared IN (0, 1))");
    }
    if (version <= 3) {
        db.execute("ALTER TABLE deposits ADD COLUMN gomule INTEGER NOT NULL DEFAULT 0 "
                   "CHECK(gomule IN (0, 1)); "
                   "CREATE UNIQUE INDEX gomule_source ON deposits(selection) WHERE gomule = 1");
    }
    if (version <= 4) db.execute(R"sql(
        CREATE TABLE sorting_rules (
            priority INTEGER PRIMARY KEY,
            category TEXT NOT NULL,
            item_type TEXT NOT NULL,
            code TEXT NOT NULL,
            quality INTEGER NOT NULL,
            min_level INTEGER NOT NULL,
            max_level INTEGER NOT NULL
        );
        CREATE TABLE sorting_item_types (
            item_type TEXT NOT NULL,
            code TEXT NOT NULL,
            PRIMARY KEY (item_type, code)
        ) WITHOUT ROWID;
    )sql");
    if (version <= 5) db.execute(R"sql(
        CREATE TABLE gold_balances (
            era INTEGER NOT NULL,
            hardcore INTEGER NOT NULL,
            balance TEXT NOT NULL,
            PRIMARY KEY (era, hardcore)
        ) WITHOUT ROWID;
        CREATE TABLE gold_transfers (
            id INTEGER PRIMARY KEY,
            filename TEXT NOT NULL,
            original BLOB NOT NULL UNIQUE,
            edited BLOB NOT NULL,
            tab INTEGER NOT NULL,
            amount INTEGER NOT NULL,
            deposit INTEGER NOT NULL CHECK(deposit IN (0, 1))
        );
    )sql");
    if (version <= 7) db.execute("ALTER TABLE deposits ADD COLUMN item_version INTEGER NOT NULL DEFAULT 105 "
                                 "CHECK(item_version IN (99, 105))");
    if (version <= 8) db.execute(R"sql(
        DROP VIEW IF EXISTS sorted_archive;
        ALTER TABLE sorting_rules ADD COLUMN era INTEGER NOT NULL DEFAULT 0 CHECK(era IN (0, 2, 3));
        ALTER TABLE sorting_rules ADD COLUMN hardcore INTEGER NOT NULL DEFAULT 0 CHECK(hardcore IN (0, 1));
        ALTER TABLE sorting_rules ADD COLUMN item_version INTEGER NOT NULL DEFAULT 0 CHECK(item_version IN (0, 99, 105));
        CREATE VIEW sorted_archive AS
            SELECT items.id, deposit_id, source_index, code, quality, level,
                   coalesce((
                       SELECT rule.category FROM sorting_rules AS rule
                       WHERE (rule.code = '' OR rule.code = items.code)
                         AND (rule.quality = 0 OR rule.quality = items.quality)
                         AND items.level BETWEEN rule.min_level AND rule.max_level
                         AND (rule.era = 0 OR (rule.era = deposits.era AND rule.hardcore = deposits.hardcore))
                         AND (rule.item_version = 0 OR rule.item_version = deposits.item_version)
                         AND (rule.item_type = '' OR EXISTS (
                             SELECT 1 FROM sorting_item_types AS type
                             WHERE type.item_type = rule.item_type AND type.code = items.code
                         ))
                       ORDER BY rule.priority LIMIT 1
                   ), 'Unsorted') AS category
            FROM items JOIN deposits ON deposits.id = items.deposit_id
            WHERE NOT EXISTS (SELECT 1 FROM withdrawn_items WHERE item_id = items.id);
    )sql");
    db.execute(R"sql(
        CREATE TABLE sorting_rule_text (
            id INTEGER PRIMARY KEY CHECK(id = 1),
            source TEXT NOT NULL
        );
        PRAGMA user_version = 10;
    )sql");
    return latestVersion;
}

void requireUnusedSnapshot(const Database& db, SaveBytes character, const char* sql)
{
    Statement existing(db, sql);
    existing.bind(1, character);
    if (existing.next()) {
        throw std::runtime_error("This save snapshot was already used. Export the recorded batch first.");
    }
}

SaveBuffer sharedSnapshotKey(SaveBytes stash, CharacterProfile profile)
{
    // Identical shared stashes can belong to different eras and hardcore modes.
    SaveBuffer key{0, 'B', 'M', 'S', static_cast<std::uint8_t>(profile.era),
                   static_cast<std::uint8_t>(profile.hardcore)};
    key.insert(key.end(), stash.begin(), stash.end());
    return key;
}

void requireNoSharedDeposit(const Database& db, SaveBytes stash, CharacterProfile profile)
{
    Statement existing(db, "SELECT 1 FROM deposits WHERE original = ?1 AND era = ?2 AND hardcore = ?3");
    existing.bind(1, stash);
    existing.bind(2, profile.era);
    existing.bind(3, profile.hardcore);
    if (existing.next()) {
        throw std::runtime_error("This save snapshot was already deposited. Export the recorded batch first.");
    }
}
std::string checkedFilename(const std::filesystem::path& filename, bool requireCharacter = true)
{
    const auto utf8 = filename.u8string();
    const std::string result(utf8.begin(), utf8.end());
    if (result.find_first_of("/\\:") != result.npos || result.find('\0') != result.npos) {
        throw std::runtime_error("Invalid save filename");
    }
    if (requireCharacter && filename.extension() != ".d2s") {
        throw std::runtime_error("Expected a character filename ending in .d2s");
    }
    return result;
}

void checkItem(const ItemRecord& item, const GameTables* tables, bool gomule = false)
{
    const bool characterStorage = item.mode == 0 && (item.page == 1 || item.page == 4 || item.page == 5);
    if (!canPlaceArchiveItem(item) || (!gomule && !characterStorage)) {
        throw std::runtime_error("Archive cannot place this item position or stack: " + item.code);
    }
    if (tables) {
        const auto layout = tables->item(item.code);
        if (!layout || layout->questItem || layout->kind == ItemKind::gold || item.code == "ear") {
            throw std::runtime_error("This item type is excluded from archive deposits: " + item.code);
        }
    }
}

std::int64_t insertDeposit(const Database& db, const std::string& filename, SaveBytes snapshot,
                           SaveBytes original, SaveBytes edited, const std::string& selection,
                           CharacterProfile profile, const ItemList& list,
                           const std::vector<std::size_t>& indices, bool gomule, unsigned itemVersion)
{
    Statement deposit(db, "INSERT INTO deposits(filename, original, edited, selection, era, hardcore, gomule, item_version) "
                          "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)");
    deposit.bind(1, filename);
    deposit.bind(2, snapshot);
    deposit.bind(3, edited);
    deposit.bind(4, selection);
    deposit.bind(5, profile.era);
    deposit.bind(6, profile.hardcore);
    deposit.bind(7, gomule);
    deposit.bind(8, itemVersion);
    deposit.next();
    const std::int64_t batch = sqlite3_last_insert_rowid(db.get());

    Statement insert(db, "INSERT INTO items(deposit_id, source_index, code, quality, level, record) "
                         "VALUES(?1, ?2, ?3, ?4, ?5, ?6)");
    for (const auto index : indices) {
        const auto& item = list.items[index - 1];
        insert.bind(1, batch);
        insert.bind(2, static_cast<std::int64_t>(index));
        insert.bind(3, item.code);
        insert.bind(4, item.quality);
        insert.bind(5, item.level);
        insert.bind(6, original.subspan(item.offset, item.size));
        insert.next();
        insert.reset();
    }
    return batch;
}

ArchiveBatch depositSnapshot(const std::filesystem::path& archive, const std::string& filename,
                             SaveBytes source, SaveBytes originalItems, SaveBytes edited,
                             const std::string& selection, CharacterProfile profile,
                             const ItemList& list, const std::vector<std::size_t>& indices, unsigned itemVersion,
                             bool shared = false)
{
    Database db(archive, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    Transaction transaction(db);
    checkSchema(db, true);
    {
        Statement existing(db, "SELECT id, selection, era, hardcore FROM deposits WHERE original = ?1");
        existing.bind(1, source);
        if (existing.next()) {
            if (existing.string(1) != selection || existing.integer(2) != profile.era ||
                existing.integer(3) != profile.hardcore) {
                throw std::runtime_error("This save snapshot was already deposited. Export that batch first.");
            }
            return {existing.integer(0), indices.size(), true};
        }
    }
    if (shared) {
        const auto key = sharedSnapshotKey(source, profile);
        requireUnusedSnapshot(db, key, "SELECT 1 FROM gold_transfers WHERE original = ?1");
        requireUnusedSnapshot(db, key, "SELECT 1 FROM withdrawals WHERE original = ?1");
    } else {
        requireUnusedSnapshot(db, source, "SELECT 1 FROM gold_transfers WHERE original = ?1");
        requireUnusedSnapshot(db, source, "SELECT 1 FROM withdrawals WHERE original = ?1");
    }
    const auto batch = insertDeposit(db, filename, source, originalItems, edited, selection,
                                     profile, list, indices, false, itemVersion);
    transaction.commit();
    return {batch, indices.size(), false};
}

std::pair<CharacterProfile, unsigned> characterItemFormat(SaveBytes character)
{
    const auto version = validateCharacterHeader(character);
    const auto profile = transferableCharacterProfile(character);
    return {profile, version};
}

std::pair<CharacterProfile, StashTab> sharedItemFormat(SaveBytes stash, std::string_view filename, std::size_t tab)
{
    const auto profile = sharedStashProfile(filename);
    const auto tabs = readStashTabs(stash);
    if (!tab || tab > tabs.size()) throw std::runtime_error("Shared stash tab number is out of range");
    const auto& selected = tabs[tab - 1];
    if (selected.version == 99 && profile.era != 2)
        throw std::runtime_error("A v99 shared stash must use its original Expansion filename");
    if (selected.type == 1 && profile.era != 3)
        throw std::runtime_error("Rune and gem stacks require a Warlock shared stash");
    return {profile, selected};
}

} // namespace

static SharedStashExtraction extractCharacterBatch(SaveBytes character, std::vector<std::size_t>& indices,
                                                   const GameTables* tables, unsigned version = 105)
{
    auto list = readCharacterItems(character, version, tables);
    if (!list.stoppedAt.empty()) {
        throw std::runtime_error("Character item list is incomplete (" + std::string{list.stoppedAt} + ")");
    }
    std::ranges::sort(indices);
    if (indices.empty() || indices.front() == 0 || indices.back() > list.items.size() ||
        std::ranges::adjacent_find(indices) != indices.end()) {
        throw std::runtime_error("Select distinct, existing character item indexes");
    }

    SaveBuffer edited;
    edited.reserve(character.size());
    auto keptFrom = character.begin();
    for (const auto index : indices) {
        const auto& item = list.items[index - 1];
        checkItem(item, tables);
        edited.insert(edited.end(), keptFrom, character.begin() + item.offset);
        keptFrom = character.begin() + item.offset + item.size;
    }
    edited.insert(edited.end(), keptFrom, character.end());
    writeLittleEndian(std::span{edited}.subspan(list.countOffset, 2),
                     list.declaredCount - static_cast<unsigned>(indices.size()));
    updateCharacterHeader(edited);

    return {character, std::move(list), std::move(edited)};
}

DirectMove planDirectMove(const std::filesystem::path& source, std::size_t sourceTab,
                          std::vector<std::size_t> indices, std::size_t quantity,
                          const std::filesystem::path& target, std::size_t targetTab,
                          CharacterDestination page, const GameTables& tables)
{
    const bool same = std::filesystem::equivalent(source, target);
    if (same && (!sourceTab || !targetTab || sourceTab == targetTab || source.filename() != target.filename())) {
        throw std::runtime_error("Choose a different character or another shared tab");
    }
    if (!same && sourceTab && targetTab) throw std::runtime_error("Move between tabs of the same shared save");
    DirectMove move;
    move.files.push_back({source, readSave(source), {}});
    if (!same) move.files.push_back({target, readSave(target), {}});
    auto& from = move.files.front();
    auto& to = move.files.back();
    const auto format = [](const MoveFile& file, std::size_t tab) -> std::pair<CharacterProfile, unsigned> {
        const auto name = checkedFilename(file.path.filename(), !tab);
        if (!tab) return characterItemFormat(file.original);
        const auto [mode, selected] = sharedItemFormat(file.original, name, tab);
        return {mode, selected.version};
    };
    const auto [a, version] = format(from, sourceTab);
    const auto [b, targetVersion] = format(to, targetTab);
    if (a.era != b.era || a.hardcore != b.hardcore) throw std::runtime_error("Era and mode must match");
    if (version != targetVersion || (version != 99 && version != 105))
        throw std::runtime_error("Direct moves require matching v99 or v105 item formats");
    if (!sourceTab && !targetTab && source.filename() == target.filename()) {
        throw std::runtime_error("Choose characters with different filenames");
    }
    if (!targetTab && page != CharacterDestination::inventory && page != CharacterDestination::personalStash &&
        page != CharacterDestination::cube) throw std::runtime_error("Invalid character storage");

    std::vector<SaveBuffer> records;
    if (version == 105 && sourceTab && readStashTabs(from.original)[sourceTab - 1].type == 1) {
        if (indices.size() != 1) throw std::runtime_error("Select one source stack");
        auto stack = extractSharedStack(from.original, sourceTab, indices.front(), quantity, &tables);
        records.assign(quantity, stack.unit);
        from.edited = std::move(stack.edited);
    } else {
        if (quantity != 1) throw std::runtime_error("Quantity applies only to stacks");
        std::ranges::sort(indices);
        auto batch = sourceTab ? extractSharedStashItems(from.original, sourceTab, indices, &tables, version)
                               : extractCharacterBatch(from.original, indices, &tables, version);
        for (auto index : indices) {
            const auto& item = batch.items.items[index - 1];
            checkItem(item, &tables);
            const auto bytes = batch.originalTab.subspan(item.offset, item.size);
            records.emplace_back(bytes.begin(), bytes.end());
        }
        from.edited = std::move(batch.edited);
    }
    const auto place = [&](WithdrawalPreview* preview) {
        if (targetTab) return insertArchivedItemsInSharedStash(same ? from.edited : to.original,
                                                               records, targetTab, &tables, preview, version);
        return insertArchivedItems(to.original, records, page, &tables, preview, version);
    };
    place(&move.preview);
    to.edited = place(nullptr);
    return move;
}

void DirectMove::publish(const std::filesystem::path& output) const
{
    std::vector<SaveCopy> copies;
    for (const auto& file : files) {
        if (readSave(file.path) != file.original) throw std::runtime_error("Save changed. Reload and preview again.");
        copies.push_back({file.path.filename(), file.edited});
    }
    publishCopies(output, copies);
}

ArchiveBatch depositCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                     const std::filesystem::path& filename,
                                     std::vector<std::size_t> indices, const GameTables* tables)
{
    const auto name = checkedFilename(filename);
    const auto [profile, version] = characterItemFormat(character);
    const auto batch = extractCharacterBatch(character, indices, tables, version);
    std::string selection;
    for (auto index : indices) selection += std::to_string(index) + ',';
    return depositSnapshot(archive, name, character, character, batch.edited, selection,
                           profile, batch.items, indices, version);
}

ArchiveBatch depositSharedItems(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::vector<std::size_t> indices, const GameTables* tables)
{
    const auto name = checkedFilename(filename, false);
    const auto [profile, selected] = sharedItemFormat(stash, name, tab);
    const auto version = selected.version;
    if (version != 99 && version != 105) throw std::runtime_error("Archive deposits require a v99 or v105 item format");
    std::ranges::sort(indices);
    const auto extracted = extractSharedStashItems(stash, tab, indices, tables, version);
    std::string selection = "shared:" + std::to_string(tab) + ':';
    for (const auto index : indices) {
        checkItem(extracted.items.items[index - 1], tables);
        selection += std::to_string(index) + ',';
    }
    return depositSnapshot(archive, name, stash, extracted.originalTab, extracted.edited, selection,
                           profile, extracted.items, indices, version, true);
}

ArchiveBatch depositSharedStack(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::size_t item, std::size_t quantity, const GameTables& tables)
{
    const auto name = checkedFilename(filename, false);
    const auto profile = sharedStashProfile(name);
    const auto extracted = extractSharedStack(stash, tab, item, quantity, &tables);
    const auto unit = readArchivedItem(extracted.unit, &tables);
    checkItem(unit, &tables);
    ItemList units;
    units.items.assign(quantity, unit);
    std::vector<std::size_t> indices(quantity);
    std::iota(indices.begin(), indices.end(), std::size_t{1});
    const auto selection = "stack:" + std::to_string(tab) + ':' + std::to_string(item) + ':' +
                           std::to_string(quantity);
    return depositSnapshot(archive, name, stash, extracted.unit, extracted.edited, selection,
                           profile, units, indices, 105, true);
}

static ArchiveBatch processGoMuleFile(const std::filesystem::path& archive, SaveBytes stash,
                                     const std::filesystem::path& source, CharacterProfile profile,
                                     const GameTables& tables, bool preview)
{
    const auto name = checkedFilename(source.filename(), false);
    if (name.empty() || (profile.era != 2 && profile.era != 3)) {
        throw std::runtime_error("GoMule import requires a filename and an Expansion or Warlock profile");
    }
    auto prefix = name.substr(0, 3);
    std::ranges::transform(prefix, prefix.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if ((prefix == "hc_" && !profile.hardcore) || (prefix == "sc_" && profile.hardcore)) {
        throw std::runtime_error("GoMule filename prefix does not match the selected hardcore mode");
    }
    const auto list = readGoMuleItems(stash, profile.era, tables);
    for (const auto& item : list.items) {
        checkItem(item, &tables, true);
    }
    if ((preview || list.items.empty()) && !std::filesystem::exists(archive)) {
        return {0, list.items.size(), false};
    }
    const auto canonicalPath = std::filesystem::canonical(source).u8string();
    const std::string sourceKey(canonicalPath.begin(), canonicalPath.end());
    // Include the path in the snapshot key so distinct files can contain identical items.
    SaveBuffer snapshot{0, 'D', '2', 'X'};
    snapshot.insert(snapshot.end(), sourceKey.begin(), sourceKey.end());
    snapshot.push_back(0);
    snapshot.insert(snapshot.end(), stash.begin(), stash.end());

    Database db(archive, preview ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    std::optional<Transaction> transaction;
    if (!preview) transaction.emplace(db);
    // A blank SQLite file is also a valid destination for a first import.
    if (preview && readInteger(db, "PRAGMA application_id") == 0 &&
        readInteger(db, "PRAGMA user_version") == 0 && readInteger(db, "SELECT count(*) FROM sqlite_schema") == 0) {
        return {0, list.items.size(), false};
    }
    if (checkSchema(db, !preview) >= 4) {
        Statement existing(db, "SELECT id, era, hardcore, original FROM deposits "
                               "WHERE gomule = 1 AND selection = ?1");
        existing.bind(1, sourceKey);
        if (existing.next()) {
            if (existing.integer(1) != profile.era || existing.integer(2) != profile.hardcore) {
                throw std::runtime_error("This GoMule file is already in the archive with a different profile");
            }
            if (existing.bytes(3) != snapshot) {
                throw std::runtime_error("This GoMule file changed after import. Import requires a frozen collection");
            }
            return {existing.integer(0), list.items.size(), true};
        }
    }
    if (preview || list.items.empty()) {
        return {0, list.items.size(), false};
    }
    std::vector<std::size_t> indices(list.items.size());
    std::iota(indices.begin(), indices.end(), std::size_t{1});
    const auto batch = insertDeposit(db, name, snapshot, stash, {}, sourceKey, profile, list, indices, true, 105);
    transaction->commit();
    return {batch, list.items.size(), false};
}

ArchiveBatch importGoMuleItems(const std::filesystem::path& archive, SaveBytes stash,
                              const std::filesystem::path& source, CharacterProfile profile,
                              const GameTables& tables)
{
    return processGoMuleFile(archive, stash, source, profile, tables, false);
}

GoMuleImportReport importGoMuleCollection(const std::filesystem::path& archive,
                                          const std::filesystem::path& source,
                                          CharacterProfile profile,
                                          const GameTables& tables, bool preview)
{
    const auto isGoMule = [](const std::filesystem::path& path) {
        auto extension = path.extension().u8string();
        std::ranges::transform(extension, extension.begin(),
                               [](unsigned char ch) { return static_cast<char8_t>(std::tolower(ch)); });
        return extension == u8".d2x";
    };
    std::vector<std::filesystem::path> stashes;
    if (std::filesystem::is_directory(source)) {
        for (const auto& entry : std::filesystem::directory_iterator(source)) {
            if (std::filesystem::is_regular_file(entry.symlink_status()) && isGoMule(entry.path())) {
                stashes.push_back(entry.path());
            }
        }
    } else if (isGoMule(source) && std::filesystem::is_regular_file(source)) {
        stashes.push_back(source);
    }
    if (stashes.empty()) {
        throw std::runtime_error("No GoMule .d2x files found");
    }
    std::ranges::sort(stashes);
    GoMuleImportReport report;
    report.files.reserve(stashes.size());
    for (auto& stash : stashes) {
        auto& file = report.files.emplace_back(GoMuleImportFile{std::move(stash), {}, {}});
        try {
            file.batch = processGoMuleFile(archive, readSave(file.source), file.source, profile, tables, preview);
            if (file.batch.repeated) {
                ++report.repeated;
            } else if (file.batch.count == 0) {
                ++report.empty;
            } else {
                report.imported += file.batch.count;
            }
        } catch (const std::exception& error) {
            file.error = error.what();
            ++report.failed;
        }
    }
    return report;
}

namespace {

ArchiveBatch withdrawItems(const std::filesystem::path& archive, SaveBytes save,
                           const std::filesystem::path& filename, std::int64_t destination,
                           bool shared, std::vector<std::size_t> ids, const GameTables* tables,
                           WithdrawalPreview* preview = nullptr, bool allowPartialPreview = false)
{
    const auto name = checkedFilename(filename, !shared);
    const auto [profile, itemVersion] = [&]() -> std::pair<CharacterProfile, unsigned> {
        if (!shared) return characterItemFormat(save);
        const auto [stashProfile, tab] = sharedItemFormat(save, name, static_cast<std::size_t>(destination));
        if (tab.version != 99 && tab.version != 105) {
            throw std::runtime_error("Archive withdrawals require a v99 or v105 item format");
        }
        return {stashProfile, tab.version};
    }();
    const auto sharedSnapshot = shared ? sharedSnapshotKey(save, profile) : SaveBuffer{};
    const SaveBytes snapshot = shared ? SaveBytes{sharedSnapshot} : save;
    std::ranges::sort(ids);
    if (ids.empty() || ids.front() == 0 ||
        ids.back() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
        std::ranges::adjacent_find(ids) != ids.end()) {
        throw std::runtime_error("Select distinct, positive archive item IDs");
    }
    std::string selection;
    for (const auto id : ids) {
        selection += std::to_string(id) + ',';
    }
    Database db(archive, preview ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE);
    std::optional<Transaction> transaction;
    if (preview) db.execute("BEGIN");
    else transaction.emplace(db);
    const auto version = checkSchema(db, !preview);
    if (version >= 2) {
        Statement existing(db, version == 2 ? "SELECT id, selection, destination, 0 FROM withdrawals WHERE original = ?1" :
                           "SELECT id, selection, destination, shared FROM withdrawals WHERE original = ?1");
        existing.bind(1, snapshot);
        if (existing.next()) {
            if (existing.string(1) != selection || existing.integer(2) != destination ||
                existing.integer(3) != shared) {
                throw std::runtime_error("This save snapshot already has a withdrawal. Export it first.");
            }
            if (preview) throw std::runtime_error("This withdrawal already exists. Recover the save in Item history.");
            return {existing.integer(0), ids.size(), true};
        }
    }
    if (shared) {
        if (version >= 6) requireUnusedSnapshot(db, snapshot, "SELECT 1 FROM gold_transfers WHERE original = ?1");
        requireNoSharedDeposit(db, save, profile);
    } else {
        if (version >= 6) requireUnusedSnapshot(db, save, "SELECT 1 FROM gold_transfers WHERE original = ?1");
        requireUnusedSnapshot(db, save, "SELECT 1 FROM deposits WHERE original = ?1");
    }

    auto query = std::string{"SELECT items.record, deposits.era, deposits.hardcore, "} +
        (version >= 8 ? "deposits.item_version" : "105") +
        " FROM items JOIN deposits ON deposits.id = items.deposit_id WHERE items.id = ?1";
    if (version >= 2) query += " AND NOT EXISTS (SELECT 1 FROM withdrawn_items WHERE item_id = items.id)";
    Statement find(db, query.c_str());
    std::vector<SaveBuffer> records;
    records.reserve(ids.size());
    for (const auto id : ids) {
        find.bind(1, static_cast<std::int64_t>(id));
        if (!find.next()) {
            throw std::runtime_error("Archive item is unavailable: " + std::to_string(id));
        }
        if (find.integer(1) != profile.era || find.integer(2) != profile.hardcore) {
            throw std::runtime_error("Archive item and destination must match era and hardcore mode");
        }
        if (find.integer(3) != itemVersion) {
            throw std::runtime_error("Archive item and destination must match item format");
        }
        records.push_back(find.bytes(0));
        find.reset();
    }

    const auto edited = shared ? insertArchivedItemsInSharedStash(save, records, destination, tables, preview,
                                                                 itemVersion, allowPartialPreview)
        : insertArchivedItems(save, records, static_cast<CharacterDestination>(destination), tables, preview, itemVersion);
    if (preview) return {};
    Statement withdrawal(db, "INSERT INTO withdrawals(filename, original, edited, selection, destination, shared) "
                             "VALUES(?1, ?2, ?3, ?4, ?5, ?6)");
    withdrawal.bind(1, name);
    withdrawal.bind(2, snapshot);
    withdrawal.bind(3, edited);
    withdrawal.bind(4, selection);
    withdrawal.bind(5, destination);
    withdrawal.bind(6, shared);
    withdrawal.next();
    const std::int64_t batch = sqlite3_last_insert_rowid(db.get());
    Statement mark(db, "INSERT INTO withdrawn_items(item_id, withdrawal_id) VALUES(?1, ?2)");
    for (const auto id : ids) {
        mark.bind(1, static_cast<std::int64_t>(id));
        mark.bind(2, batch);
        mark.next();
        mark.reset();
    }
    transaction->commit();
    return {batch, ids.size(), false};
}

} // namespace

ArchiveBatch withdrawCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                    const std::filesystem::path& filename,
                                    CharacterDestination destination,
                                    std::vector<std::size_t> ids, const GameTables* tables)
{
    return withdrawItems(archive, character, filename, static_cast<std::int64_t>(destination),
                         false, std::move(ids), tables);
}

ArchiveBatch withdrawSharedItems(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::vector<std::size_t> ids, const GameTables* tables)
{
    if (tab == 0 || tab > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        throw std::runtime_error("Shared stash tab number is out of range");
    }
    return withdrawItems(archive, stash, filename, static_cast<std::int64_t>(tab), true,
                         std::move(ids), tables);
}

WithdrawalPreview previewArchiveWithdrawal(const std::filesystem::path& archive, SaveBytes save,
                                           const std::filesystem::path& filename, std::int64_t destination,
                                           bool shared, std::vector<std::size_t> ids, const GameTables* tables,
                                           bool allowPartialPreview)
{
    if (destination <= 0 ||
        (!shared && destination != static_cast<int>(CharacterDestination::inventory) &&
         destination != static_cast<int>(CharacterDestination::personalStash) &&
         destination != static_cast<int>(CharacterDestination::cube))) {
        throw std::runtime_error("Invalid withdrawal destination");
    }
    WithdrawalPreview preview;
    withdrawItems(archive, save, filename, destination, shared, std::move(ids), tables, &preview, allowPartialPreview);
    return preview;
}

namespace {

constexpr std::array<std::string_view, 9> qualities{
    "low", "normal", "superior", "magic", "set", "rare", "unique", "crafted", "tempered"
};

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
    const auto found = std::ranges::find(qualities, text);
    if (found == qualities.end()) {
        throw std::runtime_error("Unknown item quality: " + std::string{text});
    }
    return static_cast<unsigned>(found - qualities.begin() + 1);
}

ArchiveRule parseArchiveRule(std::string_view line)
{
    const auto separator = line.find('|');
    if (separator == line.npos || trimRuleSpace(line.substr(0, separator)).empty()) {
        throw std::runtime_error("Expected a category followed by | and its conditions");
    }
    ArchiveRule rule;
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
        } else if (key == "profile") {
            if (value == "expansion-sc" || value == "expansion-hc") {
                rule.profile = CharacterProfile{2, value == "expansion-hc"};
            } else if (value == "warlock-sc" || value == "warlock-hc") {
                rule.profile = CharacterProfile{3, value == "warlock-hc"};
            } else {
                throw std::runtime_error("Choose profile expansion-sc, expansion-hc, warlock-sc, or warlock-hc");
            }
        } else if (key == "item_version") {
            if (value != "99" && value != "105") throw std::runtime_error("Choose item_version 99 or 105");
            rule.itemVersion = value == "99" ? 99 : 105;
        } else {
            throw std::runtime_error("Unknown condition: " + key);
        }
    }
    return rule;
}

std::vector<ArchiveRule> readRules(const Database& db, int version)
{
    if (version < 5) return {};
    const auto sql = std::string{"SELECT category, item_type, code, quality, min_level, max_level, "} +
        (version >= 9 ? "era, hardcore, item_version" : "0, 0, 0") + " FROM sorting_rules ORDER BY priority";
    Statement query(db, sql.c_str());
    std::vector<ArchiveRule> rules;
    while (query.next()) {
        const auto era = static_cast<unsigned>(query.integer(6));
        rules.push_back({query.string(0), query.string(1), query.string(2), static_cast<unsigned>(query.integer(3)),
                         static_cast<unsigned>(query.integer(4)), static_cast<unsigned>(query.integer(5)),
                         era ? std::optional{CharacterProfile{era, query.integer(7) != 0}} : std::nullopt,
                         static_cast<unsigned>(query.integer(8))});
    }
    return rules;
}

std::string readRuleText(const Database& db, int version)
{
    if (version >= 10) {
        Statement source(db, "SELECT source FROM sorting_rule_text WHERE id = 1");
        if (source.next()) return source.string(0);
    }
    return formatArchiveRules(readRules(db, version));
}

} // namespace

std::string readArchiveRuleText(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    return readRuleText(db, checkSchema(db, false));
}

std::vector<ArchiveRule> parseArchiveRules(std::istream& input)
{
    std::vector<ArchiveRule> rules;
    std::size_t lineNumber = 0;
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
    return rules;
}

std::string formatArchiveRules(std::span<const ArchiveRule> rules)
{
    std::string result;
    for (const auto& rule : rules) {
        result += rule.category + " |";
        const auto start = result.size();
        if (!rule.type.empty()) result += " type=" + rule.type;
        if (!rule.code.empty()) result += " code=" + rule.code;
        if (rule.quality != 0) {
            if (rule.quality > qualities.size()) throw std::runtime_error("Invalid stored rule quality");
            result += " quality=";
            result += qualities[rule.quality - 1];
        }
        if (rule.minLevel != 0) result += " min_level=" + std::to_string(rule.minLevel);
        if (rule.maxLevel != 127) result += " max_level=" + std::to_string(rule.maxLevel);
        if (rule.profile) {
            result += rule.profile->era == 2 ? " profile=expansion-" : " profile=warlock-";
            result += rule.profile->hardcore ? "hc" : "sc";
        }
        if (rule.itemVersion) result += " item_version=" + std::to_string(rule.itemVersion);
        if (result.size() == start) result += " *";
        result += "\r\n";
    }
    return result;
}

namespace {

void validateArchiveRules(std::span<const ArchiveRule> rules, const GameTables* tables)
{
    for (const auto& rule : rules) {
        if (rule.category.empty() || rule.category == "Unsorted" ||
            std::ranges::any_of(rule.category, [](unsigned char ch) { return ch < 32 || ch == 127; })) {
            throw std::runtime_error("Invalid category name: " + rule.category);
        }
        if (rule.minLevel > rule.maxLevel || rule.maxLevel > 127 || rule.quality > 9) {
            throw std::runtime_error("Invalid level or quality in category " + rule.category);
        }
        if ((rule.profile && rule.profile->era != 2 && rule.profile->era != 3) ||
            (rule.itemVersion && rule.itemVersion != 99 && rule.itemVersion != 105)) {
            throw std::runtime_error("Invalid profile or item version in category " + rule.category);
        }
        if (!rule.type.empty()) {
            if (!tables) throw std::runtime_error("Game tables are required for type rules in category " + rule.category);
            if (!tables->codesForType(rule.type))
                throw std::runtime_error("Unknown item type in category " + rule.category + ": " + rule.type);
        }
        const auto validCode = [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'); };
        if (!rule.code.empty() && (tables ? !tables->item(rule.code) :
            rule.code.size() > 4 || !std::ranges::all_of(rule.code, validCode))) {
            throw std::runtime_error("Unknown item code in category " + rule.category + ": " + rule.code);
        }
    }

}

} // namespace

ArchiveRulePreview previewArchiveRules(const std::filesystem::path& archive,
                                       std::span<const ArchiveRule> rules, const GameTables* tables, bool detailed)
{
    validateArchiveRules(rules, tables);
    struct Counts {
        std::size_t count = 0, incoming = 0, outgoing = 0;
    };
    const std::string fallback = "Unsorted";
    std::map<std::string, Counts> totals{{fallback, {}}};
    std::map<std::tuple<std::string, std::string, unsigned>, Counts> groups;
    std::map<std::tuple<std::string, std::string, std::string, unsigned>, std::size_t> moves;
    std::unordered_map<std::string, std::unordered_set<std::string_view>> types;
    for (const auto& rule : rules) {
        totals.try_emplace(rule.category);
        if (!rule.type.empty()) {
            const auto [type, inserted] = types.try_emplace(rule.type);
            if (inserted) {
                for (const auto& code : *tables->codesForType(rule.type)) type->second.insert(code);
            }
        }
    }

    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    const auto version = checkSchema(db, false);
    const bool sorted = detailed && version >= 5;
    std::string sql = "SELECT entry.code, entry.quality, entry.level, count(*), ";
    sql += sorted ? "category" : "'Unsorted'";
    sql += " AS current_category, deposits.era, deposits.hardcore, ";
    sql += version >= 8 ? "deposits.item_version" : "105";
    sql += sorted ? " AS save_version FROM sorted_archive AS entry" : " AS save_version FROM items AS entry";
    sql += " JOIN deposits ON deposits.id = entry.deposit_id";
    if (!sorted && version > 1)
        sql += " WHERE NOT EXISTS (SELECT 1 FROM withdrawn_items WHERE item_id = entry.id)";
    sql += " GROUP BY entry.code, entry.quality, entry.level, current_category, deposits.era, deposits.hardcore, save_version";
    Statement counts(db, sql.c_str());
    ArchiveRulePreview result;
    while (counts.next()) {
        const auto code = counts.string(0);
        const auto quality = counts.integer(1);
        const auto level = counts.integer(2);
        const auto count = static_cast<std::size_t>(counts.integer(3));
        const CharacterProfile profile{static_cast<unsigned>(counts.integer(5)), counts.integer(6) != 0};
        const auto itemVersion = static_cast<unsigned>(counts.integer(7));
        const auto match = std::ranges::find_if(rules, [&](const ArchiveRule& rule) {
            return (rule.code.empty() || code == rule.code) &&
                (rule.quality == 0 || quality == rule.quality) &&
                level >= rule.minLevel && level <= rule.maxLevel &&
                (!rule.profile || rule.profile == profile) &&
                (rule.itemVersion == 0 || rule.itemVersion == itemVersion) &&
                (rule.type.empty() || types.at(rule.type).contains(code));
        });
        const auto& category = match == rules.end() ? fallback : match->category;
        auto& next = totals.at(category);
        next.count += count;
        if (detailed) {
            const auto current = counts.string(4);
            auto& group = groups[{category, code, static_cast<unsigned>(quality)}];
            group.count += count;
            if (current != category) {
                totals[current].outgoing += count;
                next.incoming += count;
                group.incoming += count;
                result.moved += count;
                moves[{current, category, code, static_cast<unsigned>(quality)}] += count;
            }
        }
    }
    const auto append = [&](const std::string& category, const Counts& count) {
        result.categories.push_back({category, count.count, count.incoming, count.outgoing});
    };
    for (const auto& [category, count] : totals) {
        if (category != fallback) append(category, count);
    }
    append(fallback, totals.at(fallback));
    for (const auto& [key, count] : groups) {
        const auto& [category, code, quality] = key;
        result.items.push_back({category, code, quality, count.count, count.incoming});
    }
    for (const auto& [key, count] : moves) {
        const auto& [from, to, code, quality] = key;
        result.moves.push_back({from, to, code, quality, count});
    }
    return result;
}

std::size_t setArchiveRules(const std::filesystem::path& archive, std::string_view text,
                            const GameTables* tables, std::optional<std::string_view> expected)
{
    if (text.find('\0') != text.npos) throw std::runtime_error("Rules must be a text file without null characters");
    std::istringstream input{std::string{text}};
    const auto rules = parseArchiveRules(input);
    validateArchiveRules(rules, tables);
    const int flags = expected ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    Database db(archive, flags);
    Transaction transaction(db);
    const auto version = checkSchema(db, true);
    if (expected && *expected != readRuleText(db, version)) {
        throw std::runtime_error("Rules changed since you opened the editor. Copy your edits, then reopen the editor.");
    }
    db.execute("DELETE FROM sorting_rules; DELETE FROM sorting_item_types");
    Statement insertRule(db, "INSERT INTO sorting_rules(category, item_type, code, quality, min_level, max_level, "
                             "era, hardcore, item_version) VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)");
    Statement insertType(db, "INSERT INTO sorting_item_types(item_type, code) VALUES(?1, ?2)");
    std::unordered_set<std::string> loadedTypes;
    for (const auto& rule : rules) {
        insertRule.bind(1, rule.category);
        insertRule.bind(2, rule.type);
        insertRule.bind(3, rule.code);
        insertRule.bind(4, rule.quality);
        insertRule.bind(5, rule.minLevel);
        insertRule.bind(6, rule.maxLevel);
        insertRule.bind(7, rule.profile ? rule.profile->era : 0);
        insertRule.bind(8, rule.profile && rule.profile->hardcore);
        insertRule.bind(9, rule.itemVersion);
        insertRule.next();
        insertRule.reset();
        if (!rule.type.empty() && loadedTypes.insert(rule.type).second) {
            for (const auto& code : *tables->codesForType(rule.type)) {
                insertType.bind(1, rule.type);
                insertType.bind(2, code);
                insertType.next();
                insertType.reset();
            }
        }
    }
    Statement source(db, "INSERT INTO sorting_rule_text(id, source) VALUES(1, ?1) "
                         "ON CONFLICT(id) DO UPDATE SET source = excluded.source");
    source.bind(1, std::string{text});
    source.next();
    transaction.commit();
    return rules.size();
}

namespace {

std::vector<ArchiveCategory> listCategories(const Database& db, int version)
{
    if (version < 5) {
        const auto count = readInteger(db, version == 1 ? "SELECT count(*) FROM items" :
            "SELECT count(*) FROM items WHERE NOT EXISTS "
            "(SELECT 1 FROM withdrawn_items WHERE item_id = items.id)");
        return {{"Unsorted", static_cast<std::size_t>(count)}};
    }
    Statement query(db, R"sql(
        SELECT category, sum(item_count) FROM (
            SELECT category, count(*) AS item_count FROM sorted_archive GROUP BY category
            UNION ALL SELECT DISTINCT category, 0 FROM sorting_rules
            UNION ALL SELECT 'Unsorted', 0
        )
        GROUP BY category
        ORDER BY category = 'Unsorted', category
    )sql");
    std::vector<ArchiveCategory> result;
    while (query.next()) {
        result.push_back({query.string(0), static_cast<std::size_t>(query.integer(1))});
    }
    return result;
}

std::vector<ArchiveEntry> listItems(const Database& db, int version, const std::string& category, bool includeRecords)
{
    if (version < 5 && !category.empty() && category != "Unsorted") {
        return {};
    }
    // Keep metadata and the bytes used for property searches in the same read snapshot.
    std::string sql = "SELECT entry.id, deposit_id, source_index, code, quality, level, "
                      "deposits.era, deposits.hardcore, ";
    sql += version >= 8 ? "deposits.item_version, " : "105, ";
    if (version >= 5) {
        sql += "category";
        if (includeRecords) sql += ", (SELECT record FROM items WHERE items.id = entry.id)";
        sql += " FROM sorted_archive AS entry JOIN deposits ON deposits.id = entry.deposit_id "
               "WHERE (?1 = '' OR category = ?1)";
    } else {
        sql += "'Unsorted'";
        if (includeRecords) sql += ", record";
        sql += " FROM items AS entry JOIN deposits ON deposits.id = entry.deposit_id";
        if (version > 1) sql += " WHERE NOT EXISTS (SELECT 1 FROM withdrawn_items WHERE item_id = entry.id)";
    }
    sql += " ORDER BY entry.id";
    Statement query(db, sql.c_str());
    if (version >= 5) {
        query.bind(1, category);
    }
    std::vector<ArchiveEntry> result;
    while (query.next()) {
        result.push_back({query.integer(0), query.integer(1), static_cast<std::size_t>(query.integer(2)),
                          query.string(3), static_cast<unsigned>(query.integer(4)),
                          static_cast<unsigned>(query.integer(5)), query.string(9),
                          {static_cast<unsigned>(query.integer(6)), query.integer(7) != 0},
                          includeRecords ? query.bytes(10) : SaveBuffer{}, static_cast<unsigned>(query.integer(8))});
    }
    return result;
}

} // namespace

std::optional<std::int64_t> matchRanges(std::span<const ItemProperty> properties,
                                        std::span<const PropertyRange> ranges)
{
    std::optional<std::int64_t> match;
    for (const auto& range : ranges) {
        match = matchingProperty(properties, range.key, range.minimum, range.maximum);
        if (!match) break;
    }
    return match;
}

namespace {

std::string encodeRanges(const ArchiveFilter& filter)
{
    if (filter.name.empty() || filter.quality < 0 || filter.quality > 10) {
        throw std::runtime_error("Invalid filter name or quality.");
    }
    const auto bound = [](auto value) { return value ? std::to_string(*value) : "*"; };
    std::string result;
    for (const auto& range : filter.ranges) {
        if (range.key.empty() || range.key.find_first_of(" \t\r\n") != range.key.npos ||
            (range.minimum && range.maximum && *range.minimum > *range.maximum)) {
            throw std::runtime_error("Invalid property range.");
        }
        result += range.key + " " + bound(range.minimum) + " " + bound(range.maximum) + "\n";
    }
    return result;
}

std::vector<ArchiveFilter> loadFilters(const Database& db)
{
    // This optional table is created only on an explicit save. Older collections need no migration.
    if (!readInteger(db, "SELECT count(*) FROM sqlite_schema WHERE type='table' AND name='saved_filters'")) return {};
    Statement query(db, "SELECT name, category, search, quality, ranges FROM saved_filters ORDER BY name");
    std::vector<ArchiveFilter> result;
    while (query.next()) {
        ArchiveFilter filter{query.string(0), query.string(1), query.string(2), static_cast<int>(query.integer(3)), {}};
        const auto encoded = query.string(4);
        std::istringstream input(encoded);
        std::string key, low, high;
        while (input >> key >> low >> high) {
            PropertyRange range{key, {}, {}};
            if (low != "*") range.minimum = parsePropertyBound(low);
            if (high != "*") range.maximum = parsePropertyBound(high);
            filter.ranges.push_back(std::move(range));
        }
        if (encodeRanges(filter) != encoded) throw std::runtime_error("Invalid saved search.");
        result.push_back(std::move(filter));
    }
    return result;
}

} // namespace

std::vector<ArchiveFilter> readArchiveFilters(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    checkSchema(db, false);
    return loadFilters(db);
}

void changeArchiveFilter(const std::filesystem::path& archive, const std::string& name,
                         const ArchiveFilter* expected, const ArchiveFilter* replacement)
{
    if ((!expected && !replacement) || (replacement && replacement->name != name)) {
        throw std::runtime_error("Invalid filter change.");
    }
    Database db(archive, SQLITE_OPEN_READWRITE);
    Transaction transaction(db);
    checkSchema(db, false);
    const auto filters = loadFilters(db);
    const auto found = std::ranges::find(filters, name, &ArchiveFilter::name);
    if (expected ? found == filters.end() || *found != *expected : found != filters.end()) {
        throw std::runtime_error("Saved filter changed. Refresh the archive and try again.");
    }
    if (replacement) {
        const auto ranges = encodeRanges(*replacement);
        db.execute("CREATE TABLE IF NOT EXISTS saved_filters(name TEXT PRIMARY KEY NOT NULL, "
                   "category TEXT NOT NULL, search TEXT NOT NULL, quality INTEGER NOT NULL, ranges TEXT NOT NULL)");
        Statement save(db, "INSERT INTO saved_filters(name,category,search,quality,ranges) VALUES(?1,?2,?3,?4,?5) "
                           "ON CONFLICT(name) DO UPDATE SET category=excluded.category, search=excluded.search, "
                           "quality=excluded.quality, ranges=excluded.ranges");
        save.bind(1, name);
        save.bind(2, replacement->category);
        save.bind(3, replacement->query);
        save.bind(4, replacement->quality);
        save.bind(5, ranges);
        save.next();
    } else {
        Statement remove(db, "DELETE FROM saved_filters WHERE name=?1");
        remove.bind(1, name);
        remove.next();
    }
    transaction.commit();
}

std::vector<ArchiveCategory> listArchiveCategories(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    return listCategories(db, checkSchema(db, false));
}

std::vector<ArchiveEntry> listArchive(const std::filesystem::path& archive, const std::string& category,
                                      bool includeRecords)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    return listItems(db, checkSchema(db, false), category, includeRecords);
}

ArchiveContents readArchiveContents(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    const auto version = checkSchema(db, false);
    return {listCategories(db, version), listItems(db, version, {}, true)};
}

std::filesystem::path backupArchive(const std::filesystem::path& archive, const std::filesystem::path& outputDirectory)
{
    namespace fs = std::filesystem;
    Database source(archive, SQLITE_OPEN_READONLY);
    source.execute("BEGIN");
    checkSchema(source, false);

    const auto output = fs::absolute(outputDirectory);
    const auto pending = output / "archive.sqlite3.pending";
    auto filename = archive.filename();
    filename.replace_extension(".sqlite3");
    checkedFilename(filename, false);
    const auto backupFile = output / filename;
    if (!fs::create_directory(output)) throw std::runtime_error("Backup directory already exists");

    try {
        {
            Database target(pending, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
            auto* backup = sqlite3_backup_init(target.get(), "main", source.get(), "main");
            if (!backup) {
                throw std::runtime_error(std::string{"Cannot start archive backup: "} + sqlite3_errmsg(target.get()));
            }
            const auto copied = sqlite3_backup_step(backup, -1);
            const auto finished = sqlite3_backup_finish(backup);
            if (copied != SQLITE_DONE) {
                throw std::runtime_error(std::string{"Cannot copy archive: "} + sqlite3_errstr(copied));
            }
            target.check(finished);
            Statement journal(target, "PRAGMA journal_mode = DELETE");
            if (!journal.next() || journal.string(0) != "delete") {
                throw std::runtime_error("Cannot make the backup independent of journal files");
            }
            journal.next();
            checkSchema(target, false);
            Statement integrity(target, "PRAGMA quick_check");
            if (!integrity.next() || integrity.string(0) != "ok") {
                throw std::runtime_error("The archive backup failed its integrity check");
            }
        }
        fs::rename(pending, backupFile);
    } catch (...) {
        std::error_code cleanupError;
        fs::remove(pending, cleanupError);
        for (const auto* suffix : {"-journal", "-wal", "-shm"}) {
            auto sidecar = pending;
            sidecar += suffix;
            fs::remove(sidecar, cleanupError);
        }
        fs::remove(output, cleanupError);
        throw;
    }
    return backupFile;
}

namespace {

ArchiveExport readExport(const std::filesystem::path& archive, std::int64_t batch, bool withdrawal)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    const auto version = checkSchema(db, false);
    if (withdrawal && version == 1) {
        throw std::runtime_error("Archive has no withdrawals");
    }
    const char* sql = version < 4 ? "SELECT filename, edited, 0 FROM deposits WHERE id = ?1"
                                  : "SELECT filename, edited, gomule FROM deposits WHERE id = ?1";
    if (withdrawal) {
        sql = version == 2 ? "SELECT filename, edited, 0 FROM withdrawals WHERE id = ?1"
                           : "SELECT filename, edited, shared FROM withdrawals WHERE id = ?1";
    }
    Statement query(db, sql);
    query.bind(1, batch);
    if (!query.next()) {
        throw std::runtime_error("Archive batch does not exist");
    }
    if (!withdrawal && query.integer(2) != 0) {
        throw std::runtime_error("GoMule imports leave the source intact and have no edited save to export");
    }
    const auto name = query.string(0);
    const std::filesystem::path filename{std::u8string(name.begin(), name.end())};
    const bool shared = withdrawal ? query.integer(2) != 0 :
        std::ranges::equal(filename.extension().u8string(), std::u8string_view{u8".d2i"},
                           [](char8_t left, char8_t right) { return std::tolower(left) == right; });
    checkedFilename(filename, !shared);
    auto bytes = query.bytes(1);
    if (shared) {
        sharedStashProfile(name);
        if (readStashTabs(bytes).empty()) {
            throw std::runtime_error("Archive export has no shared stash tabs");
        }
    } else {
        validateCharacterHeader(bytes);
    }
    return {filename, std::move(bytes)};
}

} // namespace

ArchiveExport readArchiveExport(const std::filesystem::path& archive, std::int64_t batch)
{
    return readExport(archive, batch, false);
}

ArchiveExport readWithdrawalExport(const std::filesystem::path& archive, std::int64_t batch)
{
    return readExport(archive, batch, true);
}

std::vector<ArchiveWithdrawal> listArchiveWithdrawals(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    const auto version = checkSchema(db, false);
    if (version == 1) return {};
    const std::string sql = std::string{"SELECT w.id, w.filename, w.destination, count(i.item_id), "} +
        (version == 2 ? "0" : "w.shared") +
        " FROM withdrawals w LEFT JOIN withdrawn_items i ON i.withdrawal_id = w.id"
        " GROUP BY w.id ORDER BY w.id DESC";
    Statement query(db, sql.c_str());
    std::vector<ArchiveWithdrawal> result;
    while (query.next()) {
        result.push_back({query.integer(0), query.string(1), static_cast<std::size_t>(query.integer(3)),
                          static_cast<std::size_t>(query.integer(2)), query.integer(4) != 0});
    }
    return result;
}

std::vector<ArchiveDeposit> listArchiveDeposits(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    const auto version = checkSchema(db, false);
    const std::string sql = std::string{"SELECT d.id, d.filename, d.selection, count(i.id)"
        " FROM deposits d LEFT JOIN items i ON i.deposit_id = d.id"} +
        (version < 4 ? "" : " WHERE d.gomule = 0") + " GROUP BY d.id ORDER BY d.id DESC";
    Statement query(db, sql.c_str());
    std::vector<ArchiveDeposit> result;
    while (query.next()) {
        const auto selection = query.string(2);
        const bool stacked = selection.starts_with("stack:");
        std::size_t tab = 0;
        if (stacked || selection.starts_with("shared:")) {
            const auto start = selection.find(':') + 1;
            const auto end = selection.find(':', start);
            if (end != selection.npos) {
                const auto parsed = std::from_chars(selection.data() + start, selection.data() + end, tab);
                if (parsed.ec != std::errc{} || parsed.ptr != selection.data() + end) tab = 0;
            }
        }
        result.push_back({query.integer(0), query.string(1), static_cast<std::size_t>(query.integer(3)), tab, stacked});
    }
    return result;
}

namespace {

std::string goldBalance(const Database& db, CharacterProfile profile)
{
    Statement balance(db, "SELECT balance FROM gold_balances WHERE era = ?1 AND hardcore = ?2");
    balance.bind(1, profile.era);
    balance.bind(2, profile.hardcore);
    if (!balance.next()) return "0";
    auto digits = balance.string(0);
    if (digits.empty() || (digits.size() > 1 && digits.front() == '0') ||
        !std::ranges::all_of(digits, [](char digit) { return digit >= '0' && digit <= '9'; })) {
        throw std::runtime_error("Invalid gold balance in archive");
    }
    return digits;
}

std::string updateBalance(std::string digits, std::uint32_t amount, bool deposit)
{
    const auto requested = std::to_string(amount);
    if (!deposit && (digits.size() < requested.size() || (digits.size() == requested.size() && digits < requested))) {
        throw std::runtime_error("The archive bank has insufficient gold for this profile");
    }
    std::int64_t carry = deposit ? std::int64_t{amount} : -std::int64_t{amount};
    for (auto digit = digits.rbegin(); digit != digits.rend() && carry != 0; ++digit) {
        const auto value = *digit - '0' + carry;
        const auto remainder = (value % 10 + 10) % 10;
        *digit = static_cast<char>('0' + remainder);
        carry = (value - remainder) / 10;
    }
    if (carry > 0) digits.insert(0, std::to_string(carry));
    const auto significant = digits.find_first_not_of('0');
    return significant == digits.npos ? "0" : digits.substr(significant);
}

} // namespace

std::string readGoldBalance(const std::filesystem::path& archive, CharacterProfile profile)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    return checkSchema(db, false) < 6 ? "0" : goldBalance(db, profile);
}

namespace {

GoldTransfer recordGoldTransfer(const std::filesystem::path& archive, const std::string& name,
                                SaveBytes original, SaveBytes edited, CharacterProfile profile,
                                std::int64_t target, std::uint32_t amount, bool deposit, std::uint32_t gold)
{
    const bool shared = target > 0;
    const auto sharedKey = shared ? sharedSnapshotKey(original, profile) : SaveBuffer{};
    const auto key = shared ? SaveBytes{sharedKey} : original;
    Database db(archive, SQLITE_OPEN_READWRITE);
    Transaction transaction(db);
    checkSchema(db, true);
    {
        Statement existing(db, "SELECT id, tab, amount, deposit FROM gold_transfers WHERE original = ?1");
        existing.bind(1, key);
        if (existing.next()) {
            if (existing.integer(1) != target ||
                existing.integer(2) != amount || existing.integer(3) != deposit) {
                throw std::runtime_error("This save snapshot already has a gold transfer. Export that batch first.");
            }
            return {existing.integer(0), goldBalance(db, profile), gold, true};
        }
    }
    requireUnusedSnapshot(db, key, "SELECT 1 FROM withdrawals WHERE original = ?1");
    if (shared) requireNoSharedDeposit(db, original, profile);
    else requireUnusedSnapshot(db, original, "SELECT 1 FROM deposits WHERE original = ?1");

    const auto balance = updateBalance(goldBalance(db, profile), amount, deposit);
    Statement storeBalance(db, "INSERT INTO gold_balances(era, hardcore, balance) VALUES (?1, ?2, ?3) "
                              "ON CONFLICT(era, hardcore) DO UPDATE SET balance = excluded.balance");
    storeBalance.bind(1, profile.era);
    storeBalance.bind(2, profile.hardcore);
    storeBalance.bind(3, balance);
    storeBalance.next();
    Statement storeTransfer(db, "INSERT INTO gold_transfers(filename, original, edited, tab, amount, deposit) "
                               "VALUES (?1, ?2, ?3, ?4, ?5, ?6)");
    storeTransfer.bind(1, name);
    storeTransfer.bind(2, key);
    storeTransfer.bind(3, edited);
    storeTransfer.bind(4, target);
    storeTransfer.bind(5, amount);
    storeTransfer.bind(6, deposit);
    storeTransfer.next();
    const auto batch = sqlite3_last_insert_rowid(db.get());
    transaction.commit();
    return {batch, balance, gold, false};
}

} // namespace

GoldTransfer transferSharedGold(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tabNumber,
                                 std::uint32_t amount, GoldDirection direction)
{
    if (amount == 0) throw std::runtime_error("Enter a positive gold amount");
    const auto name = checkedFilename(filename, false);
    const auto profile = sharedStashProfile(name);
    const auto tabs = readSharedGoldTabs(stash);
    const auto tab = std::ranges::find(tabs, tabNumber, &SharedGoldTab::number);
    if (tab == tabs.end()) throw std::runtime_error("Choose a supported shared gold tab");
    const bool deposit = direction == GoldDirection::deposit;
    if (deposit && amount > tab->gold) throw std::runtime_error("The shared stash has insufficient gold");
    if (!deposit && amount > tab->room) throw std::runtime_error("The transfer would exceed the shared stash gold limit");
    const auto gold = deposit ? tab->gold - amount : tab->gold + amount;
    const auto edited = replaceSharedGold(stash, *tab, gold);
    return recordGoldTransfer(archive, name, stash, edited, profile, static_cast<std::int64_t>(tabNumber),
                              amount, deposit, gold);
}

GoldTransfer transferCharacterGold(const std::filesystem::path& archive, SaveBytes character,
                                    const std::filesystem::path& filename, CharacterGoldSlot slot,
                                    std::uint32_t amount, GoldDirection direction)
{
    if (amount == 0) throw std::runtime_error("Enter a positive gold amount");
    const auto name = checkedFilename(filename);
    const auto profile = offlineCharacterProfile(character);
    const auto gold = readCharacterGold(character);
    const bool wallet = slot == CharacterGoldSlot::wallet;
    const auto available = wallet ? gold.wallet : gold.personalStash;
    const auto limit = wallet ? gold.walletLimit : gold.personalStashLimit;
    const bool deposit = direction == GoldDirection::deposit;
    if (deposit && amount > available) throw std::runtime_error("The selected character storage has insufficient gold");
    if (!deposit && (available >= limit || amount > limit - available)) {
        throw std::runtime_error("The transfer would exceed the character gold limit");
    }
    const auto next = deposit ? available - amount : available + amount;
    const auto edited = replaceCharacterGold(character, slot, next);
    return recordGoldTransfer(archive, name, character, edited, profile, static_cast<std::int64_t>(slot),
                              amount, deposit, next);
}

ArchiveExport readGoldExport(const std::filesystem::path& archive, std::int64_t batch)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    if (checkSchema(db, false) < 6) throw std::runtime_error("Archive has no gold transfers");
    Statement stored(db, "SELECT filename, edited, tab FROM gold_transfers WHERE id = ?1");
    stored.bind(1, batch);
    if (!stored.next()) throw std::runtime_error("Gold transfer batch does not exist");
    const auto name = stored.string(0);
    const std::filesystem::path filename{std::u8string(name.begin(), name.end())};
    auto bytes = stored.bytes(1);
    const auto target = stored.integer(2);
    if (target > 0) {
        sharedStashProfile(checkedFilename(filename, false));
        if (readSharedGoldTabs(bytes).empty()) throw std::runtime_error("Archive export has no supported gold tab");
    } else {
        checkedFilename(filename);
        readCharacterGold(bytes);
    }
    return {filename, std::move(bytes)};
}

std::vector<GoldTransferEntry> listGoldTransfers(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    if (checkSchema(db, false) < 6) return {};
    Statement stored(db, "SELECT id, filename, tab, amount, deposit FROM gold_transfers ORDER BY id DESC");
    std::vector<GoldTransferEntry> result;
    while (stored.next()) {
        result.push_back({stored.integer(0), stored.string(1), stored.integer(2),
                          static_cast<std::uint32_t>(stored.integer(3)), stored.integer(4) != 0});
    }
    return result;
}

} // namespace bettermule
