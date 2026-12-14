// SPDX-License-Identifier: GPL-3.0-or-later

#include "desktop_game_data.hpp"

#include <CascLib.h>
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace bettermule::desktop {
namespace {

namespace fs = std::filesystem;

bool isFile(const fs::path& path)
{
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool isInstallation(const fs::path& path)
{
    return isFile(path / L"D2R.exe") &&
        (isFile(path / L".build.info") || isFile(path / L"Data" / L".build.config"));
}

fs::path executableFolder()
{
    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!length || length >= module.size()) return {};
    module.resize(length);
    return fs::path{module}.parent_path();
}

fs::path locationFile(std::wstring_view prefix, unsigned version)
{
    const auto folder = executableFolder();
    if (folder.empty() || (version != 99 && version != 105)) return {};
    return folder / (std::wstring{prefix} + std::to_wstring(version) + L".location");
}

fs::path readLocation(const fs::path& file)
{
    if (file.empty()) return {};
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size <= 0 || size > 131072) return {};
    std::u8string bytes(static_cast<std::size_t>(size), u8'\0');
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), size) || bytes.find(u8'\0') != bytes.npos) return {};
    try {
        fs::path path{bytes};
        return path.is_absolute() ? path : fs::path{};
    } catch (const fs::filesystem_error&) {
        return {};
    }
}

bool saveLocation(const fs::path& file, const fs::path& location)
{
    if (file.empty() || (!location.empty() && !location.is_absolute())) return false;
    if (readLocation(file) == location) return true;
    const auto bytes = location.u8string();
    // The preference is optional in read-only folders. Stage it beside the target for an atomic replacement.
    std::array<wchar_t, MAX_PATH> buffer{};
    if (!GetTempFileNameW(file.parent_path().c_str(), L"bml", 0, buffer.data())) return false;
    const fs::path temp{buffer.data()};
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (output && MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    }
    DeleteFileW(temp.c_str());
    return false;
}

fs::path readGameLocation(unsigned version)
{
    auto location = readLocation(locationFile(L"D2R-v", version));
    if (location.empty() || !isInstallation(location)) return {};
    return location;
}

fs::path registeredPath(HKEY hive, const wchar_t* key, const wchar_t* name, DWORD view = 0)
{
    std::wstring value(32768, L'\0');
    DWORD bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(hive, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | view, nullptr,
                     value.data(), &bytes) != ERROR_SUCCESS) return {};
    value.resize(bytes / sizeof(wchar_t) - 1);
    return value;
}

std::vector<fs::path> installations(bool includeRemembered = false)
{
    std::vector<fs::path> candidates;
    const auto add = [&](const fs::path& path) {
        if (!path.empty() && isInstallation(path) &&
            std::ranges::find(candidates, path) == candidates.end()) {
            candidates.push_back(path);
        }
    };
    if (includeRemembered) {
        add(readGameLocation(105));
        add(readGameLocation(99));
    }
    add(fs::current_path());
    add(executableFolder());

    constexpr auto blizzard = L"SOFTWARE\\Blizzard Entertainment\\Diablo II Resurrected";
    add(registeredPath(HKEY_CURRENT_USER, blizzard, L"InstallPath"));
    for (const auto view : {RRF_SUBKEY_WOW6432KEY, RRF_SUBKEY_WOW6464KEY}) {
        add(registeredPath(HKEY_LOCAL_MACHINE, blizzard, L"InstallPath", view));
        add(registeredPath(HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Diablo II Resurrected",
            L"InstallLocation", view));
    }

    constexpr std::array parents{L"", L"Program Files", L"Program Files (x86)", L"Games", L"CGames",
        L"SteamLibrary\\steamapps\\common", L"Program Files (x86)\\Steam\\steamapps\\common"};
    const auto drives = GetLogicalDrives();
    for (unsigned index = 0; index < 26; ++index) {
        if (!(drives & (1u << index))) continue;
        const wchar_t root[]{static_cast<wchar_t>(L'A' + index), L':', L'\\', L'\0'};
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        for (const auto parent : parents) {
            const auto directory = fs::path{root} / parent;
            add(directory / L"Diablo II Resurrected");
            std::error_code error;
            for (fs::directory_iterator entry(directory, fs::directory_options::skip_permission_denied, error), end;
                 !error && entry != end; entry.increment(error)) {
                constexpr std::wstring_view title = L"Diablo II Resurrected";
                const auto name = entry->path().filename().wstring();
                if (_wcsnicmp(name.c_str(), title.data(), title.size()) == 0) add(entry->path());
            }
        }
    }
    return candidates;
}

struct CascFile {
    HANDLE handle{};
    ~CascFile() { if (handle) CascCloseFile(handle); }
};

GameTables fromInstallation(const fs::path& root, unsigned version)
{
    const GameArchive storage(root);
    auto tables = GameTables::fromStreams([&](const char* filename) {
        auto bytes = storage.read(std::string{"global\\excel\\"} + filename, 16 * 1024 * 1024);
        return std::make_unique<std::istringstream>(std::move(bytes));
    });
    const bool warlock = tables.codesForType("warl") != nullptr;
    if (warlock != (version == 105)) {
        throw std::runtime_error(version == 105 ? "This save needs a Reign of the Warlock installation." :
            "This save needs a pre-Warlock D2R installation or matching exported tables.");
    }
    const auto names = storage.read("local\\lng\\strings\\item-names.json", 8 * 1024 * 1024);
    tables.localizeNamedItems(readJsonPairs(names,
        "SELECT value ->> '$.Key', value ->> '$.enUS' FROM json_each(?1)"));
    return tables;
}

} // namespace

std::vector<fs::path> gameArtworkLocations()
{
    return installations(true);
}

fs::path readArchiveDataLocation(unsigned version)
{
    return readLocation(locationFile(L"Archive-data-v", version));
}

bool saveArchiveDataLocation(unsigned version, const fs::path& location)
{
    return saveLocation(locationFile(L"Archive-data-v", version), location);
}

std::unordered_map<std::string, std::string> readJsonPairs(std::string_view json, const char* sql)
{
    if (json.starts_with("\xef\xbb\xbf")) json.remove_prefix(3);
    if (json.empty()) return {};
    sqlite3* connection = nullptr;
    const auto opened = sqlite3_open(":memory:", &connection);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(connection, sqlite3_close);
    if (opened != SQLITE_OK) return {};
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(connection, sql, -1, &statement, nullptr) != SQLITE_OK) return {};
    const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> query(statement, sqlite3_finalize);
    if (sqlite3_bind_text(statement, 1, json.data(), static_cast<int>(json.size()), SQLITE_STATIC) != SQLITE_OK) return {};
    std::unordered_map<std::string, std::string> result;
    for (auto status = sqlite3_step(statement); status != SQLITE_DONE; status = sqlite3_step(statement)) {
        if (status != SQLITE_ROW) return {};
        const auto* key = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
        const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(statement, 1));
        if (key && value && *value) result.try_emplace(key, value);
    }
    return result;
}

void GameArchive::Close::operator()(void* handle) const { CascCloseStorage(handle); }

GameArchive::GameArchive(const fs::path& directory)
{
    const auto metadata = isFile(directory / L".build.info") ? directory / L".build.info" :
                                                               directory / L"Data" / L".build.config";
    CASC_OPEN_STORAGE_ARGS options{};
    options.Size = sizeof(options);
    options.szLocalPath = metadata.c_str();
    HANDLE handle{};
    if (!CascOpenStorageEx(nullptr, &options, false, &handle)) {
        throw std::runtime_error("Cannot open the local D2R game archive (Windows error " +
                                 std::to_string(GetLastError()) + ").");
    }
    handle_.reset(handle);
}

std::string GameArchive::read(const std::string& path, unsigned maxBytes) const
{
    CascFile file;
    const auto name = "data:data\\" + path;
    if (!CascOpenFile(handle_.get(), name.c_str(), 0, CASC_OPEN_BY_NAME, &file.handle) &&
        !CascOpenFile(handle_.get(), name.c_str() + 5, 0, CASC_OPEN_BY_NAME, &file.handle)) return {};

    ULONGLONG size = 0;
    if (!CascGetFileSize64(file.handle, &size) || size == 0 || size > maxBytes) return {};
    std::string bytes(static_cast<std::size_t>(size), '\0');
    DWORD read = 0;
    if (!CascReadFile(file.handle, bytes.data(), static_cast<DWORD>(size), &read) || read != size) return {};
    return bytes;
}

GameTables loadGameTables(const fs::path& directory, unsigned version, fs::path* sourceInstallation)
{
    if (sourceInstallation) sourceInstallation->clear();
    // Keep successful stock installations per save version for the duration of the session.
    static std::unordered_map<unsigned, std::pair<fs::path, GameTables>> automatic;
    static std::mutex cacheMutex;
    const auto remember = [&](const fs::path& installation, GameTables tables) {
        if (sourceInstallation) *sourceInstallation = installation;
        const std::lock_guard lock(cacheMutex);
        return automatic.insert_or_assign(version, std::pair{installation, std::move(tables)}).first->second.second;
    };
    if (!directory.empty()) {
        auto location = directory;
        if (_wcsicmp(location.filename().c_str(), L"D2R.exe") == 0 && isFile(location)) {
            location = location.parent_path();
            if (location.empty()) location = fs::current_path();
        }
        if (isFile(location / L"itemstatcost.txt")) return GameTables::fromDirectory(location);
        if (isInstallation(location)) {
            location = fs::absolute(location).lexically_normal();
            auto tables = fromInstallation(location, version);
            saveLocation(locationFile(L"D2R-v", version), location);
            return remember(location, std::move(tables));
        }
        const auto exported = location / L"data" / L"global" / L"excel";
        if (isFile(exported / L"itemstatcost.txt")) return GameTables::fromDirectory(exported);
        throw std::runtime_error("Use Browse to choose the folder containing D2R.exe or the matching exported tables.");
    }

    {
        const std::lock_guard lock(cacheMutex);
        if (const auto cached = automatic.find(version); cached != automatic.end()) {
            if (sourceInstallation) *sourceInstallation = cached->second.first;
            return cached->second.second;
        }
    }
    std::string lastError;
    const auto preferred = readGameLocation(version);
    if (!preferred.empty()) {
        try {
            return remember(preferred, fromInstallation(preferred, version));
        } catch (const std::runtime_error& error) {
            lastError = error.what();
        }
    }
    for (const auto& installation : installations()) {
        if (installation == preferred) continue;
        try {
            return remember(installation, fromInstallation(installation, version));
        } catch (const std::runtime_error& error) {
            lastError = error.what();
        }
    }
    const auto hint = "Use Browse beside D2R location to choose the game folder, then retry.";
    throw std::runtime_error(lastError.empty() ? std::string{"D2R was not found. "} + hint : lastError + " " + hint);
}

} // namespace bettermule::desktop
