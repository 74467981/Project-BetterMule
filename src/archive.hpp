// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "transfer.hpp"

#include <filesystem>
#include <iosfwd>
#include <optional>

namespace bettermule {

struct MoveFile {
    std::filesystem::path path;
    SaveBuffer original, edited;
};

struct DirectMove {
    std::vector<MoveFile> files;
    WithdrawalPreview preview;
    void publish(const std::filesystem::path& output) const;
};

// Tab zero denotes a character. Item and shared tab numbers start at one.
DirectMove planDirectMove(const std::filesystem::path& source, std::size_t sourceTab,
                          std::vector<std::size_t> indices, std::size_t quantity,
                          const std::filesystem::path& target, std::size_t targetTab,
                          CharacterDestination page, const GameTables& tables);

struct PropertyRange {
    std::string key;
    std::optional<std::int64_t> minimum, maximum;
    bool operator==(const PropertyRange&) const = default;
};

struct ArchiveFilter {
    std::string name, category, query;
    int quality = 0; // 0 is unrestricted, otherwise quality ID + 1.
    std::vector<PropertyRange> ranges;
    bool operator==(const ArchiveFilter&) const = default;
};

// All ranges must match. The last range supplies the comparison value.
std::optional<std::int64_t> matchRanges(std::span<const ItemProperty> properties,
                                        std::span<const PropertyRange> ranges);
std::vector<ArchiveFilter> readArchiveFilters(const std::filesystem::path& archive);
void changeArchiveFilter(const std::filesystem::path& archive, const std::string& name,
                         const ArchiveFilter* expected, const ArchiveFilter* replacement);

struct ArchiveBatch {
    std::int64_t batch;
    std::size_t count;
    bool repeated;
};

struct GoMuleImportFile {
    std::filesystem::path source;
    ArchiveBatch batch{};
    std::string error;
};

struct GoMuleImportReport {
    std::vector<GoMuleImportFile> files;
    std::size_t imported = 0;
    std::size_t repeated = 0;
    std::size_t empty = 0;
    std::size_t failed = 0;
};

struct ArchiveEntry {
    std::int64_t id;
    std::int64_t batch;
    std::size_t sourceIndex;
    std::string code;
    unsigned quality;
    unsigned level;
    std::string category;
    CharacterProfile profile;
    SaveBuffer record; // Present when loading item details alongside the metadata.
    unsigned itemVersion = 105;
};

struct ArchiveRule {
    std::string category;
    std::string type;
    std::string code;
    unsigned quality = 0;
    unsigned minLevel = 0;
    unsigned maxLevel = 127;
    std::optional<CharacterProfile> profile = std::nullopt;
    unsigned itemVersion = 0;

    bool operator==(const ArchiveRule&) const = default;
};

struct ArchiveCategory {
    std::string name;
    std::size_t count;
};

struct ArchiveRuleItemGroup {
    std::string category, code;
    unsigned quality;
    std::size_t count;
    std::size_t incoming = 0;
};

struct ArchiveRuleCategory {
    std::string name;
    std::size_t count, incoming = 0, outgoing = 0;
};

struct ArchiveRuleMove {
    std::string from, to, code;
    unsigned quality;
    std::size_t count;
};

struct ArchiveRulePreview {
    std::vector<ArchiveRuleCategory> categories;
    std::vector<ArchiveRuleItemGroup> items;
    std::size_t moved = 0;
    std::vector<ArchiveRuleMove> moves;
};

struct ArchiveContents {
    std::vector<ArchiveCategory> categories;
    std::vector<ArchiveEntry> items;
};

struct ArchiveExport {
    std::filesystem::path filename;
    SaveBuffer character;
};

struct ArchiveWithdrawal {
    std::int64_t batch;
    std::string filename;
    std::size_t count;
    std::size_t destination;
    bool shared;
};

struct ArchiveDeposit {
    std::int64_t batch;
    std::string filename;
    std::size_t count;
    std::size_t sharedTab;
    bool stacked;
};

enum class GoldDirection { deposit, withdraw };

struct GoldTransfer {
    std::int64_t batch;
    std::string balance;
    std::uint32_t saveGold;
    bool repeated;
};

struct GoldTransferEntry {
    std::int64_t batch;
    std::string filename;
    std::int64_t target;
    std::uint32_t amount;
    bool deposit;
};

ArchiveBatch depositCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                     const std::filesystem::path& filename,
                                     std::vector<std::size_t> indices, const GameTables* tables);
ArchiveBatch depositSharedItems(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::vector<std::size_t> indices, const GameTables* tables);
ArchiveBatch depositSharedStack(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::size_t item, std::size_t quantity, const GameTables& tables);
ArchiveBatch importGoMuleItems(const std::filesystem::path& archive, SaveBytes stash,
                              const std::filesystem::path& source, CharacterProfile profile,
                              const GameTables& tables);
GoMuleImportReport importGoMuleCollection(const std::filesystem::path& archive,
                                          const std::filesystem::path& source,
                                          CharacterProfile profile,
                                          const GameTables& tables, bool preview = false);
ArchiveBatch withdrawCharacterItems(const std::filesystem::path& archive, SaveBytes character,
                                    const std::filesystem::path& filename,
                                    CharacterDestination destination,
                                    std::vector<std::size_t> ids, const GameTables* tables);
ArchiveBatch withdrawSharedItems(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::vector<std::size_t> ids, const GameTables* tables);
// Preview placement record indexes refer to the IDs in ascending order.
WithdrawalPreview previewArchiveWithdrawal(const std::filesystem::path& archive, SaveBytes save,
                                           const std::filesystem::path& filename, std::int64_t destination,
                                           bool shared, std::vector<std::size_t> ids, const GameTables* tables,
                                           bool allowPartialPreview = false);
std::string readArchiveRuleText(const std::filesystem::path& archive);
std::vector<ArchiveRule> parseArchiveRules(std::istream& input);
std::string formatArchiveRules(std::span<const ArchiveRule> rules);
ArchiveRulePreview previewArchiveRules(const std::filesystem::path& archive,
                                       std::span<const ArchiveRule> rules, const GameTables* tables = nullptr,
                                       bool detailed = false);
std::size_t setArchiveRules(const std::filesystem::path& archive, std::string_view text,
                            const GameTables* tables = nullptr, std::optional<std::string_view> expected = std::nullopt);
std::vector<ArchiveCategory> listArchiveCategories(const std::filesystem::path& archive);
std::vector<ArchiveEntry> listArchive(const std::filesystem::path& archive, const std::string& category = {},
                                      bool includeRecords = false);
ArchiveContents readArchiveContents(const std::filesystem::path& archive);
std::filesystem::path backupArchive(const std::filesystem::path& archive, const std::filesystem::path& outputDirectory);
ArchiveExport readArchiveExport(const std::filesystem::path& archive, std::int64_t batch);
ArchiveExport readWithdrawalExport(const std::filesystem::path& archive, std::int64_t batch);
std::vector<ArchiveWithdrawal> listArchiveWithdrawals(const std::filesystem::path& archive);
std::vector<ArchiveDeposit> listArchiveDeposits(const std::filesystem::path& archive);
std::string readGoldBalance(const std::filesystem::path& archive, CharacterProfile profile);
GoldTransfer transferSharedGold(const std::filesystem::path& archive, SaveBytes stash,
                                 const std::filesystem::path& filename, std::size_t tab,
                                 std::uint32_t amount, GoldDirection direction);
GoldTransfer transferCharacterGold(const std::filesystem::path& archive, SaveBytes character,
                                    const std::filesystem::path& filename, CharacterGoldSlot slot,
                                    std::uint32_t amount, GoldDirection direction);
ArchiveExport readGoldExport(const std::filesystem::path& archive, std::int64_t batch);
std::vector<GoldTransferEntry> listGoldTransfers(const std::filesystem::path& archive);

} // namespace bettermule
