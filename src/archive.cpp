// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive.hpp"
#include "game_tables.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>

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
        database_.check(sqlite3_bind_blob64(get(), index, value.data(), value.size(), SQLITE_TRANSIENT));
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
    const bool supported = identity == applicationId && version >= 1 && version <= 3;
    if (supported && (!write || version == 3)) {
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
    db.execute("ALTER TABLE withdrawals ADD COLUMN shared INTEGER NOT NULL DEFAULT 0 "
               "CHECK(shared IN (0, 1)); PRAGMA user_version = 3");
    return 3;
}

void requireUnusedSnapshot(const Database& db, SaveBytes character, const char* sql)
{
    Statement existing(db, sql);
    existing.bind(1, character);
    if (existing.next()) {
        throw std::runtime_error("This save snapshot was already used. Export the recorded batch first.");
    }
}
std::string checkedFilename(const std::filesystem::path& filename, bool shared = false)
{
    const auto utf8 = filename.u8string();
    const std::string result(utf8.begin(), utf8.end());
    if (result.find_first_of("/\\:") != result.npos || result.find('\0') != result.npos) {
        throw std::runtime_error("Invalid save filename");
    }
    if (!shared && filename.extension() != ".d2s") {
        throw std::runtime_error("Expected a character filename ending in .d2s");
    }
    return result;
}

void checkItem(const ItemRecord& item, const GameTables* tables)
{
    // Mode 0 and pages 1/5 are stored items in the inventory or personal stash.
    if (item.mode != 0 || (item.page != 1 && item.page != 5) || item.stackSize.value_or(0) != 0) {
        throw std::runtime_error("Archive accepts single items from the inventory or personal stash");
    }
    if (tables) {
        const auto layout = tables->item(item.code);
        if (!layout || layout->questItem || layout->kind == ItemKind::gold || item.code == "ear") {
            throw std::runtime_error("This item type is excluded from archive deposits: " + item.code);
        }
    }
}

} // namespace

ArchiveBatch depositCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                     const std::filesystem::path& filename,
                                     std::vector<std::size_t> indices, const GameTables* tables)
{
    const auto name = checkedFilename(filename);
    const auto profile = offlineCharacterProfile(character);
    const auto list = readCharacterItems(character, 105, tables);
    if (!list.stoppedAt.empty()) {
        throw std::runtime_error("Character item list is incomplete (" + std::string{list.stoppedAt} + ")");
    }
    std::ranges::sort(indices);
    if (indices.empty() || indices.front() == 0 || indices.back() > list.items.size() ||
        std::ranges::adjacent_find(indices) != indices.end()) {
        throw std::runtime_error("Select distinct, existing character item indexes");
    }

    std::string selection;
    SaveBuffer edited;
    edited.reserve(character.size());
    auto keptFrom = character.begin();
    for (const auto index : indices) {
        const auto& item = list.items[index - 1];
        checkItem(item, tables);
        selection += std::to_string(index) + ',';
        edited.insert(edited.end(), keptFrom, character.begin() + item.offset);
        keptFrom = character.begin() + item.offset + item.size;
    }
    edited.insert(edited.end(), keptFrom, character.end());
    writeLittleEndian(std::span{edited}.subspan(list.countOffset, 2),
                     list.declaredCount - static_cast<unsigned>(indices.size()));
    updateCharacterHeader(edited);

    Database db(archive, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    Transaction transaction(db);
    checkSchema(db, true);
    {
        Statement existing(db, "SELECT id, selection FROM deposits WHERE original = ?1");
        existing.bind(1, character);
        if (existing.next()) {
            if (existing.string(1) != selection) {
                throw std::runtime_error("This save snapshot was already deposited. Export that batch first.");
            }
            return {existing.integer(0), indices.size(), true};
        }
    }
    requireUnusedSnapshot(db, character, "SELECT 1 FROM withdrawals WHERE original = ?1");
    Statement deposit(db, "INSERT INTO deposits(filename, original, edited, selection, era, hardcore) "
                          "VALUES(?1, ?2, ?3, ?4, ?5, ?6)");
    deposit.bind(1, name);
    deposit.bind(2, character);
    deposit.bind(3, edited);
    deposit.bind(4, selection);
    deposit.bind(5, profile.era);
    deposit.bind(6, profile.hardcore);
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
        insert.bind(6, character.subspan(item.offset, item.size));
        insert.next();
        insert.reset();
    }
    transaction.commit();
    return {batch, indices.size(), false};
}

namespace {

ArchiveBatch withdrawItems(const std::filesystem::path& archive, SaveBytes save,
                           const std::filesystem::path& filename, std::int64_t destination,
                           bool shared, std::vector<std::size_t> ids, const GameTables* tables)
{
    const auto name = checkedFilename(filename, shared);
    const auto profile = shared ? sharedStashProfile(name) : offlineCharacterProfile(save);
    // Two empty shared stashes can be byte-identical across eras and modes.
    // Namespace their retry keys while retaining the complete original bytes.
    SaveBuffer sharedSnapshot;
    if (shared) {
        sharedSnapshot = {0, 'B', 'M', 'S', static_cast<std::uint8_t>(profile.era),
                          static_cast<std::uint8_t>(profile.hardcore)};
        sharedSnapshot.insert(sharedSnapshot.end(), save.begin(), save.end());
    }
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
    Database db(archive, SQLITE_OPEN_READWRITE);
    Transaction transaction(db);
    checkSchema(db, true);
    {
        Statement existing(db, "SELECT id, selection, destination, shared FROM withdrawals WHERE original = ?1");
        existing.bind(1, snapshot);
        if (existing.next()) {
            if (existing.string(1) != selection || existing.integer(2) != destination ||
                existing.integer(3) != shared) {
                throw std::runtime_error("This save snapshot already has a withdrawal. Export it first.");
            }
            return {existing.integer(0), ids.size(), true};
        }
    }
    if (!shared) {
        requireUnusedSnapshot(db, save, "SELECT 1 FROM deposits WHERE original = ?1");
    }

    Statement find(db, "SELECT items.record, deposits.era, deposits.hardcore "
                       "FROM items JOIN deposits ON deposits.id = items.deposit_id "
                       "WHERE items.id = ?1 AND NOT EXISTS "
                       "(SELECT 1 FROM withdrawn_items WHERE item_id = items.id)");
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
        records.push_back(find.bytes(0));
        find.reset();
    }

    const auto edited = shared ? insertArchivedItemsInSharedStash(save, records, destination, tables)
        : insertArchivedItems(save, records, destination == 1 ? CharacterDestination::inventory
                                                              : CharacterDestination::personalStash, tables);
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
    transaction.commit();
    return {batch, ids.size(), false};
}

} // namespace

ArchiveBatch withdrawCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                    const std::filesystem::path& filename,
                                    CharacterDestination destination,
                                    std::vector<std::size_t> ids, const GameTables* tables)
{
    const auto page = destination == CharacterDestination::inventory ? 1 : 5;
    return withdrawItems(archive, character, filename, page, false, std::move(ids), tables);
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

std::vector<ArchiveEntry> listArchive(const std::filesystem::path& archive)
{
    Database db(archive, SQLITE_OPEN_READONLY);
    db.execute("BEGIN");
    const auto version = checkSchema(db, false);
    Statement query(db, version == 1 ?
        "SELECT id, deposit_id, source_index, code, quality, level FROM items ORDER BY id" :
        "SELECT id, deposit_id, source_index, code, quality, level FROM items "
        "WHERE NOT EXISTS (SELECT 1 FROM withdrawn_items WHERE item_id = items.id) ORDER BY id");
    std::vector<ArchiveEntry> result;
    while (query.next()) {
        result.push_back({query.integer(0), query.integer(1), static_cast<std::size_t>(query.integer(2)),
                          query.string(3), static_cast<unsigned>(query.integer(4)),
                          static_cast<unsigned>(query.integer(5))});
    }
    return result;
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
    const char* sql = "SELECT filename, edited, 0 FROM deposits WHERE id = ?1";
    if (withdrawal) {
        sql = version == 2 ? "SELECT filename, edited, 0 FROM withdrawals WHERE id = ?1"
                           : "SELECT filename, edited, shared FROM withdrawals WHERE id = ?1";
    }
    Statement query(db, sql);
    query.bind(1, batch);
    if (!query.next()) {
        throw std::runtime_error("Archive batch does not exist");
    }
    const auto name = query.string(0);
    const std::filesystem::path filename{std::u8string(name.begin(), name.end())};
    const bool shared = query.integer(2) != 0;
    checkedFilename(filename, shared);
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

} // namespace bettermule
