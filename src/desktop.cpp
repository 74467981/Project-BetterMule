// SPDX-License-Identifier: GPL-3.0-or-later

#define NOMINMAX
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include "archive.hpp"
#include "collection_view.hpp"
#include "desktop_game_data.hpp"
#include "desktop_ui.hpp"
#include "item_view.hpp"
#include "rule_edit.hpp"
#include "rule_preview.hpp"
#include "storage_artwork.hpp"
#include "storage_interaction.hpp"
#include "text_report.hpp"
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cwctype>
#include <future>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace {

namespace fs = std::filesystem;

enum Control { openArchive = 101, refreshArchive, categoryList, searchBox, itemList,
               focusSearch, archivePath, focusArchivePath, previousPage, nextPage, importPane, startImport,
               importSource, importTables, importProfile, importResults, characterPreview,
               withdrawPane, clearPicks, withdrawTarget, withdrawFile, withdrawTables, withdrawOutput,
               withdrawTab, discoverTabs, executeWithdrawal, editRules, cancelRules, saveRules,
               openHistory, closeHistory, historyList, exportHistory,
               openGold, closeGold, goldFile, goldRead, goldTab, goldDeposit, goldWithdraw, goldRecover,
               historyKind, openBackup, closeBackup, startBackup, archiveView, archiveQuality, previewWithdrawal,
               appendRule, previewRules, editRuleText, editRuleTables,
               archiveProperty, propertyMinimum, propertyMaximum, clearFilters,
               pinRange, showRanges, loadFilter, saveFilter, deleteFilter, previewImport, browseImportTables,
               browseWithdrawalTables, browseRuleTables, togglePagePicks, togglePickReview, exportReport,
               exportCollection, compareSubset, browseProfile, useMatchingPicks, clearProfilePicks,
               chooseWithdrawalFile, openWithdrawalCopy, openHistoryCopy, browseWithdrawalOutput, browseHistoryOutput,
               browseGoldOutput, openGoldCopy, archiveData, moveRuleUp, moveRuleDown, importRuleDraft, exportRuleDraft,
               toggleRule, addStarterRules, hideEmptyCategories, browseFormat, continueWithdrawal };
constexpr UINT_PTR importTimer = 1;
constexpr UINT_PTR backupTimer = 2;
constexpr UINT refreshPickReview = WM_APP + 5;

constexpr wchar_t windowClass[] = L"BetterMuleArchiveWindow";
constexpr std::array columnNames{L"Code", L"Value", L"Quality", L"Level", L"Category", L"Item ID", L"Batch", L"Profile"};
constexpr std::size_t pageSize = 100;

using bettermule::desktop::qualityNames;
using bettermule::desktop::profileChoices;
using bettermule::desktop::profileName;
using bettermule::desktop::readPath;
using bettermule::desktop::readText;
using bettermule::desktop::wide;
using bettermule::desktop::utf8;
using bettermule::ArchiveFilter;
using bettermule::PropertyRange;

struct Row {
    std::array<std::wstring, columnNames.size()> cells;
    std::size_t category;
    std::size_t id;
    std::wstring name, searchName;
    unsigned quality;
    bettermule::SaveBuffer record;
    std::vector<bettermule::ItemProperty> properties;
    std::optional<unsigned> namedItemId;
    bettermule::CharacterProfile profile;
    bool unreadable;
    unsigned itemVersion;
    std::optional<std::int64_t> match = std::nullopt;
};

struct PropertyChoice {
    std::string key;
    std::wstring label;
};

std::wstring trimmed(HWND field)
{
    const auto text = readText(field);
    const auto first = text.find_first_not_of(L" \t");
    return first == text.npos ? std::wstring{} : text.substr(first, text.find_last_not_of(L" \t") - first + 1);
}

struct GoldTarget {
    std::int64_t id;
    std::uint32_t gold;
    std::uint32_t room;
};

std::wstring goldTargetName(std::int64_t id)
{
    if (id > 0) return L"Tab " + std::to_wstring(id);
    return id == static_cast<std::int64_t>(bettermule::CharacterGoldSlot::wallet) ? L"Wallet" : L"Personal stash";
}

class ArchiveWindow {
public:
    ArchiveWindow() = default;
    ArchiveWindow(const ArchiveWindow&) = delete;
    ArchiveWindow& operator=(const ArchiveWindow&) = delete;

    ~ArchiveWindow()
    {
        if (font_) DeleteObject(font_);
        if (titleFont_) DeleteObject(titleFont_);
    }

    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<ArchiveWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<ArchiveWindow*>(creation->lpCreateParams);
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self) {
            try {
                return self->handle(message, wParam, lParam);
            } catch (const std::exception& error) {
                if (message == WM_CREATE) {
                    MessageBoxW(window, wide(error.what()).c_str(), L"BetterMule", MB_OK | MB_ICONERROR);
                    return -1;
                }
                self->showError(error.what());
                return 0;
            }
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void showError(std::string_view message)
    {
        if (backupVisible_) {
            SetWindowTextW(backupStatus_, wide(message).c_str());
            return;
        }
        if (goldVisible_) {
            SetWindowTextW(goldStatus_, wide(message).c_str());
            return;
        }
        if (historyVisible_) {
            SetWindowTextW(historyStatus_, wide(message).c_str());
            return;
        }
        if (rulesVisible_) {
            SetWindowTextW(rulesStatus_, wide(message).c_str());
            return;
        }
        if (withdrawVisible_ && pendingWithdrawal_) {
            const auto report = L"Withdrawal " + std::to_wstring(pendingWithdrawal_->batch) +
                L" was recorded. Retry export now or export later from Item history.\r\n" + wide(message);
            SetWindowTextW(withdrawalReport_, report.c_str());
            return;
        }
        SetWindowTextW(withdrawVisible_ ? withdrawalReport_ : importVisible_ ? importReport_ : status_,
                       wide(message).c_str());
    }

    void openFile(const fs::path& path)
    {
        if (bettermule::desktop::isStoragePath(path)) {
            openStorage({path}, readPath(tables_));
            return;
        }
        load(path);
    }

    void openStorage(const bettermule::desktop::StorageOpenRequest& request, const fs::path& tables)
    {
        const auto existing = std::ranges::find_if(storageWindows_, [&](HWND storage) {
            return SendMessageW(storage, bettermule::desktop::storageMatches, 0,
                                reinterpret_cast<LPARAM>(&request.file)) != FALSE;
        });
        if (existing != storageWindows_.end()) focusStorage(*existing);
        else SendMessageW(newStorage(tables), bettermule::desktop::openStorageFile, 0, reinterpret_cast<LPARAM>(&request));
    }

    struct ExportedCopy {
        fs::path file, tables;
        std::size_t tab;
    };

    void openExportedCopy(const ExportedCopy& copy)
    {
        if (!fs::is_regular_file(copy.file)) throw std::runtime_error("The exported save is no longer at its recorded path.");
        openStorage({copy.file, copy.tab, true}, copy.tables);
    }

    struct ArchiveData {
        fs::path overrideDirectory, directory, installation;
        std::optional<bettermule::GameTables> tables;
    };

    const bettermule::GameTables* archiveTables(unsigned version) const
    {
        const auto& data = version == 99 ? legacyArchiveData_ : modernArchiveData_;
        return data.tables ? &*data.tables : nullptr;
    }

    void loadArchiveData(ArchiveData& data, unsigned version, const fs::path& defaultDirectory)
    {
        const auto tryLocation = [&](const fs::path& directory) {
            if (data.tables && data.directory == directory) return true;
            fs::path installation;
            try {
                data.tables = bettermule::desktop::loadGameTables(directory, version, &installation);
            } catch (const std::runtime_error&) {
                return false;
            }
            data.directory = directory;
            data.installation = std::move(installation);
            return true;
        };
        if (!data.overrideDirectory.empty() && tryLocation(data.overrideDirectory)) return;
        if (tryLocation(defaultDirectory)) return;
        if (!defaultDirectory.empty() && tryLocation({})) return;
        data.tables.reset();
        data.installation.clear();
    }

    void chooseArchiveData()
    {
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot show the archive item data menu.");
        constexpr UINT legacy = 1, modern = 2, reset = 3;
        AppendMenuW(menu, MF_STRING, legacy, L"Choose v99 Expansion data…");
        AppendMenuW(menu, MF_STRING, modern, L"Choose v105 data…");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, reset, L"Reset archive data choices");
        RECT anchor{};
        GetWindowRect(archiveDataButton_, &anchor);
        const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, anchor.left, anchor.bottom,
                                           0, window_, nullptr);
        DestroyMenu(menu);
        if (!choice) return;
        bool saved;
        if (choice == reset) {
            const bool legacyReset = bettermule::desktop::saveArchiveDataLocation(99, {});
            const bool modernReset = bettermule::desktop::saveArchiveDataLocation(105, {});
            saved = legacyReset && modernReset;
            legacyArchiveData_ = {};
            modernArchiveData_ = {};
        } else {
            auto& data = choice == legacy ? legacyArchiveData_ : modernArchiveData_;
            const auto directory = bettermule::desktop::chooseFolder(window_, choice == legacy ?
                L"Choose the v99 Expansion installation or matching tables" :
                L"Choose the v105 installation or matching tables", data.overrideDirectory);
            if (directory.empty()) return;
            const unsigned version = choice == legacy ? 99 : 105;
            fs::path installation;
            auto tables = bettermule::desktop::loadGameTables(directory, version, &installation);
            data = {directory, directory, std::move(installation), std::move(tables)};
            saved = bettermule::desktop::saveArchiveDataLocation(version, directory);
        }
        if (!path_.empty()) load(path_);
        if (!saved) {
            MessageBoxW(window_, L"The archive data change applies to this session. BetterMule could not save it "
                L"beside the executable.", L"Archive item data", MB_OK | MB_ICONINFORMATION);
        }
    }

    void load(const fs::path& path)
    {
        auto contents = bettermule::readArchiveContents(path);
        loadArchiveData(modernArchiveData_, 105, readPath(tables_));
        const bool hasLegacy = std::ranges::any_of(contents.items, [](const auto& item) { return item.itemVersion == 99; });
        if (hasLegacy) loadArchiveData(legacyArchiveData_, 99, {});
        const auto& installation = hasLegacy && modernArchiveData_.installation.empty() ?
            legacyArchiveData_.installation : modernArchiveData_.installation;
        artwork_.load({}, installation, false);
        std::unordered_map<std::string_view, std::size_t> categoryIndices;
        std::vector<std::wstring> categories;
        categories.reserve(contents.categories.size() + 1);
        categories.push_back(L"");
        for (const auto& category : contents.categories) {
            categoryIndices.emplace(category.name, categories.size());
            categories.push_back(wide(category.name));
        }
        std::vector<Row> rows;
        rows.reserve(contents.items.size());
        std::set<std::string> keys;
        for (auto& item : contents.items) {
            const auto quality = item.quality < qualityNames.size() ? item.quality : 0;
            const auto category = categoryIndices.at(item.category);
            const auto* tables = archiveTables(item.itemVersion);
            auto name = wide(tables ? tables->itemName(item.code) : item.code);
            auto searchName = name;
            std::vector<bettermule::ItemProperty> properties;
            std::optional<unsigned> namedItemId;
            bool unreadable = !tables;
            if (tables) {
                try {
                    const auto record = bettermule::readArchivedItem(item.record, tables, item.itemVersion);
                    if (record.code != item.code) throw std::runtime_error("Archive item code does not match");
                    properties = bettermule::itemProperties(record, *tables);
                    for (const auto& property : properties) keys.insert(property.key);
                    if (const auto* named = bettermule::desktop::resolveNamedItem(record, *tables)) {
                        namedItemId = record.namedItemId;
                        name = wide(named->name);
                        searchName += L"\n" + name + L"\n" + wide(named->set);
                    }
                } catch (const std::runtime_error&) {
                    // Keep the stored metadata available for ordinary searches.
                    unreadable = true;
                }
            }
            std::ranges::transform(searchName, searchName.begin(), [](wchar_t ch) {
                return static_cast<wchar_t>(std::towlower(ch));
            });
            rows.push_back({{wide(item.code), L"", qualityNames[quality], std::to_wstring(item.level), categories[category],
                             std::to_wstring(item.id), std::to_wstring(item.batch), profileName(item.profile)}, category,
                            static_cast<std::size_t>(item.id), std::move(name), std::move(searchName), quality,
                            std::move(item.record), std::move(properties), namedItemId, item.profile, unreadable,
                            item.itemVersion});
        }

        const bool sameArchive = path_ == path;
        if (!sameArchive) {
            reviewingPicks_ = false;
            copyLookup_.reset();
            batchCompareKey_.clear();
            collectionScope_ = 0;
        }
        std::set<std::size_t> retained;
        if (sameArchive) {
            for (const auto& row : rows) {
                if (picks_.contains(row.id)) retained.insert(row.id);
            }
        }
        picks_.swap(retained);
        auto selected = categories.begin();
        if (sameArchive) {
            selected = std::ranges::find(categories, categoryNames_[selectedCategory()]);
        }
        const auto selection = selected == categories.end() ? 0 : selected - categories.begin();
        resetGridHover();
        gridItems_.clear();
        visible_.clear();
        path_ = path;
        rows_ = std::move(rows);
        categoryNames_ = std::move(categories);
        EnableWindow(refresh_, TRUE);
        EnableWindow(categories_, TRUE);
        EnableWindow(hideEmptyCategories_, TRUE);
        EnableWindow(search_, TRUE);
        EnableWindow(browseProfile_, TRUE);
        EnableWindow(formatFilter_, TRUE);
        EnableWindow(clearFilters_, TRUE);
        SetWindowTextW(pathEntry_, path_.c_str());
        if (!sameArchive) resetFilters();
        refreshCategoryCounts(static_cast<std::size_t>(selection));
        populateProperties(std::move(keys), sameArchive);
        EnableWindow(rulesButton_, TRUE);
        EnableWindow(historyButton_, TRUE);
        EnableWindow(collectionReport_, TRUE);
        EnableWindow(goldButton_, TRUE);
        EnableWindow(backupButton_, TRUE);
        if (browsing()) {
            showBrowser(true);
            filter();
        }
        refreshFilters(sameArchive ? trimmed(filterName_) : L"");
    }

private:
    struct CopyLookup {
        std::wstring name;
        std::set<std::size_t> ids;
        std::size_t returnPage;
        std::string compareKey;
    };

    bool reviewingBatch() const { return reviewingPicks_ && !copyLookup_; }
    bool showingSubset() const { return reviewingPicks_ || copyLookup_.has_value(); }
    const std::set<std::size_t>& subsetIds() const { return copyLookup_ ? copyLookup_->ids : picks_; }
    std::string& subsetCompareKey() { return copyLookup_ ? copyLookup_->compareKey : batchCompareKey_; }

    bool browsing() const
    {
        return !importVisible_ && !withdrawVisible_ && !rulesVisible_ && !historyVisible_ && !goldVisible_ &&
               !backupVisible_;
    }
    HWND makeControl(DWORD extended, const wchar_t* type, const wchar_t* label, DWORD style, int id = 0)
    {
        const auto control = CreateWindowExW(extended, type, label, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                                             window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                             GetModuleHandleW(nullptr), nullptr);
        if (!control) {
            throw std::runtime_error("Cannot create desktop controls.");
        }
        return control;
    }

    void createControls()
    {
        legacyArchiveData_.overrideDirectory = bettermule::desktop::readArchiveDataLocation(99);
        modernArchiveData_.overrideDirectory = bettermule::desktop::readArchiveDataLocation(105);
        dpi_ = GetDpiForWindow(window_);
        title_ = makeControl(0, L"STATIC", L"Archive", SS_LEFT);
        open_ = makeControl(0, L"BUTTON", L"&Open file", WS_TABSTOP | BS_PUSHBUTTON, openArchive);
        refresh_ = makeControl(0, L"BUTTON", L"&Refresh", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, refreshArchive);
        importButton_ = makeControl(0, L"BUTTON", L"Import GoMule", WS_TABSTOP | BS_PUSHBUTTON, importPane);
        characterButton_ = makeControl(0, L"BUTTON", L"Storage windows", WS_TABSTOP | BS_PUSHBUTTON, characterPreview);
        archiveDataButton_ = makeControl(0, L"BUTTON", L"Item data…", WS_TABSTOP | BS_PUSHBUTTON, archiveData);
        pathLabel_ = makeControl(0, L"STATIC", L"Archive file", SS_LEFT);
        pathEntry_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, archivePath);
        SendMessageW(pathEntry_, EM_SETLIMITTEXT, 32767, 0);
        categoryLabel_ = makeControl(0, L"STATIC", L"Categories", SS_LEFT);
        hideEmptyCategories_ = makeControl(0, L"BUTTON", L"Hide empty", WS_TABSTOP | BS_AUTOCHECKBOX | WS_DISABLED,
                                           hideEmptyCategories);
        categories_ = makeControl(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | WS_DISABLED |
                                  LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, categoryList);
        searchLabel_ = makeControl(0, L"STATIC", L"Search", SS_LEFT);
        search_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | WS_DISABLED | ES_AUTOHSCROLL, searchBox);
        SendMessageW(search_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Name, item code, or ID"));
        browseProfile_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_DISABLED | CBS_DROPDOWNLIST, browseProfile);
        for (const auto& choice : profileChoices)
            SendMessageW(browseProfile_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.label));
        SendMessageW(browseProfile_, CB_SETCURSEL, 0, 0);
        formatFilter_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_DISABLED | CBS_DROPDOWNLIST, browseFormat);
        for (const auto label : {L"Any format", L"v99", L"v105"})
            SendMessageW(formatFilter_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        SendMessageW(formatFilter_, CB_SETCURSEL, 0, 0);
        qualityFilter_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, archiveQuality);
        SendMessageW(qualityFilter_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Any quality"));
        for (const auto label : qualityNames) SendMessageW(qualityFilter_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        SendMessageW(qualityFilter_, CB_SETCURSEL, 0, 0);
        viewChoice_ = makeControl(0, L"BUTTON", L"List view", WS_TABSTOP | BS_PUSHBUTTON, archiveView);
        propertyFilter_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | WS_DISABLED |
                                      CBS_DROPDOWNLIST, archiveProperty);
        SendMessageW(propertyFilter_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Any property"));
        SendMessageW(propertyFilter_, CB_SETCURSEL, 0, 0);
        minLabel_ = makeControl(0, L"STATIC", L"Min", SS_LEFT);
        minValue_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | WS_DISABLED | ES_AUTOHSCROLL,
                                propertyMinimum);
        maxLabel_ = makeControl(0, L"STATIC", L"Max", SS_LEFT);
        maxValue_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | WS_DISABLED | ES_AUTOHSCROLL,
                                propertyMaximum);
        clearFilters_ = makeControl(0, L"BUTTON", L"Reset filters", WS_TABSTOP | WS_DISABLED | BS_PUSHBUTTON,
                                    clearFilters);
        const auto button = WS_TABSTOP | WS_DISABLED | BS_PUSHBUTTON;
        pin_ = makeControl(0, L"BUTTON", L"+ Pin", button, pinRange);
        pinnedMenu_ = makeControl(0, L"BUTTON", L"Pinned (0) ▾", button, showRanges);
        filterName_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_DISABLED | WS_VSCROLL |
                                  CBS_DROPDOWN | CBS_AUTOHSCROLL);
        SendMessageW(filterName_, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"Filter name"));
        filterLoad_ = makeControl(0, L"BUTTON", L"Load", button, loadFilter);
        filterSave_ = makeControl(0, L"BUTTON", L"Save", button, saveFilter);
        filterDelete_ = makeControl(0, L"BUTTON", L"Delete", button, deleteFilter);
        grid_ = makeControl(WS_EX_CLIENTEDGE, L"STATIC", L"Archive item grid", 0);
        if (!SetWindowSubclass(grid_, gridDispatch, 1, reinterpret_cast<DWORD_PTR>(this))) {
            throw std::runtime_error("Cannot initialize the archive grid.");
        }
        status_ = makeControl(0, L"STATIC", L"Open or drop an offline save or archive.",
                              SS_LEFT | SS_NOPREFIX);
        markStatus_ = makeControl(0, L"STATIC", L"", SS_LEFT | SS_NOPREFIX);
        items_ = makeControl(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT |
                             LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, itemList);
        ShowWindow(items_, SW_HIDE);
        previous_ = makeControl(0, L"BUTTON", L"Previous", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, previousPage);
        next_ = makeControl(0, L"BUTTON", L"Next", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, nextPage);
        pagePicks_ = makeControl(0, L"BUTTON", L"Select page", WS_TABSTOP | BS_SPLITBUTTON | WS_DISABLED, togglePagePicks);
        withdraw_ = makeControl(0, L"BUTTON", L"Withdraw selected", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, withdrawPane);
        clearPicks_ = makeControl(0, L"BUTTON", L"Clear all", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, clearPicks);
        reviewPicks_ = makeControl(0, L"BUTTON", L"Review batch", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, togglePickReview);
        report_ = makeControl(0, L"BUTTON", L"Item report…", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, exportReport);
        collectionReport_ = makeControl(0, L"BUTTON", L"Collection…", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, exportCollection);
        reviewLabel_ = makeControl(0, L"STATIC", L"", SS_LEFT | SS_NOPREFIX);
        reviewProfiles_ = makeControl(0, L"EDIT", L"", WS_TABSTOP | ES_MULTILINE | ES_READONLY | WS_VSCROLL);
        clearProfilePicks_ = makeControl(0, L"BUTTON", L"Clear group…", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
                                         clearProfilePicks);
        subsetPropertyLabel_ = makeControl(0, L"STATIC", L"Compare by", SS_LEFT);
        subsetProperty_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, compareSubset);
        sourceLabel_ = makeControl(0, L"STATIC", L"GoMule file or folder", SS_LEFT);
        source_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, importSource);
        tablesLabel_ = makeControl(0, L"STATIC", L"D2R location", SS_LEFT);
        tables_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, importTables);
        tablesBrowse_ = makeControl(0, L"BUTTON", L"Browse…", WS_TABSTOP | BS_PUSHBUTTON, browseImportTables);
        profileLabel_ = makeControl(0, L"STATIC", L"Collection profile", SS_LEFT);
        profile_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, importProfile);
        SendMessageW(profile_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Select a profile"));
        for (const auto& choice : std::span{profileChoices}.subspan(1))
            SendMessageW(profile_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.label));
        SendMessageW(profile_, CB_SETCURSEL, 0, 0);
        runImport_ = makeControl(0, L"BUTTON", L"Import items", WS_TABSTOP | BS_PUSHBUTTON, startImport);
        previewImport_ = makeControl(0, L"BUTTON", L"Check files", WS_TABSTOP | BS_PUSHBUTTON, previewImport);
        importReport_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"Enter an archive path and a GoMule source. D2R is detected automatically when its location is blank.",
                                    WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                    importResults);
        withdrawalBack_ = makeControl(0, L"BUTTON", L"Back to archive", WS_TABSTOP | BS_PUSHBUTTON, withdrawPane);
        withdrawalOpenCopy_ = makeControl(0, L"BUTTON", L"Open last export", WS_TABSTOP | BS_PUSHBUTTON, openWithdrawalCopy);
        withdrawalContinue_ = makeControl(0, L"BUTTON", L"Use last export", WS_TABSTOP | BS_PUSHBUTTON, continueWithdrawal);
        withdrawalFileLabel_ = makeControl(0, L"STATIC", L"Destination save", SS_LEFT);
        withdrawalFile_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, withdrawFile);
        withdrawalChooseFile_ = makeControl(0, L"BUTTON", L"Choose save…", WS_TABSTOP | BS_PUSHBUTTON, chooseWithdrawalFile);
        withdrawalTablesLabel_ = makeControl(0, L"STATIC", L"D2R location", SS_LEFT);
        withdrawalTables_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, withdrawTables);
        withdrawalTablesBrowse_ = makeControl(0, L"BUTTON", L"Browse…", WS_TABSTOP | BS_PUSHBUTTON, browseWithdrawalTables);
        withdrawalOutLabel_ = makeControl(0, L"STATIC", L"New export folder", SS_LEFT);
        withdrawalOut_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, withdrawOutput);
        withdrawalOutBrowse_ = makeControl(0, L"BUTTON", L"Choose parent…", WS_TABSTOP | BS_PUSHBUTTON,
                                           browseWithdrawalOutput);
        withdrawalTargetLabel_ = makeControl(0, L"STATIC", L"Place items in", SS_LEFT);
        withdrawalTarget_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, withdrawTarget);
        for (const auto* label : {L"Inventory", L"Personal stash", L"Shared stash", L"Horadric Cube"}) {
            SendMessageW(withdrawalTarget_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        SendMessageW(withdrawalTarget_, CB_SETCURSEL, 0, 0);
        withdrawalTab_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, withdrawTab);
        withdrawalReadTabs_ = makeControl(0, L"BUTTON", L"Read shared tabs", WS_TABSTOP | BS_PUSHBUTTON, discoverTabs);
        withdrawalRun_ = makeControl(0, L"BUTTON", L"Withdraw items", WS_TABSTOP | BS_PUSHBUTTON, executeWithdrawal);
        withdrawalPreview_ = makeControl(0, L"BUTTON", L"Preview placement", WS_TABSTOP | BS_PUSHBUTTON, previewWithdrawal);
        withdrawalUseMatching_ = makeControl(0, L"BUTTON", L"Use matching items", WS_TABSTOP | BS_PUSHBUTTON,
                                             useMatchingPicks);
        ShowWindow(withdrawalUseMatching_, SW_HIDE);
        withdrawalGrid_ = makeControl(0, L"STATIC", L"Placement preview", SS_OWNERDRAW);
        withdrawalReport_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
        rulesButton_ = makeControl(0, L"BUTTON", L"Sorting rules", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, editRules);
        rulesCancel_ = makeControl(0, L"BUTTON", L"Back to archive", WS_TABSTOP | BS_PUSHBUTTON, cancelRules);
        rulesTablesLabel_ = makeControl(0, L"STATIC", L"D2R location", SS_LEFT);
        rulesTables_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, editRuleTables);
        SendMessageW(rulesTables_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Only needed for type rules"));
        rulesTablesBrowse_ = makeControl(0, L"BUTTON", L"Browse…", WS_TABSTOP | BS_PUSHBUTTON, browseRuleTables);
        constexpr std::array fields{L"Category", L"Type code", L"Item code", L"Quality", L"Min level", L"Max level",
                                    L"Profile", L"Item format"};
        for (std::size_t index = 0; index < fields.size(); ++index) {
            ruleLabels_[index] = makeControl(0, L"STATIC", fields[index], SS_LEFT);
            ruleFields_[index] = index == 3 || index >= 6 ?
                makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST) :
                makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL);
        }
        SendMessageW(ruleFields_[3], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Any quality"));
        for (std::size_t index = 1; index < qualityNames.size(); ++index) {
            SendMessageW(ruleFields_[3], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(qualityNames[index]));
        }
        SendMessageW(ruleFields_[3], CB_SETCURSEL, 0, 0);
        for (const auto label : {L"Any profile", L"expansion-sc", L"expansion-hc", L"warlock-sc", L"warlock-hc"})
            SendMessageW(ruleFields_[6], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        for (const auto label : {L"Any format", L"99", L"105"})
            SendMessageW(ruleFields_[7], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        SendMessageW(ruleFields_[6], CB_SETCURSEL, 0, 0);
        SendMessageW(ruleFields_[7], CB_SETCURSEL, 0, 0);
        SendMessageW(ruleFields_[1], EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"e.g. rune"));
        SendMessageW(ruleFields_[2], EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"e.g. r01"));
        rulesAppend_ = makeControl(0, L"BUTTON", L"Add rule", WS_TABSTOP | BS_PUSHBUTTON, appendRule);
        ruleUp_ = makeControl(0, L"BUTTON", L"Move up", WS_TABSTOP | BS_PUSHBUTTON, moveRuleUp);
        ruleDown_ = makeControl(0, L"BUTTON", L"Move down", WS_TABSTOP | BS_PUSHBUTTON, moveRuleDown);
        ruleImport_ = makeControl(0, L"BUTTON", L"Import…", WS_TABSTOP | BS_PUSHBUTTON, importRuleDraft);
        ruleExport_ = makeControl(0, L"BUTTON", L"Export…", WS_TABSTOP | BS_PUSHBUTTON, exportRuleDraft);
        ruleToggle_ = makeControl(0, L"BUTTON", L"Enable / disable", WS_TABSTOP | BS_PUSHBUTTON, toggleRule);
        ruleStarter_ = makeControl(0, L"BUTTON", L"Add starter rules", WS_TABSTOP | BS_PUSHBUTTON, addStarterRules);
        rulesText_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
                                 editRuleText);
        SendMessageW(rulesText_, EM_SETLIMITTEXT, 0, 0);
        rulesHelp_ = makeControl(0, L"STATIC",
            L"First match wins. Select a line to move or toggle it.", SS_LEFT);
        rulesPreview_ = makeControl(0, L"BUTTON", L"Preview categories", WS_TABSTOP | BS_PUSHBUTTON, previewRules);
        rulesSave_ = makeControl(0, L"BUTTON", L"Apply rules", WS_TABSTOP | BS_PUSHBUTTON, saveRules);
        rulesStatus_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                   WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY);
        historyButton_ = makeControl(0, L"BUTTON", L"Item history", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
                                     openHistory);
        historyBack_ = makeControl(0, L"BUTTON", L"Back to archive", WS_TABSTOP | BS_PUSHBUTTON, closeHistory);
        historyKindLabel_ = makeControl(0, L"STATIC", L"Operation", SS_LEFT);
        historyKind_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, historyKind);
        SendMessageW(historyKind_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Withdrawals"));
        SendMessageW(historyKind_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Deposits"));
        SendMessageW(historyKind_, CB_SETCURSEL, 0, 0);
        historyListLabel_ = makeControl(0, L"STATIC", L"Recorded operations", SS_LEFT);
        historyList_ = makeControl(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                   WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                                   historyList);
        ListView_SetExtendedListViewStyle(historyList_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        constexpr std::array historyColumns{L"Batch", L"Save", L"Destination", L"Items"};
        for (std::size_t index = 0; index < historyColumns.size(); ++index) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT;
            column.pszText = const_cast<wchar_t*>(historyColumns[index]);
            ListView_InsertColumn(historyList_, static_cast<int>(index), &column);
        }
        historyOutLabel_ = makeControl(0, L"STATIC", L"New export folder", SS_LEFT);
        historyOut_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL);
        historyOutBrowse_ = makeControl(0, L"BUTTON", L"Choose parent…", WS_TABSTOP | BS_PUSHBUTTON, browseHistoryOutput);
        historyExport_ = makeControl(0, L"BUTTON", L"Export save copy", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
                                      exportHistory);
        historyOpenCopy_ = makeControl(0, L"BUTTON", L"Open last export", WS_TABSTOP | BS_PUSHBUTTON, openHistoryCopy);
        historyStatus_ = makeControl(0, L"STATIC", L"", SS_LEFT | SS_NOPREFIX);
        goldButton_ = makeControl(0, L"BUTTON", L"Gold bank", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, openGold);
        goldBack_ = makeControl(0, L"BUTTON", L"Back to archive", WS_TABSTOP | BS_PUSHBUTTON, closeGold);
        goldFileLabel_ = makeControl(0, L"STATIC", L"Character or stash file", SS_LEFT);
        goldFile_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, goldFile);
        goldRead_ = makeControl(0, L"BUTTON", L"Read save", WS_TABSTOP | BS_PUSHBUTTON, goldRead);
        goldTabLabel_ = makeControl(0, L"STATIC", L"Gold source or target", SS_LEFT);
        goldTab_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, goldTab);
        goldAmountLabel_ = makeControl(0, L"STATIC", L"Gold amount", SS_LEFT);
        goldAmount_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER);
        SendMessageW(goldAmount_, EM_SETLIMITTEXT, 10, 0);
        goldDeposit_ = makeControl(0, L"BUTTON", L"Deposit to bank", WS_TABSTOP | BS_PUSHBUTTON, goldDeposit);
        goldWithdraw_ = makeControl(0, L"BUTTON", L"Withdraw from bank", WS_TABSTOP | BS_PUSHBUTTON, goldWithdraw);
        goldOutLabel_ = makeControl(0, L"STATIC", L"New export folder", SS_LEFT);
        goldOut_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL);
        goldOutBrowse_ = makeControl(0, L"BUTTON", L"Choose parent…", WS_TABSTOP | BS_PUSHBUTTON, browseGoldOutput);
        goldOpenCopy_ = makeControl(0, L"BUTTON", L"Open last export", WS_TABSTOP | BS_PUSHBUTTON, openGoldCopy);
        goldHistoryLabel_ = makeControl(0, L"STATIC", L"Recorded transfers", SS_LEFT);
        goldHistory_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST);
        goldRecover_ = makeControl(0, L"BUTTON", L"Export saved copy", WS_TABSTOP | BS_PUSHBUTTON, goldRecover);
        goldBalanceLabel_ = makeControl(0, L"STATIC", L"Bank balance", SS_LEFT);
        goldBalance_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_READONLY);
        goldStatus_ = makeControl(0, L"STATIC", L"", SS_LEFT | SS_NOPREFIX);
        backupButton_ = makeControl(0, L"BUTTON", L"Back up archive", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
                                    openBackup);
        backupBack_ = makeControl(0, L"BUTTON", L"Back to archive", WS_TABSTOP | BS_PUSHBUTTON, closeBackup);
        backupFolderLabel_ = makeControl(0, L"STATIC", L"New backup folder", SS_LEFT);
        backupFolder_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL);
        backupRun_ = makeControl(0, L"BUTTON", L"Create backup", WS_TABSTOP | BS_PUSHBUTTON, startBackup);
        backupStatus_ = makeControl(0, L"STATIC", L"", SS_LEFT | SS_NOPREFIX);
        showImportPane(false);
        showWithdrawalPane(false);
        showRuleControls(false);
        showHistoryControls(false);
        showGoldControls(false);
        showBackupControls(false);
        ListView_SetExtendedListViewStyle(items_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_CHECKBOXES);
        for (std::size_t index = 0; index < columnNames.size(); ++index) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT;
            column.pszText = const_cast<wchar_t*>(columnNames[index]);
            ListView_InsertColumn(items_, static_cast<int>(index), &column);
        }
        std::array<int, columnNames.size()> columnOrder{0, 1, 2, 3, 4, 7, 5, 6};
        ListView_SetColumnOrderArray(items_, static_cast<int>(columnOrder.size()), columnOrder.data());
        DragAcceptFiles(window_, TRUE);
        updateFonts();
    }

    void updateFonts()
    {
        const auto makeFont = [this](int pixels, int weight) {
            LOGFONTW spec{};
            spec.lfHeight = -scaled(pixels);
            spec.lfWeight = weight;
            lstrcpyW(spec.lfFaceName, L"Segoe UI");
            return CreateFontIndirectW(&spec);
        };
        const auto nextFont = makeFont(16, FW_NORMAL);
        const auto nextTitle = makeFont(29, FW_SEMIBOLD);
        for (const auto control : {open_, refresh_, importButton_, characterButton_, archiveDataButton_,
                                    pathLabel_, pathEntry_, categoryLabel_, hideEmptyCategories_, categories_,
                                    searchLabel_, search_, browseProfile_, formatFilter_, items_, grid_, viewChoice_,
                                    qualityFilter_, status_, markStatus_, previous_, next_, pagePicks_,
                                    sourceLabel_, source_,
                                    pin_, pinnedMenu_, filterName_, filterLoad_, filterSave_, filterDelete_,
                                    propertyFilter_, minLabel_, minValue_, maxLabel_, maxValue_, clearFilters_,
                                    subsetPropertyLabel_, subsetProperty_,
                                    tablesLabel_, tables_, tablesBrowse_, profileLabel_, profile_, previewImport_, runImport_, importReport_, withdraw_,
                                    clearPicks_, reviewPicks_, reviewLabel_, reviewProfiles_, clearProfilePicks_,
                                    report_, collectionReport_, withdrawalBack_, withdrawalOpenCopy_, withdrawalContinue_,
                                    withdrawalFileLabel_, withdrawalFile_, withdrawalChooseFile_, withdrawalTablesLabel_,
                                    withdrawalTables_, withdrawalTablesBrowse_, withdrawalOutLabel_, withdrawalOut_,
                                    withdrawalOutBrowse_, withdrawalTargetLabel_,
                                    withdrawalTarget_, withdrawalTab_, withdrawalReadTabs_, withdrawalRun_, withdrawalPreview_,
                                    withdrawalUseMatching_, withdrawalReport_,
                                    rulesButton_, rulesCancel_, rulesTablesLabel_, rulesTables_, rulesTablesBrowse_, rulesText_, rulesAppend_,
                                    ruleUp_, ruleDown_, ruleImport_, ruleExport_, ruleToggle_, ruleStarter_, rulesHelp_, rulesSave_, rulesStatus_,
                                    rulesPreview_,
                                    historyButton_, historyBack_, historyListLabel_,
                                    historyList_, historyOutLabel_, historyOut_, historyOutBrowse_,
                                    historyExport_, historyOpenCopy_, historyStatus_,
                                    historyKindLabel_, historyKind_,
                                    goldButton_, goldBack_, goldFileLabel_, goldFile_, goldRead_, goldTabLabel_, goldTab_,
                                    goldAmountLabel_, goldAmount_, goldDeposit_, goldWithdraw_, goldOutLabel_, goldOut_,
                                    goldOutBrowse_, goldOpenCopy_,
                                    goldHistoryLabel_, goldHistory_, goldRecover_, goldBalanceLabel_, goldBalance_,
                                    goldStatus_, backupButton_, backupBack_, backupFolderLabel_, backupFolder_,
                                    backupRun_, backupStatus_}) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(nextFont), TRUE);
        }
        SendMessageW(title_, WM_SETFONT, reinterpret_cast<WPARAM>(nextTitle), TRUE);
        for (const auto* controls : {&ruleLabels_, &ruleFields_}) {
            for (const auto control : *controls) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(nextFont), TRUE);
        }
        if (font_) DeleteObject(font_);
        if (titleFont_) DeleteObject(titleFont_);
        font_ = nextFont;
        titleFont_ = nextTitle;
    }

    int scaled(int pixels) const { return MulDiv(pixels, static_cast<int>(dpi_), 96); }

    void layout()
    {
        if (!items_) return;
        resetGridHover();
        RECT area{};
        GetClientRect(window_, &area);
        const int right = area.right - scaled(22);
        const int tableLeft = scaled(248);
        const int tableTop = scaled(222);
        const int tableBottom = std::max(tableTop, static_cast<int>(area.bottom) - scaled(51));
        struct ChildPosition {
            HWND control;
            int x, y, width, height;
        };
        std::vector<ChildPosition> positions;
        positions.reserve(128);
        const auto move = [&](HWND control, int x, int y, int width, int height) {
            positions.push_back({control, x, y, std::max(0, width), std::max(0, height)});
        };
        const auto place = [&](HWND control, int x, int y, int width, int height) {
            move(control, scaled(x), scaled(y), width, height);
        };
        place(title_, 22, 14, scaled(historyVisible_ ? 340 : 220), scaled(42));
        move(characterButton_, right - scaled(558), scaled(19), scaled(150), scaled(34));
        move(importButton_, right - scaled(398), scaled(19), scaled(148), scaled(34));
        move(open_, right - scaled(241), scaled(19), scaled(146), scaled(34));
        move(refresh_, right - scaled(86), scaled(19), scaled(86), scaled(34));
        place(pathLabel_, 22, 70, scaled(92), scaled(25));
        place(pathEntry_, 122, 62, right - scaled(252), scaled(31));
        move(formatFilter_, right - scaled(122), scaled(62), scaled(122), scaled(124));
        place(sourceLabel_, 22, 116, scaled(168), scaled(25));
        place(source_, 193, 108, right - scaled(193), scaled(31));
        place(tablesLabel_, 22, 158, scaled(168), scaled(25));
        place(tables_, 193, 150, right - scaled(294), scaled(31));
        move(tablesBrowse_, right - scaled(92), scaled(150), scaled(92), scaled(31));
        place(profileLabel_, 22, 200, scaled(168), scaled(25));
        place(profile_, 193, 192, scaled(243), scaled(156));
        move(runImport_, right - scaled(146), scaled(190), scaled(146), scaled(34));
        move(previewImport_, right - scaled(276), scaled(190), scaled(122), scaled(34));
        place(importReport_, 22, 238, right - scaled(22), static_cast<int>(area.bottom) - scaled(261));
        place(categoryLabel_, 22, 117, scaled(92), scaled(24));
        place(hideEmptyCategories_, 120, 111, scaled(108), scaled(28));
        place(categories_, 22, 147, scaled(206), tableBottom - scaled(147 + 300));
        move(archiveDataButton_, scaled(22), tableBottom - scaled(290), scaled(206), scaled(31));
        move(backupButton_, scaled(22), tableBottom - scaled(253), scaled(206), scaled(31));
        move(goldButton_, scaled(22), tableBottom - scaled(216), scaled(206), scaled(31));
        move(historyButton_, scaled(22), tableBottom - scaled(179), scaled(206), scaled(31));
        move(report_, scaled(22), tableBottom - scaled(142), scaled(100), scaled(31));
        move(collectionReport_, scaled(128), tableBottom - scaled(142), scaled(100), scaled(31));
        move(rulesButton_, scaled(22), tableBottom - scaled(105), scaled(206), scaled(31));
        move(withdraw_, scaled(22), tableBottom - scaled(68), scaled(206), scaled(31));
        move(reviewPicks_, scaled(22), tableBottom - scaled(31), scaled(104), scaled(31));
        move(clearPicks_, scaled(132), tableBottom - scaled(31), scaled(96), scaled(31));
        place(reviewLabel_, 248, 117, right - scaled(364), scaled(23));
        place(reviewProfiles_, 248, 141, right - scaled(248), scaled(44));
        place(subsetPropertyLabel_, 248, 191, scaled(95), scaled(24));
        place(subsetProperty_, 346, 186, std::min(scaled(326), right - scaled(499)), scaled(310));
        move(clearProfilePicks_, right - scaled(145), scaled(183), scaled(145), scaled(31));
        place(searchLabel_, 248, 116, scaled(52), scaled(25));
        place(search_, 304, 107, right - scaled(304 + 412), scaled(31));
        move(browseProfile_, right - scaled(404), scaled(107), scaled(182), scaled(180));
        move(qualityFilter_, right - scaled(214), scaled(107), scaled(112), scaled(260));
        move(viewChoice_, right - scaled(94), scaled(107), scaled(94), scaled(31));
        place(propertyFilter_, 248, 147, right - scaled(248 + 324), scaled(340));
        move(minLabel_, right - scaled(314), scaled(151), scaled(32), scaled(24));
        move(minValue_, right - scaled(280), scaled(145), scaled(66), scaled(31));
        move(maxLabel_, right - scaled(206), scaled(151), scaled(34), scaled(24));
        move(maxValue_, right - scaled(170), scaled(145), scaled(66), scaled(31));
        move(clearFilters_, right - scaled(96), scaled(145), scaled(96), scaled(31));
        place(pin_, 248, 183, scaled(60), scaled(31));
        place(pinnedMenu_, 314, 183, scaled(110), scaled(31));
        place(filterName_, 432, 185, right - scaled(628), scaled(265));
        move(filterLoad_, right - scaled(190), scaled(183), scaled(56), scaled(31));
        move(filterSave_, right - scaled(128), scaled(183), scaled(56), scaled(31));
        move(filterDelete_, right - scaled(66), scaled(183), scaled(66), scaled(31));
        move(items_, tableLeft, tableTop, std::max(0, right - tableLeft), tableBottom - tableTop);
        move(grid_, tableLeft, tableTop, std::max(0, right - tableLeft), tableBottom - tableTop);
        move(status_, tableLeft, tableBottom + scaled(13), std::max(0, right - tableLeft - scaled(319)),
                   scaled(24));
        move(markStatus_, scaled(22), tableBottom + scaled(6), scaled(206), scaled(42));
        move(pagePicks_, right - scaled(313), tableBottom + scaled(10), scaled(136), scaled(30));
        move(previous_, right - scaled(168), tableBottom + scaled(10), scaled(84), scaled(30));
        move(next_, right - scaled(75), tableBottom + scaled(10), scaled(75), scaled(30));

        move(withdrawalBack_, right - scaled(146), scaled(19), scaled(146), scaled(34));
        move(withdrawalOpenCopy_, right - scaled(312), scaled(19), scaled(156), scaled(34));
        move(withdrawalContinue_, right - scaled(478), scaled(19), scaled(156), scaled(34));
        place(withdrawalFileLabel_, 22, 116, scaled(168), scaled(25));
        place(withdrawalFile_, 193, 108, right - scaled(319), scaled(31));
        move(withdrawalChooseFile_, right - scaled(118), scaled(108), scaled(118), scaled(31));
        place(withdrawalTablesLabel_, 22, 158, scaled(168), scaled(25));
        place(withdrawalTables_, 193, 150, right - scaled(294), scaled(31));
        move(withdrawalTablesBrowse_, right - scaled(92), scaled(150), scaled(92), scaled(31));
        place(withdrawalOutLabel_, 22, 200, scaled(168), scaled(25));
        place(withdrawalOut_, 193, 192, right - scaled(329), scaled(31));
        move(withdrawalOutBrowse_, right - scaled(128), scaled(192), scaled(128), scaled(31));
        place(withdrawalTargetLabel_, 22, 242, scaled(168), scaled(25));
        place(withdrawalTarget_, 193, 234, scaled(168), scaled(122));
        place(withdrawalReadTabs_, 370, 234, scaled(146), scaled(30));
        place(withdrawalTab_, 524, 234, std::min(scaled(260), right - scaled(524)), scaled(260));
        place(withdrawalUseMatching_, 22, 277, scaled(184), scaled(32));
        move(withdrawalPreview_, right - scaled(303), scaled(277), scaled(148), scaled(32));
        move(withdrawalRun_, right - scaled(146), scaled(277), scaled(146), scaled(32));
        const auto reportHeight = static_cast<int>(area.bottom) - scaled(344);
        const auto gridWidth = withdrawalPlacement_ ? scaled(320) : 0;
        place(withdrawalReport_, 22, 321, right - scaled(22) - gridWidth, reportHeight);
        move(withdrawalGrid_, right - gridWidth + scaled(12), scaled(321),
                   std::max(0, gridWidth - scaled(12)), reportHeight);

        move(rulesCancel_, right - scaled(146), scaled(19), scaled(146), scaled(34));
        place(rulesTablesLabel_, 22, 116, scaled(168), scaled(25));
        place(rulesTables_, 193, 108, right - scaled(294), scaled(31));
        move(rulesTablesBrowse_, right - scaled(92), scaled(108), scaled(92), scaled(31));
        constexpr std::array ruleWidths{150, 100, 100, 114, 68, 68};
        int ruleX = 22;
        for (std::size_t index = 0; index < ruleWidths.size(); ++index) {
            place(ruleLabels_[index], ruleX, 150, scaled(ruleWidths[index]), scaled(22));
            place(ruleFields_[index], ruleX, 173, scaled(ruleWidths[index]), scaled(index == 3 ? 250 : 30));
            ruleX += ruleWidths[index] + 8;
        }
        place(ruleLabels_[6], 22, 210, scaled(155), scaled(22));
        place(ruleFields_[6], 22, 233, scaled(155), scaled(170));
        place(ruleLabels_[7], 185, 210, scaled(112), scaled(22));
        place(ruleFields_[7], 185, 233, scaled(112), scaled(150));
        place(rulesAppend_, 305, 233, scaled(88), scaled(30));
        place(ruleUp_, 401, 233, scaled(82), scaled(30));
        place(ruleDown_, 491, 233, scaled(96), scaled(30));
        place(ruleImport_, 595, 233, scaled(85), scaled(30));
        place(ruleExport_, 688, 233, scaled(85), scaled(30));
        place(rulesHelp_, 22, 271, right - scaled(332), scaled(24));
        move(ruleStarter_, right - scaled(300), scaled(263), scaled(146), scaled(30));
        move(ruleToggle_, right - scaled(146), scaled(263), scaled(146), scaled(30));
        place(rulesText_, 22, 297, right - scaled(22), tableBottom - scaled(382));
        move(rulesStatus_, scaled(22), tableBottom - scaled(74), right - scaled(194), scaled(107));
        move(rulesPreview_, right - scaled(160), tableBottom - scaled(74), scaled(160), scaled(33));
        move(rulesSave_, right - scaled(160), tableBottom - scaled(33), scaled(160), scaled(33));

        move(historyBack_, right - scaled(146), scaled(19), scaled(146), scaled(34));
        move(historyOpenCopy_, right - scaled(312), scaled(19), scaled(156), scaled(34));
        place(historyKindLabel_, 22, 114, scaled(95), scaled(25));
        place(historyKind_, 122, 108, scaled(210), scaled(115));
        place(historyListLabel_, 22, 150, scaled(220), scaled(25));
        place(historyList_, 22, 176, right - scaled(22), tableBottom - scaled(252));
        move(historyOutLabel_, scaled(22), tableBottom - scaled(60), scaled(168), scaled(25));
        move(historyOut_, scaled(193), tableBottom - scaled(67), right - scaled(485), scaled(31));
        move(historyOutBrowse_, right - scaled(284), tableBottom - scaled(67), scaled(128), scaled(31));
        move(historyExport_, right - scaled(146), tableBottom - scaled(67), scaled(146), scaled(31));
        move(historyStatus_, scaled(22), tableBottom - scaled(23), right - scaled(22), scaled(66));

        move(goldBack_, right - scaled(146), scaled(19), scaled(146), scaled(34));
        move(goldOpenCopy_, right - scaled(312), scaled(19), scaled(156), scaled(34));
        place(goldFileLabel_, 22, 116, scaled(168), scaled(25));
        place(goldFile_, 193, 108, right - scaled(349), scaled(31));
        move(goldRead_, right - scaled(146), scaled(108), scaled(146), scaled(31));
        place(goldTabLabel_, 22, 158, scaled(168), scaled(25));
        place(goldTab_, 193, 150, scaled(225), scaled(210));
        place(goldBalanceLabel_, 434, 158, scaled(108), scaled(25));
        place(goldBalance_, 547, 150, right - scaled(547), scaled(31));
        place(goldAmountLabel_, 22, 200, scaled(168), scaled(25));
        place(goldAmount_, 193, 192, scaled(158), scaled(31));
        place(goldDeposit_, 365, 192, scaled(147), scaled(31));
        place(goldWithdraw_, 522, 192, scaled(156), scaled(31));
        place(goldOutLabel_, 22, 242, scaled(168), scaled(25));
        place(goldOut_, 193, 234, right - scaled(329), scaled(31));
        move(goldOutBrowse_, right - scaled(128), scaled(234), scaled(128), scaled(31));
        place(goldHistoryLabel_, 22, 284, scaled(168), scaled(25));
        place(goldHistory_, 193, 276, right - scaled(359), scaled(240));
        move(goldRecover_, right - scaled(156), scaled(276), scaled(156), scaled(31));
        place(goldStatus_, 22, 327, right - scaled(22), static_cast<int>(area.bottom) - scaled(344));

        move(backupBack_, right - scaled(146), scaled(19), scaled(146), scaled(34));
        place(backupFolderLabel_, 22, 116, scaled(168), scaled(25));
        place(backupFolder_, 193, 108, right - scaled(349), scaled(31));
        move(backupRun_, right - scaled(146), scaled(108), scaled(146), scaled(31));
        place(backupStatus_, 22, 158, right - scaled(22), static_cast<int>(area.bottom) - scaled(175));

        constexpr UINT positionFlags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_NOREDRAW;
        auto batch = BeginDeferWindowPos(static_cast<int>(positions.size()));
        for (const auto& position : positions) {
            if (!batch) break;
            batch = DeferWindowPos(batch, position.control, nullptr, position.x, position.y,
                                   position.width, position.height, positionFlags);
        }
        if (!batch || !EndDeferWindowPos(batch)) {
            for (const auto& position : positions) {
                SetWindowPos(position.control, nullptr, position.x, position.y,
                             position.width, position.height, positionFlags);
            }
        }

        SendMessageW(propertyFilter_, CB_SETDROPPEDWIDTH, scaled(335), 0);
        ShowWindow(withdrawalGrid_, withdrawVisible_ && withdrawalPlacement_ ? SW_SHOW : SW_HIDE);
        const auto capacity = gridColumns() * gridRows();
        if (gridCapacity_ != capacity) {
            gridCapacity_ = capacity;
            if (!listView_ && browsing() && !path_.empty()) showPage(firstVisible_);
        }
        ListView_SetColumnWidth(historyList_, 0, scaled(83));
        ListView_SetColumnWidth(historyList_, 1, right - scaled(371));
        ListView_SetColumnWidth(historyList_, 2, scaled(178));
        ListView_SetColumnWidth(historyList_, 3, scaled(66));
        layoutListColumns();

        // Repaint the final layout, including the parent area that moved controls exposed.
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }

    void layoutListColumns()
    {
        RECT area{};
        GetClientRect(items_, &area);
        const int valueWidth = comparing_ ? scaled(82) : 0;
        const int profileWidth = scaled(174);
        const std::array widths{scaled(86), valueWidth, scaled(92), scaled(62),
                                std::max(scaled(90), static_cast<int>(area.right) - scaled(398) - valueWidth - profileWidth),
                                scaled(80), scaled(60), profileWidth};
        for (std::size_t index = 0; index < widths.size(); ++index) {
            ListView_SetColumnWidth(items_, static_cast<int>(index), widths[index]);
        }
    }

    HWND newStorage(const fs::path& tables)
    {
        const auto archive = readPath(pathEntry_);
        const auto storage = bettermule::desktop::showStorageView(window_, tables,
            bettermule::desktop::isArchivePath(archive) ? archive : path_);
        storageWindows_.push_back(storage);
        return storage;
    }

    static void focusStorage(HWND storage)
    {
        if (IsIconic(storage)) ShowWindow(storage, SW_RESTORE);
        SetForegroundWindow(storage);
    }

    void showStorageMenu()
    {
        const auto opened = storageWindows_;
        MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
        const bool canArrange = opened.size() > 1 &&
            GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor);
        const auto requiredWidth = scaled(bettermule::desktop::storageMinWidth) * static_cast<int>(opened.size());
        const bool canTile = canArrange && monitor.rcWork.right - monitor.rcWork.left >= requiredWidth &&
            monitor.rcWork.bottom - monitor.rcWork.top >= scaled(bettermule::desktop::storageMinHeight);
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot show the storage window menu.");
        constexpr UINT openSave = 1, newWindow = 2, cascade = 3, tile = 4, firstWindow = 5;
        AppendMenuW(menu, MF_STRING, openSave, L"Open another save…");
        AppendMenuW(menu, MF_STRING, newWindow, L"New storage window");
        if (!opened.empty()) {
            AppendMenuW(menu, MF_STRING | (canArrange ? MF_ENABLED : MF_GRAYED),
                        cascade, L"Cascade storage windows");
            AppendMenuW(menu, MF_STRING | (canTile ? MF_ENABLED : MF_GRAYED), tile, L"Tile side by side");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            for (std::size_t index = 0; index < opened.size(); ++index) {
                constexpr std::wstring_view prefix = L"BetterMule · ";
                auto title = readText(opened[index]);
                if (title.starts_with(prefix)) title.erase(0, prefix.size());
                for (auto position = title.find(L'&'); position != title.npos; position = title.find(L'&', position + 2)) {
                    title.insert(position, 1, L'&');
                }
                AppendMenuW(menu, MF_STRING, firstWindow + index, title.c_str());
            }
        }
        RECT anchor{};
        GetWindowRect(characterButton_, &anchor);
        const auto choice = static_cast<UINT>(TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_NONOTIFY, anchor.left, anchor.bottom, 0, window_, nullptr));
        DestroyMenu(menu);
        if (choice == openSave) {
            const auto path = bettermule::desktop::chooseFile(window_, L"D2R saves (*.d2s;*.d2i)\0*.d2s;*.d2i\0");
            if (!path.empty()) openFile(path);
        } else if (choice == newWindow) {
            newStorage(readPath(tables_));
        } else if ((choice == cascade || choice == tile) && storageWindows_.size() > 1) {
            for (const auto storage : storageWindows_) {
                if (IsIconic(storage) || IsZoomed(storage)) ShowWindow(storage, SW_RESTORE);
            }
            const auto count = static_cast<UINT>(storageWindows_.size());
            if (choice == tile) TileWindows(nullptr, MDITILE_VERTICAL, &monitor.rcWork, count, storageWindows_.data());
            else CascadeWindows(nullptr, 0, &monitor.rcWork, count, storageWindows_.data());
            focusStorage(storageWindows_.back());
        } else if (choice >= firstWindow && choice - firstWindow < opened.size()) {
            const auto storage = opened[choice - firstWindow];
            if (std::ranges::find(storageWindows_, storage) != storageWindows_.end()) focusStorage(storage);
        }
    }

    void openPath()
    {
        auto path = readPath(pathEntry_);
        if (path.empty()) {
            path = bettermule::desktop::chooseFile(window_,
                L"D2R saves and archives\0*.d2s;*.d2i;*.sqlite3;*.sqlite;*.db\0");
        }
        if (!path.empty()) openFile(path);
    }

    void showImportPane(bool visible)
    {
        importVisible_ = visible;
        SetWindowTextW(importButton_, visible ? L"Back to archive" : L"Import GoMule");
        showBrowser(!visible);
        for (const auto control : {sourceLabel_, source_, tablesLabel_, tables_, tablesBrowse_, profileLabel_, profile_,
                                    previewImport_, runImport_, importReport_}) {
            ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
        if (!visible) filter();
    }

    void showBrowser(bool visible)
    {
        for (const auto control : {open_, refresh_, characterButton_, archiveDataButton_,
                                    viewChoice_, status_, previous_, next_, pagePicks_, withdraw_, clearPicks_, reviewPicks_,
                                    rulesButton_, historyButton_, report_, collectionReport_,
                                    goldButton_, backupButton_}) {
            ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
        for (const auto control : {categoryLabel_, hideEmptyCategories_, categories_, searchLabel_, search_, browseProfile_,
                                    formatFilter_, markStatus_,
                                    pin_, pinnedMenu_, filterName_, filterLoad_, filterSave_, filterDelete_,
                                    propertyFilter_, minLabel_, minValue_, maxLabel_, maxValue_, clearFilters_, qualityFilter_}) {
            ShowWindow(control, visible && !showingSubset() ? SW_SHOW : SW_HIDE);
        }
        ShowWindow(reviewLabel_, visible && showingSubset() ? SW_SHOW : SW_HIDE);
        ShowWindow(reviewProfiles_, visible && reviewingBatch() ? SW_SHOW : SW_HIDE);
        ShowWindow(clearProfilePicks_, visible && reviewingBatch() ? SW_SHOW : SW_HIDE);
        ShowWindow(subsetPropertyLabel_, visible && showingSubset() ? SW_SHOW : SW_HIDE);
        ShowWindow(subsetProperty_, visible && showingSubset() ? SW_SHOW : SW_HIDE);
        if (visible && showingSubset()) {
            const auto title = copyLookup_ ? L"Copies of " + copyLookup_->name :
                L"Withdrawal batch · Clear marks to remove items";
            SetWindowTextW(reviewLabel_, title.c_str());
        }
        gridPopup_.hide();
        ShowWindow(grid_, visible && !listView_ ? SW_SHOW : SW_HIDE);
        ShowWindow(items_, visible && listView_ ? SW_SHOW : SW_HIDE);
    }

    void showRuleControls(bool visible)
    {
        for (const auto control : {rulesCancel_, rulesTablesLabel_, rulesTables_, rulesTablesBrowse_, rulesText_,
                                    rulesHelp_, rulesSave_, rulesStatus_, rulesPreview_, rulesAppend_, ruleUp_, ruleDown_,
                                    ruleImport_, ruleExport_, ruleToggle_, ruleStarter_}) {
            ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
        for (const auto* controls : {&ruleLabels_, &ruleFields_}) {
            for (const auto control : *controls) ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
    }

    void showHistoryControls(bool visible)
    {
        for (const auto control : {historyBack_, historyKindLabel_, historyKind_, historyListLabel_, historyList_, historyOutLabel_, historyOut_,
                                    historyOutBrowse_, historyExport_, historyStatus_}) {
            ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
        ShowWindow(historyOpenCopy_, visible && lastHistoryExport_ ? SW_SHOW : SW_HIDE);
    }

    void showArchivePanel(bool visible, const wchar_t* title)
    {
        SetWindowTextW(title_, visible ? title : L"Archive");
        EnableWindow(pathEntry_, !visible);
        ShowWindow(importButton_, visible ? SW_HIDE : SW_SHOW);
        showBrowser(!visible);
    }

    void showBackupControls(bool visible)
    {
        for (const auto widget : {backupBack_, backupFolderLabel_, backupFolder_, backupRun_, backupStatus_}) {
            ShowWindow(widget, visible ? SW_SHOW : SW_HIDE);
        }
    }

    void openArchiveBackup()
    {
        if (path_.empty() || !browsing()) return;
        backupVisible_ = true;
        showArchivePanel(true, L"Archive backup");
        showBackupControls(true);
        SetWindowTextW(backupFolder_, L"");
        SetWindowTextW(backupStatus_, L"The copy includes the collection, sorting rules, gold bank, and recorded transfers.");
        SetFocus(backupFolder_);
    }

    void beginBackup()
    {
        if (!backupVisible_ || backupJob_.valid()) return;
        const auto output = newExportFolder(backupFolder_);
        if (!SetTimer(window_, backupTimer, 100, nullptr)) throw std::runtime_error("Cannot start the backup worker.");
        try {
            backupJob_ = std::async(std::launch::async, bettermule::backupArchive, path_, output);
        } catch (...) {
            KillTimer(window_, backupTimer);
            throw;
        }
        for (const auto widget : {backupBack_, backupRun_, backupFolder_}) EnableWindow(widget, FALSE);
        SetWindowTextW(backupStatus_, L"Creating and checking the archive backup…");
    }

    void finishBackup()
    {
        if (!backupJob_.valid() || backupJob_.wait_for(std::chrono::seconds{0}) != std::future_status::ready) return;
        KillTimer(window_, backupTimer);
        for (const auto widget : {backupBack_, backupRun_, backupFolder_}) EnableWindow(widget, TRUE);
        const auto copy = backupJob_.get();
        const auto report = L"Backup created and checked.\r\n" + copy.wstring() +
                            L"\r\nOpen this file as an archive to use the backup.";
        SetWindowTextW(backupStatus_, report.c_str());
    }

    void showGoldControls(bool visible)
    {
        for (const auto control : {goldBack_, goldFileLabel_, goldFile_, goldRead_, goldTabLabel_, goldTab_,
                                    goldAmountLabel_, goldAmount_, goldDeposit_, goldWithdraw_, goldOutLabel_, goldOut_,
                                    goldOutBrowse_, goldHistoryLabel_, goldHistory_, goldRecover_, goldBalanceLabel_, goldBalance_,
                                    goldStatus_}) {
            ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
        ShowWindow(goldOpenCopy_, visible && lastGoldExport_ ? SW_SHOW : SW_HIDE);
    }

    void refreshGoldHistory()
    {
        goldTransfers_ = bettermule::listGoldTransfers(path_);
        SendMessageW(goldHistory_, CB_RESETCONTENT, 0, 0);
        for (const auto& entry : goldTransfers_) {
            const auto label = L"#" + std::to_wstring(entry.batch) + (entry.deposit ? L"  Deposit " : L"  Withdraw ") +
                std::to_wstring(entry.amount) + L"  ·  " + goldTargetName(entry.target) + L"  ·  " + wide(entry.filename);
            SendMessageW(goldHistory_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(goldHistory_, CB_SETCURSEL, 0, 0);
        EnableWindow(goldRecover_, !goldTransfers_.empty());
    }

    void clearGoldPreview()
    {
        goldSnapshot_.clear();
        goldTabs_.clear();
        SendMessageW(goldTab_, CB_RESETCONTENT, 0, 0);
        SetWindowTextW(goldBalance_, L"");
        EnableWindow(goldDeposit_, FALSE);
        EnableWindow(goldWithdraw_, FALSE);
    }

    void showGoldTab()
    {
        const auto index = static_cast<std::size_t>(SendMessageW(goldTab_, CB_GETCURSEL, 0, 0));
        if (index >= goldTabs_.size()) return;
        const auto& tab = goldTabs_[index];
        const auto message = goldTargetName(tab.id) + L" gold  " + std::to_wstring(tab.gold) +
            L"\r\nAvailable space for withdrawals  " + std::to_wstring(tab.room);
        SetWindowTextW(goldStatus_, message.c_str());
    }

    void readGoldSave(std::optional<std::int64_t> preferredTarget = std::nullopt)
    {
        clearGoldPreview();
        const auto file = readPath(goldFile_);
        auto bytes = bettermule::readSave(file);
        bettermule::CharacterProfile profile{};
        std::vector<GoldTarget> tabs;
        if (file.extension() == L".d2s") {
            profile = bettermule::offlineCharacterProfile(bytes);
            const auto gold = bettermule::readCharacterGold(bytes);
            tabs = {{static_cast<std::int64_t>(bettermule::CharacterGoldSlot::wallet),
                     gold.wallet, gold.walletLimit - std::min(gold.wallet, gold.walletLimit)},
                    {static_cast<std::int64_t>(bettermule::CharacterGoldSlot::personalStash),
                     gold.personalStash, gold.personalStashLimit - std::min(gold.personalStash, gold.personalStashLimit)}};
        } else {
            const auto encoded = file.filename().u8string();
            profile = bettermule::sharedStashProfile(std::string{encoded.begin(), encoded.end()});
            for (const auto& tab : bettermule::readSharedGoldTabs(bytes)) {
                tabs.push_back({static_cast<std::int64_t>(tab.number), tab.gold, tab.room});
            }
            if (tabs.empty()) throw std::runtime_error("No supported writable shared gold tab in this save");
        }
        const auto account = std::wstring{profile.era == 3 ? L"Warlock " : L"Expansion "} +
                             (profile.hardcore ? L"Hardcore" : L"Softcore");
        const auto balance = wide(bettermule::readGoldBalance(path_, profile)) + L"  ·  " + account;
        SetWindowTextW(goldBalance_, balance.c_str());
        int selected = 0;
        for (std::size_t index = 0; index < tabs.size(); ++index) {
            const auto& tab = tabs[index];
            const auto label = goldTargetName(tab.id) + L"  ·  " + std::to_wstring(tab.gold);
            SendMessageW(goldTab_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            if (preferredTarget == tab.id) selected = static_cast<int>(index);
        }
        goldSnapshot_ = std::move(bytes);
        goldTabs_ = std::move(tabs);
        SendMessageW(goldTab_, CB_SETCURSEL, selected, 0);
        EnableWindow(goldDeposit_, TRUE);
        EnableWindow(goldWithdraw_, TRUE);
        showGoldTab();
    }

    void openGoldBank()
    {
        if (path_.empty() || !browsing()) return;
        lastGoldExport_.reset();
        refreshGoldHistory();
        clearGoldPreview();
        goldVisible_ = true;
        showArchivePanel(true, L"Gold bank");
        showGoldControls(true);
        SetWindowTextW(goldStatus_, L"Read a character or shared stash to see its bank balance, or export a recorded transfer.");
        SetFocus(goldFile_);
    }

    fs::path exportGold(std::int64_t batch, std::int64_t target, const fs::path& output)
    {
        const auto exported = publishArchiveCopy(bettermule::readGoldExport(path_, batch), output);
        auto tables = readPath(tables_);
        if (tables.empty()) tables = readPath(withdrawalTables_);
        lastGoldExport_ = ExportedCopy{exported, std::move(tables), target > 0 ? static_cast<std::size_t>(target) : 0};
        ShowWindow(goldOpenCopy_, SW_SHOW);
        return exported;
    }

    void recoverGoldCopy()
    {
        if (!goldVisible_) return;
        const auto index = static_cast<std::size_t>(SendMessageW(goldHistory_, CB_GETCURSEL, 0, 0));
        if (index >= goldTransfers_.size()) return;
        const auto& entry = goldTransfers_[index];
        const auto exported = exportGold(entry.batch, entry.target, fs::absolute(newExportFolder(goldOut_)));
        const auto message = L"Gold transfer " + std::to_wstring(entry.batch) + L" exported.\r\n" + exported.wstring();
        SetWindowTextW(goldStatus_, message.c_str());
    }

    void moveGold(bettermule::GoldDirection direction)
    {
        const auto index = static_cast<std::size_t>(SendMessageW(goldTab_, CB_GETCURSEL, 0, 0));
        if (index >= goldTabs_.size()) return;
        const auto target = goldTabs_[index].id;
        const auto input = readPath(goldFile_);
        const auto output = fs::absolute(newExportFolder(goldOut_));
        const auto amountText = readText(goldAmount_);
        if (amountText.empty() || amountText.size() > 10 ||
            !std::ranges::all_of(amountText, [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; })) {
            throw std::runtime_error("Enter a positive whole number for the gold amount");
        }
        const auto amount = std::stoull(amountText);
        if (amount > std::numeric_limits<std::uint32_t>::max()) {
            throw std::runtime_error("Gold amount exceeds the save field size");
        }
        if (bettermule::readSave(input) != goldSnapshot_) {
            throw std::runtime_error("The source changed. Read the save again.");
        }
        const auto result = target > 0
            ? bettermule::transferSharedGold(path_, goldSnapshot_, input.filename(), static_cast<std::size_t>(target),
                                            static_cast<std::uint32_t>(amount), direction)
            : bettermule::transferCharacterGold(path_, goldSnapshot_, input.filename(),
                                                static_cast<bettermule::CharacterGoldSlot>(target),
                                                static_cast<std::uint32_t>(amount), direction);
        refreshGoldHistory();
        SetWindowTextW(goldBalance_, wide(result.balance).c_str());
        fs::path exported;
        try {
            exported = exportGold(result.batch, target, output);
        } catch (const std::exception& error) {
            const auto message = L"Gold transfer " + std::to_wstring(result.batch) +
                L" was recorded. Choose a new folder and export its saved copy.\r\n" + wide(error.what());
            SetWindowTextW(goldStatus_, message.c_str());
            return;
        }
        SetWindowTextW(goldFile_, exported.c_str());
        SetWindowTextW(goldOut_, L"");
        readGoldSave(target);
        const auto message = L"Gold transfer " + std::to_wstring(result.batch) + L" exported. " +
                             goldTargetName(target) + L" gold  " + std::to_wstring(result.saveGold) +
                             L"\r\n" + exported.wstring();
        SetWindowTextW(goldStatus_, message.c_str());
    }

    bool showingDeposits() const
    {
        return SendMessageW(historyKind_, CB_GETCURSEL, 0, 0) == 1;
    }

    void refreshItemHistory()
    {
        const bool deposits = showingDeposits();
        lastHistoryExport_.reset();
        ShowWindow(historyOpenCopy_, SW_HIDE);
        ListView_DeleteAllItems(historyList_);
        historyBatches_.clear();
        EnableWindow(historyExport_, FALSE);
        const auto depositRows = deposits ? bettermule::listArchiveDeposits(path_) : std::vector<bettermule::ArchiveDeposit>{};
        const auto withdrawalRows = deposits ? std::vector<bettermule::ArchiveWithdrawal>{}
                                             : bettermule::listArchiveWithdrawals(path_);
        const auto append = [this](std::int64_t batch, const std::string& filename,
                                    std::wstring location, std::size_t count, std::size_t sharedTab) {
            std::array cells{std::to_wstring(batch), wide(filename), std::move(location), std::to_wstring(count)};
            LVITEMW item{};
            item.mask = LVIF_TEXT | LVIF_PARAM;
            item.iItem = ListView_GetItemCount(historyList_);
            item.pszText = cells[0].data();
            item.lParam = static_cast<LPARAM>(historyBatches_.size());
            const int row = ListView_InsertItem(historyList_, &item);
            if (row < 0) return;
            historyBatches_.push_back({batch, sharedTab});
            for (std::size_t column = 1; column < cells.size(); ++column) {
                ListView_SetItemText(historyList_, row, static_cast<int>(column), cells[column].data());
            }
        };
        LVCOLUMNW location{};
        location.mask = LVCF_TEXT;
        location.pszText = const_cast<wchar_t*>(deposits ? L"Source" : L"Destination");
        ListView_SetColumn(historyList_, 2, &location);
        for (const auto& deposit : depositRows) {
            const auto source = deposit.sharedTab > 0
                ? (deposit.stacked ? L"Stacked tab " : L"Shared tab ") + std::to_wstring(deposit.sharedTab)
                : L"Character";
            append(deposit.batch, deposit.filename, source, deposit.count, deposit.sharedTab);
        }
        for (const auto& withdrawal : withdrawalRows) {
            const auto destination = withdrawal.shared ? L"Shared tab " + std::to_wstring(withdrawal.destination)
                : withdrawal.destination == 4 ? L"Horadric Cube"
                : withdrawal.destination == 1 ? L"Inventory" : L"Personal stash";
            append(withdrawal.batch, withdrawal.filename, destination, withdrawal.count,
                   withdrawal.shared ? withdrawal.destination : 0);
        }
        SetWindowTextW(historyStatus_, historyBatches_.empty()
            ? (deposits ? L"No recorded deposits with a save copy." : L"No recorded withdrawals in this archive.")
            : L"Select an operation to export its save again.");
    }

    void openItemHistory()
    {
        if (path_.empty() || !browsing()) return;
        refreshItemHistory();
        SetWindowTextW(historyOut_, L"");
        historyVisible_ = true;
        layout();
        showArchivePanel(true, L"Item history");
        showHistoryControls(true);
        SetFocus(historyKind_);
    }

    void closeItemHistory()
    {
        showHistoryControls(false);
        historyVisible_ = false;
        layout();
        showArchivePanel(false, L"");
        load(path_);
        SetFocus(historyButton_);
    }

    fs::path newExportFolder(HWND field)
    {
        const auto output = readPath(field);
        if (output.empty() || fs::exists(output) || !fs::is_directory(fs::absolute(output).parent_path())) {
            throw std::runtime_error("Choose a new export folder inside an existing directory.");
        }
        return output;
    }

    void chooseExportParent(HWND field, std::wstring_view name)
    {
        const auto defaultParent = lastExportParent_.empty() ? path_.parent_path() : lastExportParent_;
        auto parent = bettermule::desktop::chooseExportParent(window_, field, name, defaultParent);
        if (!parent.empty()) lastExportParent_ = std::move(parent);
    }

    static fs::path publishArchiveCopy(const bettermule::ArchiveExport& saved, const fs::path& output)
    {
        const std::array copies{bettermule::SaveCopy{saved.filename, saved.character}};
        bettermule::publishCopies(output, copies);
        return output / "saves" / saved.filename;
    }

    void exportHistorySelection()
    {
        if (!historyVisible_) return;
        LVITEMW item{};
        item.mask = LVIF_PARAM;
        item.iItem = ListView_GetNextItem(historyList_, -1, LVNI_SELECTED);
        if (item.iItem < 0 || !ListView_GetItem(historyList_, &item)) return;
        const auto [batch, sharedTab] = historyBatches_.at(static_cast<std::size_t>(item.lParam));
        const bool deposits = showingDeposits();
        const auto output = fs::absolute(newExportFolder(historyOut_));
        const auto saved = deposits ? bettermule::readArchiveExport(path_, batch) : bettermule::readWithdrawalExport(path_, batch);
        const auto exported = publishArchiveCopy(saved, output);
        auto tables = readPath(tables_);
        if (tables.empty()) tables = readPath(withdrawalTables_);
        lastHistoryExport_ = ExportedCopy{exported, std::move(tables), sharedTab};
        ShowWindow(historyOpenCopy_, SW_SHOW);
        const auto message = (deposits ? L"Deposit " : L"Withdrawal ") + std::to_wstring(batch) +
                             L" exported.\r\n" + exported.wstring();
        SetWindowTextW(historyStatus_, message.c_str());
    }

    void openRuleEditor()
    {
        if (path_.empty() || !browsing()) return;
        openedRuleText_ = bettermule::readArchiveRuleText(path_);
        SetWindowTextW(rulesText_, bettermule::desktop::ruleEditorText(wide(openedRuleText_)).c_str());
        openedRuleDraft_ = readText(rulesText_);
        SetWindowTextW(rulesStatus_, L"");
        rulesVisible_ = true;
        showArchivePanel(true, L"Sorting rules");
        showRuleControls(true);
        SetFocus(rulesText_);
    }

    void closeRuleEditor()
    {
        showRuleControls(false);
        rulesVisible_ = false;
        showArchivePanel(false, L"");
        filter();
        SetFocus(rulesButton_);
    }

    struct RuleGameData {
        std::optional<bettermule::GameTables> loaded;
        const bettermule::GameTables* cached = nullptr;

        const bettermule::GameTables* get() const { return loaded ? &*loaded : cached; }
    };

    RuleGameData sortingRuleData(std::span<const bettermule::ArchiveRule> rules) const
    {
        const auto directory = readPath(rulesTables_);
        if (directory.empty() && std::ranges::none_of(rules, [](const auto& rule) { return !rule.type.empty(); }))
            return {};
        const auto legacyOnly = !rows_.empty() &&
            std::ranges::all_of(rows_, [](const Row& row) { return row.itemVersion == 99; });
        const auto version = legacyOnly ? 99u : 105u;
        if (!directory.empty()) return {bettermule::desktop::loadGameTables(directory, version)};
        if (const auto* tables = archiveTables(version)) return {std::nullopt, tables};
        return {bettermule::desktop::loadGameTables({}, version)};
    }

    void applyRules()
    {
        if (!rulesVisible_) return;
        const auto draft = readText(rulesText_);
        const auto text = bettermule::desktop::utf8(draft);
        std::istringstream input{text};
        const auto rules = bettermule::parseArchiveRules(input);
        const auto data = sortingRuleData(rules);
        bettermule::setArchiveRules(path_, text, data.get(), openedRuleText_);
        openedRuleText_ = text;
        openedRuleDraft_ = draft;
        load(path_);
        closeRuleEditor();
    }

    bool confirmRuleEditorExit()
    {
        if (!rulesVisible_ || readText(rulesText_) == openedRuleDraft_) return true;
        constexpr int apply = IDYES, discard = IDNO;
        constexpr TASKDIALOG_BUTTON actions[]{
            {apply, L"Apply rules"}, {discard, L"Discard edits"}, {IDCANCEL, L"Keep editing"}
        };
        TASKDIALOGCONFIG dialog{};
        dialog.cbSize = sizeof(dialog);
        dialog.hwndParent = window_;
        dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        dialog.pszWindowTitle = L"BetterMule";
        dialog.pszMainInstruction = L"Sorting rules have unsaved edits.";
        dialog.pButtons = actions;
        dialog.cButtons = static_cast<UINT>(std::size(actions));
        dialog.nDefaultButton = IDCANCEL;
        int choice = IDCANCEL;
        if (FAILED(TaskDialogIndirect(&dialog, &choice, nullptr, nullptr)))
            throw std::runtime_error("Cannot show the unsaved rules dialog.");
        if (choice == apply) {
            applyRules();
            return true;
        }
        return choice == discard;
    }

    void appendSortingRule()
    {
        using bettermule::desktop::utf8;
        const auto category = trimmed(ruleFields_[0]);
        if (category.empty() || category == L"Unsorted" || category.starts_with(L'#') ||
            category.find_first_of(L"|\r\n\t") != category.npos) {
            throw std::runtime_error("Enter a category name without | or control characters. Unsorted is reserved.");
        }
        constexpr std::array conditions{"", "type", "code", "quality", "min_level", "max_level", "profile", "item_version"};
        auto line = utf8(category) + " |";
        const auto start = line.size();
        for (std::size_t index = 1; index < conditions.size(); ++index) {
            auto value = trimmed(ruleFields_[index]);
            if (index >= 6 && SendMessageW(ruleFields_[index], CB_GETCURSEL, 0, 0) <= 0) continue;
            if (index == 3) {
                const auto quality = SendMessageW(ruleFields_[index], CB_GETCURSEL, 0, 0);
                if (quality <= 0) continue;
                value = qualityNames[static_cast<std::size_t>(quality)];
                std::ranges::transform(value, value.begin(), [](wchar_t ch) {
                    return static_cast<wchar_t>(std::towlower(ch));
                });
            }
            if (value.empty()) continue;
            if (value.find_first_of(L" \t\r\n|=") != value.npos) {
                throw std::runtime_error("Each condition needs one value.");
            }
            line += std::string{" "} + conditions[index] + "=" + utf8(value);
        }
        if (line.size() == start) line += " *";
        std::istringstream input{line};
        const auto added = bettermule::parseArchiveRules(input);
        if (added.front().minLevel > added.front().maxLevel) {
            throw std::runtime_error("Minimum level exceeds maximum level.");
        }
        const auto existing = readText(rulesText_);
        auto text = (existing.empty() || existing.ends_with(L'\n') ? L"" : L"\r\n") +
            wide(bettermule::formatArchiveRules(added));
        SendMessageW(rulesText_, EM_SETSEL, existing.size(), existing.size());
        SendMessageW(rulesText_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text.c_str()));
        SetWindowTextW(rulesStatus_, L"Rule added. Preview categories or apply the draft.");
    }

    void editSortingRule(unsigned command)
    {
        DWORD first = 0, last = 0;
        SendMessageW(rulesText_, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
        const auto text = readText(rulesText_);
        const auto edit = command == addStarterRules ? bettermule::desktop::insertStarterRules(text) :
            command == toggleRule ? bettermule::desktop::toggleRuleLine(text, first, last) :
                                    bettermule::desktop::moveRuleLine(text, first, last, command == moveRuleUp);
        SetFocus(rulesText_);
        if (!edit) {
            const auto message = command == addStarterRules ? L"The starter rules are already in the draft." :
                command == toggleRule ? L"Select one rule to enable or disable." :
                command == moveRuleUp ? L"Select one rule with another rule above it." :
                                        L"Select one rule with another rule below it.";
            SetWindowTextW(rulesStatus_, message);
            return;
        }
        SendMessageW(rulesText_, EM_SETSEL, edit->first, edit->last);
        SendMessageW(rulesText_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(edit->replacement.c_str()));
        SendMessageW(rulesText_, EM_SETSEL, edit->selectionStart, edit->selectionEnd);
        SendMessageW(rulesText_, EM_SCROLLCARET, 0, 0);
        if (command == addStarterRules)
            SetWindowTextW(rulesStatus_, L"Starter rules added. Preview categories or apply the draft.");
    }

    void importSortingRuleDraft()
    {
        const auto source = bettermule::desktop::chooseFile(window_, L"Sorting rules (*.txt)\0*.txt\0");
        if (source.empty()) return;
        const auto draft = bettermule::desktop::readRuleDraft(source);
        SetFocus(rulesText_);
        SendMessageW(rulesText_, EM_SETSEL, 0, -1);
        SendMessageW(rulesText_, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(draft.c_str()));
        SendMessageW(rulesText_, EM_SETSEL, 0, 0);
        SendMessageW(rulesText_, EM_SCROLLCARET, 0, 0);
        SetWindowTextW(rulesStatus_, L"Draft loaded. Preview categories or apply the rules.");
    }

    void exportSortingRuleDraft()
    {
        const auto draft = readText(rulesText_);
        std::istringstream input{bettermule::desktop::utf8(draft)};
        bettermule::parseArchiveRules(input);
        const auto output = bettermule::desktop::chooseReportFile(window_, L"Export sorting rules", L"BetterMule-rules.txt");
        if (output.empty()) return;
        bettermule::desktop::writeTextReport(output, [&](const auto& append) {
            append(L"\ufeff");
            append(draft);
        });
        SetWindowTextW(rulesStatus_, L"Draft exported.");
    }

    void previewSortingRules()
    {
        std::istringstream input{bettermule::desktop::utf8(readText(rulesText_))};
        const auto draft = bettermule::parseArchiveRules(input);
        const auto data = sortingRuleData(draft);
        const auto preview = bettermule::previewArchiveRules(path_, draft, data.get(), true);
        std::wstring report;
        for (const auto& category : preview.categories) {
            report += wide(category.name) + L"  (" + std::to_wstring(category.count) + L")\r\n";
        }
        SetWindowTextW(rulesStatus_, report.c_str());
        using bettermule::desktop::RulePreviewDialog;
        const auto* names = data.get();
        if (!names) names = archiveTables(105) ? archiveTables(105) : archiveTables(99);
        RulePreviewDialog dialog{preview, names};
        if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(RulePreviewDialog::resource), window_,
                            RulePreviewDialog::procedure, reinterpret_cast<LPARAM>(&dialog)) == -1) {
            throw std::runtime_error("Cannot show the draft categories.");
        }
    }
    void showWithdrawalPane(bool visible)
    {
        if (visible && picks_.empty()) return;
        const bool deferred = !visible && pendingWithdrawal_.has_value();
        if (deferred) resetWithdrawal();
        withdrawVisible_ = visible;
        lastWithdrawalExport_.reset();
        ShowWindow(withdrawalOpenCopy_, SW_HIDE);
        ShowWindow(withdrawalContinue_, SW_HIDE);
        withdrawalProfileScope_.reset();
        clearWithdrawalFeedback();
        showBrowser(!visible);
        ShowWindow(importButton_, visible ? SW_HIDE : SW_SHOW);
        EnableWindow(pathEntry_, !visible);
        for (const auto control : {withdrawalBack_, withdrawalFileLabel_, withdrawalFile_, withdrawalChooseFile_, withdrawalTablesLabel_,
                                    withdrawalTables_, withdrawalTablesBrowse_, withdrawalOutLabel_, withdrawalOut_,
                                    withdrawalOutBrowse_, withdrawalTargetLabel_,
                                    withdrawalTarget_, withdrawalRun_, withdrawalPreview_, withdrawalReport_}) {
            ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
        showSharedWithdrawalControls();
        if (visible) {
            if (readPath(withdrawalTables_).empty()) SetWindowTextW(withdrawalTables_, readText(tables_).c_str());
            const auto report = std::to_wstring(picks_.size()) + L" selected. The edited save goes into a new folder.";
            SetWindowTextW(withdrawalReport_, report.c_str());
            EnableWindow(withdrawalRun_, TRUE);
            EnableWindow(withdrawalPreview_, TRUE);
            EnableWindow(withdrawalChooseFile_, TRUE);
            EnableWindow(withdrawalOutBrowse_, TRUE);
            SetFocus(withdrawalFile_);
        } else if (deferred) {
            load(path_);
            SetFocus(historyButton_);
        } else {
            filter();
        }
    }

    void showSharedWithdrawalControls()
    {
        const bool shared = withdrawVisible_ && SendMessageW(withdrawalTarget_, CB_GETCURSEL, 0, 0) == 2;
        ShowWindow(withdrawalTab_, shared ? SW_SHOW : SW_HIDE);
        ShowWindow(withdrawalReadTabs_, shared ? SW_SHOW : SW_HIDE);
    }

    void chooseWithdrawalDestination()
    {
        if (!withdrawVisible_ || pendingWithdrawal_ || picks_.empty()) return;
        using bettermule::desktop::StorageWithdrawalDestination;
        struct OpenDestination {
            StorageWithdrawalDestination storage;
            std::size_t matches = 0;
            bool lastExport = false;
        };
        const auto counts = markedProfileCounts();
        std::vector<OpenDestination> opened;
        const auto append = [&](StorageWithdrawalDestination candidate, bool lastExport) {
            std::size_t matches = 0;
            if (const auto profile = counts.find(profileName(candidate.profile)); profile != counts.end()) {
                if (const auto format = profile->second.find(candidate.itemVersion); format != profile->second.end())
                    matches = format->second;
            }
            opened.push_back({std::move(candidate), matches, lastExport});
        };
        std::error_code fileError;
        if (lastWithdrawalExport_ && fs::is_regular_file(lastWithdrawalExport_->file, fileError))
            append(*lastWithdrawalExport_, true);
        for (const auto storage : storageWindows_) {
            StorageWithdrawalDestination candidate;
            if (!SendMessageW(storage, bettermule::desktop::storageWithdrawalDestination, 0,
                              reinterpret_cast<LPARAM>(&candidate))) continue;
            if (!opened.empty() && opened.front().lastExport &&
                fs::equivalent(opened.front().storage.file, candidate.file, fileError)) {
                opened.front().storage = std::move(candidate);
                continue;
            }
            append(std::move(candidate), false);
        }

        constexpr UINT browse = 1, firstSave = 2;
        UINT choice = browse;
        if (!opened.empty()) {
            std::ranges::stable_sort(opened, std::greater{}, &OpenDestination::matches);
            const auto menu = CreatePopupMenu();
            if (!menu) throw std::runtime_error("Cannot show the destination save menu.");
            AppendMenuW(menu, MF_STRING, browse, L"Browse for a save…");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            for (std::size_t i = 0; i < opened.size(); ++i) {
                const auto& [storage, matches, lastExport] = opened[i];
                auto label = lastExport ? L"Last export · " + storage.file.filename().wstring() :
                                          storage.file.filename().wstring();
                if (storage.preferredTab) label += L" · Tab " + std::to_wstring(storage.preferredTab);
                label += L" · " + withdrawalFormatLabel({storage.profile, storage.itemVersion}) +
                    L" · " + std::to_wstring(matches) + (matches == 1 ? L" match" : L" matches");
                label += L"  (" + storage.file.parent_path().wstring() + L")";
                for (auto part = label.find(L'&'); part != label.npos; part = label.find(L'&', part + 2))
                    label.insert(part, 1, L'&');
                AppendMenuW(menu, MF_STRING, firstSave + i, label.c_str());
            }
            RECT anchor{};
            GetWindowRect(withdrawalChooseFile_, &anchor);
            choice = static_cast<UINT>(TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
                                                     anchor.right, anchor.bottom, 0, window_, nullptr));
            DestroyMenu(menu);
        }

        if (choice == browse) {
            StorageWithdrawalDestination destination;
            destination.file = bettermule::desktop::chooseFile(window_, L"D2R saves (*.d2s;*.d2i)\0*.d2s;*.d2i\0");
            if (!destination.file.empty()) selectWithdrawalDestination(destination, false);
        } else if (choice >= firstSave && choice - firstSave < opened.size()) {
            const auto& selected = opened[choice - firstSave];
            selectWithdrawalDestination(selected.storage, true, selected.lastExport);
        }
    }

    void selectWithdrawalDestination(const bettermule::desktop::StorageWithdrawalDestination& destination,
                                     bool useDestinationTables, bool lastExport = false)
    {
        if (!bettermule::desktop::isStoragePath(destination.file))
            throw std::runtime_error("Choose a character (.d2s) or shared stash (.d2i) file.");
        SetWindowTextW(withdrawalFile_, destination.file.c_str());
        if (useDestinationTables) SetWindowTextW(withdrawalTables_, destination.tableDirectory.c_str());
        const auto current = SendMessageW(withdrawalTarget_, CB_GETCURSEL, 0, 0);
        if (_wcsicmp(destination.file.extension().c_str(), L".d2i") == 0) {
            SendMessageW(withdrawalTarget_, CB_SETCURSEL, 2, 0);
            showSharedWithdrawalControls();
            readWithdrawalTabs(destination.preferredTab, lastExport);
        } else {
            if (current == 2) SendMessageW(withdrawalTarget_, CB_SETCURSEL, 0, 0);
            showSharedWithdrawalControls();
            const auto target = readWithdrawalTarget();
            if (checkWithdrawalFormat(target.format, withdrawalSelection(target.format))) {
                const auto report = withdrawalFormatLabel(target.format) + L" · " + std::to_wstring(picks_.size()) +
                    L" marked. Preview placement to check available room.";
                SetWindowTextW(withdrawalReport_, report.c_str());
            }
        }
    }

    void readWithdrawalTabs(std::size_t preferredTab = 0, bool continuingExport = false)
    {
        clearWithdrawalFeedback();
        withdrawalProfileScope_.reset();
        const auto file = readPath(withdrawalFile_);
        auto bytes = bettermule::readSave(file);
        const auto tabs = bettermule::readStashTabs(bytes);
        const auto profile = bettermule::sharedStashProfile(utf8(file.filename().wstring()));
        withdrawalTabs_.clear();
        SendMessageW(withdrawalTab_, CB_RESETCONTENT, 0, 0);
        for (std::size_t index = 0; index < tabs.size(); ++index) {
            const auto& tab = tabs[index];
            if (!bettermule::writableSharedTab(tab, profile)) continue;
            withdrawalTabs_.push_back({index + 1, tab.version, tab.type == 1});
            const auto label = L"Tab " + std::to_wstring(index + 1) + (tab.type == 1 ? L" · Rune and gem stacks" : L"");
            SendMessageW(withdrawalTab_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        loadedWithdrawalStash_ = std::move(bytes);
        auto selected = std::ranges::find(withdrawalTabs_, preferredTab, &WithdrawalTab::number);
        bool switchedToOrdinaryTab = false;
        if (continuingExport && selected != withdrawalTabs_.end() && selected->stacks) {
            const auto normal = std::ranges::find_if(withdrawalTabs_, [version = selected->version](const WithdrawalTab& tab) {
                return !tab.stacks && tab.version == version;
            });
            if (normal != withdrawalTabs_.end() && remainingItemsNeedOrdinaryTab({profile, selected->version})) {
                selected = normal;
                switchedToOrdinaryTab = true;
            }
        }
        SendMessageW(withdrawalTab_, CB_SETCURSEL, selected == withdrawalTabs_.end() ? 0 :
                     static_cast<WPARAM>(selected - withdrawalTabs_.begin()), 0);
        if (!withdrawalTabs_.empty()) {
            const auto target = readWithdrawalTarget();
            if (!target.stacks && !checkWithdrawalFormat(target.format, withdrawalSelection(target.format))) return;
        }
        std::wstring report = std::wstring{profileName(profile)} + L"\r\n";
        if (switchedToOrdinaryTab) {
            report += L"Tab " + std::to_wstring(selected->number) +
                L" selected. The remaining items for this save require an ordinary tab.\r\n"
                L"Preview placement to check available room.";
        } else {
            report += withdrawalTabs_.empty() ? L"No writable tabs in this save." : L"Choose a shared stash tab.";
        }
        SetWindowTextW(withdrawalReport_, report.c_str());
    }

    struct WithdrawalFormat {
        bettermule::CharacterProfile profile;
        unsigned version;

        bool operator==(const WithdrawalFormat&) const = default;
    };

    static std::wstring withdrawalFormatLabel(WithdrawalFormat format)
    {
        return std::wstring{profileName(format.profile)} + L" · v" + std::to_wstring(format.version);
    }

    struct WithdrawalTab {
        std::size_t number;
        unsigned version;
        bool stacks;
    };

    struct WithdrawalTarget {
        fs::path file;
        bettermule::SaveBuffer bytes;
        std::int64_t slot;
        bool shared;
        WithdrawalFormat format;
        bool stacks = false;
    };

    WithdrawalTarget readWithdrawalTarget()
    {
        const auto file = readPath(withdrawalFile_);
        const auto target = SendMessageW(withdrawalTarget_, CB_GETCURSEL, 0, 0);
        const bool shared = target == 2;
        if (file.empty() || _wcsicmp(file.extension().c_str(), shared ? L".d2i" : L".d2s")) {
            throw std::runtime_error("Enter the destination save file.");
        }
        auto bytes = bettermule::readSave(file);
        if (shared) {
            const auto tab = static_cast<std::size_t>(SendMessageW(withdrawalTab_, CB_GETCURSEL, 0, 0));
            if (tab >= withdrawalTabs_.size() || bytes != loadedWithdrawalStash_) {
                clearWithdrawalFeedback();
                throw std::runtime_error("Read the shared tabs for this save and choose a destination tab.");
            }
            const auto profile = bettermule::sharedStashProfile(utf8(file.filename().wstring()));
            const auto& selected = withdrawalTabs_[tab];
            return {file, std::move(bytes), static_cast<std::int64_t>(selected.number), true,
                    {profile, selected.version}, selected.stacks};
        }
        using bettermule::CharacterDestination;
        const auto slot = target == 3 ? CharacterDestination::cube : target == 1 ?
            CharacterDestination::personalStash : CharacterDestination::inventory;
        const auto version = bettermule::validateCharacterHeader(bytes);
        const auto profile = bettermule::transferableCharacterProfile(bytes);
        return {file, std::move(bytes), static_cast<std::int64_t>(slot), false, {profile, version}};
    }

    void clearWithdrawalFeedback()
    {
        if (!withdrawalPlacement_ && !mismatchedWithdrawalProfile_ && !withdrawalProfileScope_) return;
        const bool hadPlacement = withdrawalPlacement_.has_value();
        withdrawalPlacement_.reset();
        previewedDestination_.clear();
        if (!previewedPartialIds_.empty()) {
            previewedPartialIds_.clear();
            SetWindowTextW(withdrawalRun_, L"Withdraw items");
        }
        mismatchedWithdrawalProfile_.reset();
        ShowWindow(withdrawalUseMatching_, SW_HIDE);
        SetWindowTextW(withdrawalReport_, L"Preview placement to check the selected destination.");
        if (hadPlacement) layout();
    }

    struct WithdrawalSelection {
        std::vector<std::size_t> ids;
        std::map<std::wstring, std::size_t> excluded;
    };

    WithdrawalSelection withdrawalSelection(WithdrawalFormat format, const bettermule::GameTables* stackTables = nullptr) const
    {
        WithdrawalSelection selection;
        selection.ids.reserve(picks_.size());
        for (const auto id : picks_) {
            const auto row = std::ranges::lower_bound(rows_, id, {}, &Row::id);
            if (row == rows_.end() || row->id != id)
                throw std::runtime_error("An item is missing from this archive view. Refresh the archive.");
            const WithdrawalFormat itemFormat{row->profile, row->itemVersion};
            if (itemFormat != format) {
                ++selection.excluded[withdrawalFormatLabel(itemFormat)];
            } else if (stackTables && !bettermule::canAddToSharedStack(
                           bettermule::readArchivedItem(row->record, stackTables, row->itemVersion), *stackTables)) {
                ++selection.excluded[L"Requires an ordinary tab or character storage"];
            } else {
                selection.ids.push_back(id);
            }
        }
        return selection;
    }

    bool remainingItemsNeedOrdinaryTab(WithdrawalFormat format) const
    {
        if (withdrawalSelection(format).ids.empty()) return false;
        try {
            const auto tables = bettermule::desktop::loadGameTables(readPath(withdrawalTables_), format.version);
            return withdrawalSelection(format, &tables).ids.empty();
        } catch (const std::runtime_error&) {
            // Keep the previous tab when eligibility is unknown. Preview reports the underlying error.
            return false;
        }
    }

    bool checkWithdrawalFormat(WithdrawalFormat format, const WithdrawalSelection& selection)
    {
        if (withdrawalProfileScope_ != format) withdrawalProfileScope_.reset();
        const auto matching = selection.ids.size();
        if (matching && (selection.excluded.empty() || withdrawalProfileScope_)) {
            if (mismatchedWithdrawalProfile_) clearWithdrawalFeedback();
            return true;
        }
        clearWithdrawalFeedback();
        mismatchedWithdrawalProfile_ = format;
        std::wstring report = withdrawalFormatLabel(format) + L" destination\r\n" +
            std::to_wstring(matching) + L" of " + std::to_wstring(picks_.size()) +
            L" selected items match this destination.\r\n\r\nItems for another destination\r\n";
        for (const auto& [label, count] : selection.excluded)
            report += std::wstring{label} + L" · " + std::to_wstring(count) + L"\r\n";
        report += matching ? L"\r\nUse matching items for this destination. Other items stay marked for later." :
                             L"\r\nChoose a different destination or change the selection in the archive.";
        SetWindowTextW(withdrawalReport_, report.c_str());
        ShowWindow(withdrawalUseMatching_, matching ? SW_SHOW : SW_HIDE);
        return false;
    }

    bettermule::GameTables loadWithdrawalTables(const WithdrawalTarget& target) const
    {
        return bettermule::desktop::loadGameTables(readPath(withdrawalTables_), target.format.version);
    }

    std::optional<bettermule::GameTables> stackWithdrawalTables(const WithdrawalTarget& target) const
    {
        if (target.stacks) return loadWithdrawalTables(target);
        return std::nullopt;
    }

    void useMatchingWithdrawalPicks()
    {
        if (!withdrawVisible_ || pendingWithdrawal_ || !mismatchedWithdrawalProfile_) return;
        const auto target = readWithdrawalTarget();
        const auto data = stackWithdrawalTables(target);
        const auto selection = withdrawalSelection(target.format, data ? &*data : nullptr);
        if (target.format != *mismatchedWithdrawalProfile_ || selection.ids.empty()) {
            if (checkWithdrawalFormat(target.format, selection)) SetFocus(withdrawalPreview_);
            return;
        }
        withdrawalProfileScope_ = target.format;
        clearWithdrawalFeedback();
        const auto report = std::to_wstring(selection.ids.size()) + L" for " + withdrawalFormatLabel(target.format) +
            L". Preview placement to check available room.\r\n" +
            std::to_wstring(picks_.size() - selection.ids.size()) + L" stay marked for another destination.";
        SetWindowTextW(withdrawalReport_, report.c_str());
        SetFocus(withdrawalPreview_);
    }

    bettermule::WithdrawalPreview previewWithdrawalPlacement(WithdrawalTarget& target,
        const std::vector<std::size_t>& ids, const bettermule::GameTables& tables)
    {
        const bool compareTabs = target.shared && !target.stacks;
        const auto previewTab = [&](std::int64_t slot) {
            return bettermule::previewArchiveWithdrawal(path_, target.bytes, target.file.filename(), slot,
                target.shared, ids, &tables, compareTabs);
        };
        auto best = previewTab(target.slot);
        if (!compareTabs || best.incoming.size() == ids.size()) return best;

        std::optional<std::size_t> bestTab;
        for (std::size_t index = 0; index < withdrawalTabs_.size(); ++index) {
            const auto& tab = withdrawalTabs_[index];
            const auto slot = static_cast<std::int64_t>(tab.number);
            if (tab.stacks || tab.version != target.format.version || slot == target.slot) continue;
            try {
                auto preview = previewTab(slot);
                if (preview.incoming.size() <= best.incoming.size()) continue;
                best = std::move(preview);
                bestTab = index;
                if (best.incoming.size() == ids.size()) break;
            } catch (const std::runtime_error&) {
                // Skip alternate tabs that cannot be previewed.
            }
        }
        if (best.incoming.empty())
            throw bettermule::WithdrawalSpaceError("No matching ordinary tab has room for any of the selected items");
        if (bestTab) {
            SendMessageW(withdrawalTab_, CB_SETCURSEL, *bestTab, 0);
            target.slot = static_cast<std::int64_t>(withdrawalTabs_[*bestTab].number);
        }
        return best;
    }

    void showWithdrawalPreview()
    {
        if (!withdrawVisible_ || pendingWithdrawal_ || picks_.empty()) return;
        clearWithdrawalFeedback();
        auto target = readWithdrawalTarget();
        auto data = stackWithdrawalTables(target);
        auto selection = withdrawalSelection(target.format, data ? &*data : nullptr);
        if (!checkWithdrawalFormat(target.format, selection)) return;
        const auto requested = selection.ids.size();
        if (!data) data = loadWithdrawalTables(target);
        const auto originalSlot = target.slot;
        auto preview = previewWithdrawalPlacement(target, selection.ids, *data);
        const auto count = preview.incoming.size();
        const bool partial = preview.stacks.empty() && count < requested;
        const auto kept = picks_.size() - (partial ? count : requested);
        auto report = partial ? L"Only " + std::to_wstring(count) + L" of " + std::to_wstring(requested) +
            L" fit on this tab." : std::to_wstring(count) + (count == 1 ? L" item fits." : L" items fit.");
        report += L"\r\nGray cells are occupied. Blue cells show incoming items.\r\n\r\n";
        if (!preview.stacks.empty()) {
            report = std::to_wstring(requested) + (requested == 1 ? L" item · " : L" items · ") +
                std::to_wstring(preview.stacks.size()) + (preview.stacks.size() == 1 ? L" stack" : L" stacks") +
                L"\r\nCurrent + incoming → final count (limit 99)\r\n\r\n";
            for (const auto& change : preview.stacks) {
                report += wide(data->itemName(change.code)) + L"  ·  " + std::to_wstring(change.before) + L" + " +
                          std::to_wstring(change.added) + L" → " + std::to_wstring(change.before + change.added) + L"\r\n";
                bettermule::desktop::ItemVisual icon;
                icon.artworkKey = icon.code = wide(change.code);
                icon.sprite = wide(data->inventoryImage(change.code));
                artwork_.cacheItem(icon);
            }
        }
        for (const auto& item : preview.incoming) {
            report += wide(data->itemName(item.code)) + L"  ·  Column " + std::to_wstring(item.x + 1) +
                L", row " + std::to_wstring(item.y + 1) + L"  ·  " + std::to_wstring(item.width) +
                L" × " + std::to_wstring(item.height) + L"\r\n";
        }
        previewedDestination_ = std::move(target.bytes);
        if (partial) {
            for (const auto& item : preview.incoming) previewedPartialIds_.push_back(selection.ids.at(item.recordIndex));
            const auto label = L"Withdraw " + std::to_wstring(count) + L" that fit";
            SetWindowTextW(withdrawalRun_, label.c_str());
        }
        withdrawalPlacement_ = std::move(preview);
        if (kept) report.insert(0, std::to_wstring(kept) + (kept == 1 ?
            L" item stays marked for another destination.\r\n" : L" items stay marked for another destination.\r\n"));
        if (target.slot != originalSlot) {
            report.insert(0, L"Tab " + std::to_wstring(target.slot) + L" fits more items than Tab " +
                std::to_wstring(originalSlot) + L" and was selected for this batch.\r\n");
        }
        report.insert(0, withdrawalFormatLabel(target.format) + L"\r\n");
        SetWindowTextW(withdrawalReport_, report.c_str());
        layout();
        InvalidateRect(withdrawalGrid_, nullptr, FALSE);
    }

    void drawWithdrawalPreview(const DRAWITEMSTRUCT& brushTarget) const
    {
        if (withdrawalPlacement_) artwork_.drawPlacement(brushTarget, *withdrawalPlacement_, font_, GetDpiForWindow(window_));
    }

    void runWithdrawal()
    {
        if (!withdrawVisible_ || (!pendingWithdrawal_ && picks_.empty())) return;
        const auto target = pendingWithdrawal_ ? std::nullopt : std::optional{readWithdrawalTarget()};
        auto data = target ? stackWithdrawalTables(*target) : std::nullopt;
        auto selection = target ? withdrawalSelection(target->format, data ? &*data : nullptr) : WithdrawalSelection{};
        if (target && !checkWithdrawalFormat(target->format, selection)) return;
        const auto output = fs::absolute(newExportFolder(withdrawalOut_));
        if (target) {
            if (withdrawalPlacement_ && target->bytes != previewedDestination_) {
                clearWithdrawalFeedback();
                throw std::runtime_error("The destination changed. Preview the placement again.");
            }
            if (!previewedPartialIds_.empty()) {
                if (!std::ranges::includes(selection.ids, previewedPartialIds_)) {
                    clearWithdrawalFeedback();
                    throw std::runtime_error("The marked items changed. Preview the placement again.");
                }
                selection.ids = previewedPartialIds_;
            }
            if (!data) data = loadWithdrawalTables(*target);
            bettermule::desktop::StorageWithdrawalDestination destination{
                {}, target->shared ? static_cast<std::size_t>(target->slot) : 0,
                readPath(withdrawalTables_), target->format.profile, target->format.version
            };
            pendingWithdrawal_ = target->shared
                ? bettermule::withdrawSharedItems(path_, target->bytes, target->file.filename(), target->slot,
                                                  selection.ids, &*data)
                : bettermule::withdrawCharacterItems(path_, target->bytes, target->file.filename(),
                    static_cast<bettermule::CharacterDestination>(target->slot), selection.ids, &*data);
            pendingWithdrawalDestination_ = std::move(destination);
            for (const auto id : selection.ids) picks_.erase(id);
            clearWithdrawalFeedback();
            EnableWindow(withdrawalPreview_, FALSE);
            for (const auto control : {withdrawalFile_, withdrawalChooseFile_, withdrawalTables_, withdrawalTablesBrowse_, withdrawalTarget_, withdrawalTab_,
                                        withdrawalReadTabs_}) EnableWindow(control, FALSE);
            SetWindowTextW(withdrawalRun_, L"Retry export");
            ShowWindow(withdrawalContinue_, SW_HIDE);
        }
        fs::path exported;
        try {
            exported = publishArchiveCopy(bettermule::readWithdrawalExport(path_, pendingWithdrawal_->batch), output);
        } catch (const std::exception& error) {
            showError(error.what());
            return;
        }
        const auto batch = *pendingWithdrawal_;
        pendingWithdrawalDestination_.file = exported;
        lastWithdrawalExport_ = std::move(pendingWithdrawalDestination_);
        ShowWindow(withdrawalOpenCopy_, SW_SHOW);
        resetWithdrawal();
        load(path_);
        ShowWindow(withdrawalContinue_, picks_.empty() ? SW_HIDE : SW_SHOW);
        auto message = L"Withdrawal " + std::to_wstring(batch.batch) + L" exported " +
            std::to_wstring(batch.count) + (batch.count == 1 ? L" item.\r\n" : L" items.\r\n") + exported.wstring();
        EnableWindow(withdrawalRun_, !picks_.empty());
        EnableWindow(withdrawalPreview_, !picks_.empty());
        EnableWindow(withdrawalChooseFile_, !picks_.empty());
        EnableWindow(withdrawalOutBrowse_, !picks_.empty());
        if (!picks_.empty()) {
            SetWindowTextW(withdrawalFile_, L"");
            SetFocus(withdrawalContinue_);
            message += L"\r\n\r\n" + std::to_wstring(picks_.size()) +
                L" still marked. Use last export to continue in this copy, or choose another save.";
        }
        SetWindowTextW(withdrawalReport_, message.c_str());
    }

    void resetWithdrawal()
    {
        pendingWithdrawal_.reset();
        pendingWithdrawalDestination_ = {};
        withdrawalProfileScope_.reset();
        for (const auto control : {withdrawalFile_, withdrawalChooseFile_, withdrawalTables_, withdrawalTablesBrowse_, withdrawalTarget_, withdrawalTab_,
                                    withdrawalReadTabs_}) EnableWindow(control, TRUE);
        SetWindowTextW(withdrawalRun_, L"Withdraw items");
        SetWindowTextW(withdrawalOut_, L"");
    }

    void openLastWithdrawalCopy()
    {
        if (!withdrawVisible_ || !lastWithdrawalExport_) return;
        const auto& saved = *lastWithdrawalExport_;
        openExportedCopy({saved.file, saved.tableDirectory, saved.preferredTab});
    }

    void continueLastWithdrawal()
    {
        if (!withdrawVisible_ || pendingWithdrawal_ || picks_.empty() || !lastWithdrawalExport_) return;
        const auto& saved = *lastWithdrawalExport_;
        std::error_code fileError;
        if (!fs::is_regular_file(saved.file, fileError))
            throw std::runtime_error("The last export is unavailable. Choose a destination save.");
        selectWithdrawalDestination(saved, true, true);
        if (readPath(withdrawalOut_).empty()) {
            const auto parent = saved.file.parent_path().parent_path().parent_path();
            const auto folder = bettermule::desktop::suggestExportFolder(parent, L"BetterMule-withdrawal");
            SetWindowTextW(withdrawalOut_, folder.c_str());
        }
        SetFocus(IsWindowVisible(withdrawalUseMatching_) ? withdrawalUseMatching_ : withdrawalPreview_);
    }

    void beginImport(bool preview)
    {
        if (importJob_.valid()) return;
        const auto destination = readPath(pathEntry_);
        const auto source = readPath(source_);
        const auto directory = readPath(tables_);
        const auto index = SendMessageW(profile_, CB_GETCURSEL, 0, 0);
        if (destination.empty() || source.empty() ||
            index < 1 || static_cast<std::size_t>(index) >= profileChoices.size()) {
            throw std::runtime_error("Enter the archive and GoMule paths and select the collection profile.");
        }
        if (!bettermule::desktop::isArchivePath(destination)) {
            throw std::runtime_error("Use an archive filename ending in .sqlite3, .sqlite, or .db.");
        }
        const auto profile = *profileChoices[static_cast<std::size_t>(index)].profile;
        if (!SetTimer(window_, importTimer, 100, nullptr)) {
            throw std::runtime_error("Cannot start the import worker.");
        }
        try {
            importJob_ = std::async(std::launch::async, [destination, source, profile, directory, preview] {
                const auto tables = bettermule::desktop::loadGameTables(directory);
                return bettermule::importGoMuleCollection(destination, source, profile, tables, preview);
            });
        } catch (...) {
            KillTimer(window_, importTimer);
            throw;
        }
        importPreview_ = preview;
        for (const auto control : {importButton_, previewImport_, runImport_, pathEntry_, source_, tables_, tablesBrowse_, profile_}) {
            EnableWindow(control, FALSE);
        }
        SetWindowTextW(importReport_, preview ? L"Checking GoMule files…" : L"Importing GoMule items…");
    }

    void finishImport()
    {
        if (!importJob_.valid() || importJob_.wait_for(std::chrono::seconds{0}) != std::future_status::ready) {
            return;
        }
        KillTimer(window_, importTimer);
        for (const auto control : {importButton_, previewImport_, runImport_, pathEntry_, source_, tables_, tablesBrowse_, profile_}) {
            EnableWindow(control, TRUE);
        }
        const auto report = importJob_.get();
        std::wstring details = (importPreview_ ? L"Ready to import " : L"Imported ") +
            std::to_wstring(report.imported) + L" items · " +
            std::to_wstring(report.files.size()) + L" files\r\n" + std::to_wstring(report.repeated) +
            L" already imported · " + std::to_wstring(report.empty) + L" empty · " +
            std::to_wstring(report.failed) + L" failed\r\n\r\n";
        for (const auto& file : report.files) {
            details += file.source.filename().wstring() + L"   ";
            if (!file.error.empty()) details += wide(file.error);
            else if (file.batch.repeated) details += L"Already imported";
            else if (file.batch.count == 0) details += L"Empty";
            else details += std::to_wstring(file.batch.count) + (importPreview_ ? L" items ready" : L" items imported");
            details += L"\r\n";
        }
        if (!importPreview_ && (report.imported || report.repeated)) {
            try {
                load(readPath(pathEntry_));
            } catch (const std::exception& error) {
                details += L"\r\nArchive refresh failed. " + wide(error.what());
            }
        }
        SetWindowTextW(importReport_, details.c_str());
    }

    void openDroppedFile(HDROP drop)
    {
        const auto count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
        const auto length = count == 1 ? DragQueryFileW(drop, 0, nullptr, 0) : 0;
        std::wstring filename(static_cast<std::size_t>(length) + 1, L'\0');
        const auto copied = length ? DragQueryFileW(drop, 0, filename.data(), length + 1) : 0;
        DragFinish(drop);
        if (!copied) {
            throw std::runtime_error("Drop one save or archive file at a time.");
        }
        filename.resize(copied);
        openFile(fs::path{filename});
    }

    const PropertyChoice* selectedProperty() const
    {
        const auto index = SendMessageW(propertyFilter_, CB_GETCURSEL, 0, 0);
        return index > 0 ? &properties_.at(static_cast<std::size_t>(index - 1)) : nullptr;
    }

    void populateProperties(std::set<std::string> keys, bool sameArchive)
    {
        const bool hasTables = archiveTables(105) || archiveTables(99);
        const auto* previous = sameArchive && hasTables ? selectedProperty() : nullptr;
        const auto selected = previous ? previous->key : std::string{};
        // Retain a selected property even if the last matching item was just withdrawn.
        if (!selected.empty()) keys.insert(selected);
        properties_.clear();
        for (const auto& key : keys) properties_.push_back({key, bettermule::desktop::propertyLabel(key)});
        std::ranges::sort(properties_, {}, &PropertyChoice::label);
        SendMessageW(propertyFilter_, CB_RESETCONTENT, 0, 0);
        const auto prompt = hasTables ? L"Any property" : L"Properties need D2R data";
        SendMessageW(propertyFilter_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(prompt));
        WPARAM selection = 0;
        for (const auto& property : properties_) {
            const auto index = SendMessageW(propertyFilter_, CB_ADDSTRING, 0,
                                            reinterpret_cast<LPARAM>(property.label.c_str()));
            if (property.key == selected) selection = index;
        }
        SendMessageW(propertyFilter_, CB_SETCURSEL, selection, 0);
        EnableWindow(propertyFilter_, !properties_.empty());
        if (sameArchive && !selection) clearBounds();
    }

    void clearBounds()
    {
        updatingFilters_ = true;
        SetWindowTextW(minValue_, L"");
        SetWindowTextW(maxValue_, L"");
        updatingFilters_ = false;
    }

    void resetFilters()
    {
        pinned_.clear();
        SetWindowTextW(filterName_, L"");
        SendMessageW(categories_, LB_SETCURSEL, 0, 0);
        SendMessageW(qualityFilter_, CB_SETCURSEL, 0, 0);
        SendMessageW(browseProfile_, CB_SETCURSEL, 0, 0);
        SendMessageW(formatFilter_, CB_SETCURSEL, 0, 0);
        SendMessageW(propertyFilter_, CB_SETCURSEL, 0, 0);
        updatingFilters_ = true;
        SetWindowTextW(search_, L"");
        updatingFilters_ = false;
        clearBounds();
    }

    const bettermule::desktop::ProfileChoice& currentBrowseProfile() const
    {
        const auto index = SendMessageW(browseProfile_, CB_GETCURSEL, 0, 0);
        return profileChoices[index == CB_ERR ? 0 : static_cast<std::size_t>(index)];
    }

    unsigned currentBrowseFormat() const
    {
        constexpr std::array versions{0u, 99u, 105u};
        const auto index = SendMessageW(formatFilter_, CB_GETCURSEL, 0, 0);
        return index == CB_ERR ? 0 : versions[static_cast<std::size_t>(index)];
    }

    std::size_t selectedCategory() const
    {
        const auto item = SendMessageW(categories_, LB_GETCURSEL, 0, 0);
        if (item == LB_ERR) return 0;
        const auto category = SendMessageW(categories_, LB_GETITEMDATA, item, 0);
        return category == LB_ERR ? 0 : static_cast<std::size_t>(category);
    }

    void refreshCategoryCounts(std::size_t selected)
    {
        const auto& profile = currentBrowseProfile();
        const auto format = currentBrowseFormat();
        std::vector<std::size_t> counts(categoryNames_.size());
        profileItemCount_ = 0;
        unreadable_ = 0;
        for (const auto& row : rows_) {
            if (!profile.includes(row.profile) || (format && row.itemVersion != format)) continue;
            ++profileItemCount_;
            ++counts[row.category];
            if (row.unreadable) ++unreadable_;
        }
        counts[0] = profileItemCount_;
        SendMessageW(categories_, WM_SETREDRAW, FALSE, 0);
        SendMessageW(categories_, LB_RESETCONTENT, 0, 0);
        const bool hideEmpty = SendMessageW(hideEmptyCategories_, BM_GETCHECK, 0, 0) == BST_CHECKED;
        shownEmptyCategory_.reset();
        LRESULT selectedItem = 0;
        for (std::size_t i = 0; i < categoryNames_.size(); ++i) {
            if (hideEmpty && i != 0 && counts[i] == 0) {
                if (i != selected) continue;
                shownEmptyCategory_ = i;
            }
            const auto label = (i == 0 ? L"All items" : categoryNames_[i]) + L"  (" + std::to_wstring(counts[i]) + L")";
            const auto item = SendMessageW(categories_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            if (item < 0) continue;
            SendMessageW(categories_, LB_SETITEMDATA, item, i);
            if (i == selected) selectedItem = item;
        }
        SendMessageW(categories_, LB_SETCURSEL, selectedItem, 0);
        SendMessageW(categories_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(categories_, nullptr, TRUE);
    }

    void refreshFilters(const std::wstring& name)
    {
        savedFilters_.clear();
        SendMessageW(filterName_, CB_RESETCONTENT, 0, 0);
        for (auto control : {filterName_, filterLoad_, filterSave_, filterDelete_}) EnableWindow(control, FALSE);
        savedFilters_ = bettermule::readArchiveFilters(path_);
        for (const auto& saved : savedFilters_) {
            SendMessageW(filterName_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide(saved.name).c_str()));
        }
        SetWindowTextW(filterName_, name.c_str());
        EnableWindow(filterName_, TRUE);
        EnableWindow(filterSave_, TRUE);
        EnableWindow(filterLoad_, !savedFilters_.empty());
        EnableWindow(filterDelete_, !savedFilters_.empty());
    }

    std::vector<PropertyRange> currentRanges() const
    {
        auto result = pinned_;
        if (const auto* property = selectedProperty()) {
            PropertyRange range{property->key, {}, {}};
            const auto low = trimmed(minValue_);
            const auto high = trimmed(maxValue_);
            if (!low.empty()) range.minimum = bettermule::parsePropertyBound(utf8(low));
            if (!high.empty()) range.maximum = bettermule::parsePropertyBound(utf8(high));
            if (range.minimum && range.maximum && *range.minimum > *range.maximum) {
                throw std::runtime_error("Min cannot be greater than Max.");
            }
            result.push_back(range);
        }
        return result;
    }

    void pinProperty()
    {
        if (!selectedProperty()) return;
        auto ranges = currentRanges();
        if (std::ranges::find(pinned_, ranges.back()) == pinned_.end()) pinned_ = std::move(ranges);
        SendMessageW(propertyFilter_, CB_SETCURSEL, 0, 0);
        clearBounds();
        filter();
        SetFocus(propertyFilter_);
    }

    void manageRanges()
    {
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot show pinned conditions.");
        AppendMenuW(menu, MF_GRAYED, 0, L"All required · click to remove");
        for (std::size_t i = 0; i < pinned_.size(); ++i) {
            const auto& range = pinned_[i];
            auto label = bettermule::desktop::propertyLabel(range.key);
            if (range.minimum && range.maximum) {
                label += L"  " + std::to_wstring(*range.minimum) + L" … " + std::to_wstring(*range.maximum);
            } else if (range.minimum) label += L" ≥ " + std::to_wstring(*range.minimum);
            else if (range.maximum) label += L" ≤ " + std::to_wstring(*range.maximum);
            AppendMenuW(menu, MF_STRING, i + 1, label.c_str());
        }
        RECT anchor{};
        GetWindowRect(pinnedMenu_, &anchor);
        const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, anchor.left, anchor.bottom,
                                           0, window_, nullptr);
        DestroyMenu(menu);
        if (choice > 0 && static_cast<std::size_t>(choice) <= pinned_.size()) {
            pinned_.erase(pinned_.begin() + choice - 1);
            filter();
        }
    }

    void applyFilter(const ArchiveFilter& saved)
    {
        const auto category = std::ranges::find(categoryNames_, wide(saved.category));
        if (category == categoryNames_.end()) throw std::runtime_error("Saved category no longer exists.");
        std::size_t selected = 0;
        for (const auto& range : saved.ranges) {
            const auto it = std::ranges::find(properties_, range.key, &PropertyChoice::key);
            if (it == properties_.end()) throw std::runtime_error("Property unavailable in this archive: " + range.key);
            selected = 1 + (it - properties_.begin());
        }
        pinned_ = saved.ranges;
        std::wstring low, high;
        if (selected) {
            const auto& last = pinned_.back();
            if (last.minimum) low = std::to_wstring(*last.minimum);
            if (last.maximum) high = std::to_wstring(*last.maximum);
            pinned_.pop_back();
        }
        updatingFilters_ = true;
        refreshCategoryCounts(static_cast<std::size_t>(category - categoryNames_.begin()));
        SendMessageW(qualityFilter_, CB_SETCURSEL, saved.quality, 0);
        SendMessageW(propertyFilter_, CB_SETCURSEL, selected, 0);
        SetWindowTextW(search_, wide(saved.query).c_str());
        SetWindowTextW(minValue_, low.c_str());
        SetWindowTextW(maxValue_, high.c_str());
        updatingFilters_ = false;
        filter();
    }

    void manageFilter(int command)
    {
        const auto name = trimmed(filterName_);
        if (name.empty()) throw std::runtime_error("Enter or select a filter name.");
        const auto key = utf8(name);
        const auto it = std::ranges::find(savedFilters_, key, &ArchiveFilter::name);
        const auto existing = it == savedFilters_.end() ? std::nullopt : std::optional{*it};
        if (!existing && command != saveFilter) throw std::runtime_error("Select a saved filter first.");
        if (command == loadFilter) {
            applyFilter(*existing);
            return;
        }
        const bool saving = command == saveFilter;
        ArchiveFilter draft;
        if (saving) {
            const auto category = selectedCategory();
            draft = {key, utf8(categoryNames_.at(category)), utf8(trimmed(search_)),
                     static_cast<int>(SendMessageW(qualityFilter_, CB_GETCURSEL, 0, 0)), currentRanges()};
        }
        if (existing) {
            const auto prompt = (saving ? L"Replace saved filter “" : L"Delete saved filter “") + name + L"”?";
            if (MessageBoxW(window_, prompt.c_str(), L"BetterMule", MB_YESNO | MB_DEFBUTTON2) != IDYES) return;
        }
        bettermule::changeArchiveFilter(path_, key, existing ? &*existing : nullptr, saving ? &draft : nullptr);
        refreshFilters(saving ? name : L"");
        SetWindowTextW(status_, saving ? L"Filter saved in this archive." : L"Saved filter deleted.");
    }

    void setComparing(bool compare)
    {
        if (comparing_ == compare) return;
        comparing_ = compare;
        gridCapacity_ = gridColumns() * gridRows();
        layoutListColumns();
    }

    void populateSubsetProperties()
    {
        auto& compareKey = subsetCompareKey();
        std::set<std::string> keys;
        for (const auto index : visible_) {
            for (const auto& property : rows_[index].properties) keys.insert(property.key);
        }
        subsetProperties_.clear();
        for (const auto& key : keys) subsetProperties_.push_back({key, bettermule::desktop::propertyLabel(key)});
        std::ranges::sort(subsetProperties_, {}, &PropertyChoice::label);
        SendMessageW(subsetProperty_, CB_RESETCONTENT, 0, 0);
        SendMessageW(subsetProperty_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(
            keys.empty() ? L"No numeric properties" : L"Archive order"));
        WPARAM selected = 0;
        for (const auto& property : subsetProperties_) {
            const auto index = SendMessageW(subsetProperty_, CB_ADDSTRING, 0,
                                            reinterpret_cast<LPARAM>(property.label.c_str()));
            if (index > 0 && property.key == compareKey) selected = index;
        }
        if (!selected) compareKey.clear();
        SendMessageW(subsetProperty_, CB_SETCURSEL, selected, 0);
        EnableWindow(subsetProperty_, !keys.empty());
    }

    void changeSubsetComparison()
    {
        if (!showingSubset()) return;
        const auto choice = SendMessageW(subsetProperty_, CB_GETCURSEL, 0, 0);
        subsetCompareKey() = choice > 0 ? subsetProperties_.at(static_cast<std::size_t>(choice - 1)).key : "";
        filter(0, false);
    }

    void filter(std::size_t first = 0, bool refreshSubsetProperties = true)
    {
        if (path_.empty() || updatingFilters_) return;
        if (showingSubset()) {
            rangeError_.clear();
            visible_.clear();
            const auto& ids = subsetIds();
            for (std::size_t index = 0; index < rows_.size(); ++index) {
                if (ids.contains(rows_[index].id)) visible_.push_back(index);
            }
            if (refreshSubsetProperties) populateSubsetProperties();
            const auto& key = subsetCompareKey();
            const bool compare = !key.empty();
            setComparing(compare);
            percent_ = compare && bettermule::desktop::propertyLabel(key).ends_with(L" (%)");
            if (compare) {
                for (const auto index : visible_) {
                    auto& row = rows_[index];
                    row.match = bettermule::matchingProperty(row.properties, key, {}, {});
                }
                sortByProperty();
            }
            showPage(first);
            return;
        }
        auto query = trimmed(search_);
        std::ranges::transform(query, query.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
        const auto selection = selectedCategory();
        const auto quality = SendMessageW(qualityFilter_, CB_GETCURSEL, 0, 0);
        const auto& profile = currentBrowseProfile();
        const auto format = currentBrowseFormat();
        const auto* property = selectedProperty();
        const auto count = L"Pinned (" + std::to_wstring(pinned_.size()) + L") ▾";
        SetWindowTextW(pinnedMenu_, count.c_str());
        EnableWindow(pinnedMenu_, !pinned_.empty());
        EnableWindow(minValue_, property != nullptr);
        EnableWindow(maxValue_, property != nullptr);
        EnableWindow(pin_, property != nullptr);
        const bool compare = property || !pinned_.empty();
        setComparing(compare);
        rangeError_.clear();
        visible_.clear();
        matchingPicks_ = 0;
        std::vector<PropertyRange> ranges;
        try {
            ranges = currentRanges();
        } catch (const std::runtime_error& error) {
            rangeError_ = wide(error.what());
            showPage(0);
            return;
        }
        percent_ = compare && bettermule::desktop::propertyLabel(ranges.back().key).ends_with(L" (%)");
        for (std::size_t index = 0; index < rows_.size(); ++index) {
            auto& row = rows_[index];
            if (!profile.includes(row.profile) || (format && row.itemVersion != format)) continue;
            if (selection != 0 && selection != row.category) continue;
            if (quality > 0 && static_cast<unsigned>(quality - 1) != row.quality) continue;
            if (row.searchName.find(query) == std::wstring::npos &&
                row.cells[0].find(query) == std::wstring::npos && row.cells[5] != query) continue;
            if (compare) {
                const auto match = bettermule::matchRanges(row.properties, ranges);
                if (!match) continue;
                row.match = *match;
            }
            visible_.push_back(index);
            if (picks_.contains(row.id)) ++matchingPicks_;
        }
        if (compare) sortByProperty();
        showPage(first);
    }

    void sortByProperty()
    {
        // The archive is ordered by ID, which breaks ties consistently across pages.
        // Missing values sort below every measured roll, including negative values.
        std::ranges::stable_sort(visible_, std::ranges::greater{}, [this](std::size_t index) {
            return rows_[index].match;
        });
    }

    void showPage(std::size_t first)
    {
        const auto size = activePageSize();
        firstVisible_ = visible_.empty() ? 0 : std::min(first, visible_.size() - 1) / size * size;
        const auto end = pageEnd();
        resetGridHover();
        gridItems_.clear();
        for (auto index = firstVisible_; index < end; ++index) {
            auto& row = rows_[visible_[index]];
            row.cells[1] = comparing_ ? (row.match ? std::to_wstring(*row.match) + (percent_ ? L"%" : L"") : L"—") : L"";
        }
        if (listView_) renderList(firstVisible_, end);
        else renderGrid(firstVisible_, end);
        EnableWindow(previous_, firstVisible_ > 0);
        EnableWindow(next_, end < visible_.size());
        auto status = visible_.size() > size
            ? L"Items " + std::to_wstring(firstVisible_ + 1) + L"–" + std::to_wstring(end) +
              L" of " + std::to_wstring(visible_.size()) + L" matching"
            : std::to_wstring(visible_.size()) + L" of " + std::to_wstring(profileItemCount_) + L" items";
        if (copyLookup_) {
            status = std::to_wstring(visible_.size()) + (visible_.size() == 1 ? L" copy in archive" : L" copies in archive");
            if (visible_.size() > size) status += L" · Items " + std::to_wstring(firstVisible_ + 1) + L"–" + std::to_wstring(end);
        } else if (reviewingBatch()) {
            status = std::to_wstring(picks_.size()) + L" selected";
            if (visible_.size() > size) status += L" · Items " + std::to_wstring(firstVisible_ + 1) + L"–" + std::to_wstring(end);
            std::wstring summary;
            for (const auto& [profile, formats] : markedProfileCounts()) {
                if (!summary.empty()) summary += L"\r\n";
                summary += profile;
                for (const auto& [format, count] : formats)
                    summary += L"   ·   v" + std::to_wstring(format) + L"  (" + std::to_wstring(count) + L")";
            }
            SetWindowTextW(reviewProfiles_, summary.c_str());
        } else {
            if (!pinned_.empty() && !selectedProperty()) status += L"  ·  " + bettermule::desktop::propertyLabel(pinned_.back().key);
            if (unreadable_) status += L"  ·  " + std::to_wstring(unreadable_) + L" without property data";
        }
        SetWindowTextW(status_, rangeError_.empty() ? status.c_str() : rangeError_.c_str());
        EnableWindow(report_, !visible_.empty() && rangeError_.empty());
        updatePicks();
    }

    void renderList(std::size_t first, std::size_t end)
    {
        renderingPage_ = true;
        SendMessageW(items_, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(items_);
        for (auto index = first; index < end; ++index) {
            auto& entry = rows_[visible_[index]];
            auto& cells = entry.cells;
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = static_cast<int>(index - first);
            item.pszText = cells[0].data();
            const int row = ListView_InsertItem(items_, &item);
            if (row >= 0) {
                for (std::size_t column = 1; column < cells.size(); ++column) {
                    ListView_SetItemText(items_, row, static_cast<int>(column), cells[column].data());
                }
                ListView_SetCheckState(items_, row, picks_.contains(entry.id));
            }
        }
        renderingPage_ = false;
        SendMessageW(items_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(items_, nullptr, TRUE);
    }

    std::size_t activePageSize() const { return listView_ ? pageSize : gridCapacity_; }

    std::size_t pageEnd() const
    {
        return std::min(visible_.size(), firstVisible_ + activePageSize());
    }

    bool pageIsPicked() const
    {
        const auto end = pageEnd();
        if (firstVisible_ >= end) return false;
        for (auto index = firstVisible_; index < end; ++index) {
            if (!picks_.contains(rows_[visible_[index]].id)) return false;
        }
        return true;
    }

    void changePagePicks()
    {
        if (!browsing() || !rangeError_.empty() || firstVisible_ >= pageEnd()) return;
        using bettermule::desktop::ArchiveMarkAction;
        setResultMarks(firstVisible_, pageEnd(), pageIsPicked() ? ArchiveMarkAction::clear : ArchiveMarkAction::select);
    }

    void setResultMarks(std::size_t first, std::size_t end, bettermule::desktop::ArchiveMarkAction action)
    {
        const auto changed = bettermule::desktop::setArchiveResultMarks(
            picks_, rows_, std::span{visible_}.subspan(first, end - first), action);
        if (!showingSubset()) {
            matchingPicks_ += changed.added;
            matchingPicks_ -= changed.removed;
        }
        if (reviewingBatch()) {
            filter(firstVisible_);
            return;
        }
        if (listView_) {
            renderingPage_ = true;
            SendMessageW(items_, WM_SETREDRAW, FALSE, 0);
            const auto pageLast = pageEnd();
            for (auto index = firstVisible_; index < pageLast; ++index) {
                ListView_SetCheckState(items_, static_cast<int>(index - firstVisible_), picks_.contains(rows_[visible_[index]].id));
            }
            SendMessageW(items_, WM_SETREDRAW, TRUE, 0);
            renderingPage_ = false;
        }
        InvalidateRect(listView_ ? items_ : grid_, nullptr, FALSE);
        updatePicks();
    }

    void showResultMarksMenu()
    {
        if (!browsing() || !rangeError_.empty() || visible_.empty()) return;
        resetGridHover();
        const auto selected = showingSubset()
            ? static_cast<std::size_t>(std::ranges::count_if(visible_, [this](std::size_t index) {
                return picks_.contains(rows_[index].id);
            }))
            : matchingPicks_;
        const auto total = visible_.size();
        const auto markLabel = L"Select all results (" + std::to_wstring(total) + L")";
        const auto clearLabel = L"Clear marks in results (" + std::to_wstring(selected) + L")";
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot show selection actions.");
        constexpr UINT mark = 1, clear = 2, invert = 3;
        AppendMenuW(menu, MF_STRING | (selected == total ? MF_GRAYED : 0), mark, markLabel.c_str());
        AppendMenuW(menu, MF_STRING | (selected == 0 ? MF_GRAYED : 0), clear, clearLabel.c_str());
        if (!reviewingBatch()) {
            const auto invertLabel = L"Invert marks in results (" + std::to_wstring(total - selected) + L" selected)";
            AppendMenuW(menu, MF_STRING, invert, invertLabel.c_str());
        }
        RECT anchor{};
        GetWindowRect(pagePicks_, &anchor);
        SendMessageW(pagePicks_, BCM_SETDROPDOWNSTATE, TRUE, 0);
        const auto choice = TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
                                           anchor.right, anchor.bottom, 0, window_, nullptr);
        SendMessageW(pagePicks_, BCM_SETDROPDOWNSTATE, FALSE, 0);
        DestroyMenu(menu);
        using bettermule::desktop::ArchiveMarkAction;
        switch (choice) {
            case mark: setResultMarks(0, total, ArchiveMarkAction::select); break;
            case clear: setResultMarks(0, total, ArchiveMarkAction::clear); break;
            case invert: setResultMarks(0, total, ArchiveMarkAction::invert); break;
        }
    }

    std::size_t gridColumns() const
    {
        RECT area{};
        GetClientRect(grid_, &area);
        return std::max<LONG>(1, (area.right - scaled(12)) / scaled(104));
    }

    int gridStride() const { return comparing_ ? 122 : 92; }

    std::size_t gridRows() const
    {
        RECT area{};
        GetClientRect(grid_, &area);
        return std::max<LONG>(1, (area.bottom - scaled(6)) / scaled(gridStride()));
    }

    RECT gridCard(std::size_t index) const
    {
        const auto columns = gridColumns();
        const int x = scaled(8 + 104 * static_cast<int>(index % columns));
        const int y = scaled(6) + scaled(gridStride()) * static_cast<int>(index / columns);
        return {x, y, x + scaled(96), y + scaled(gridStride()) - scaled(6)};
    }

    bettermule::desktop::ItemVisual itemVisual(const Row& row) const
    {
        bettermule::desktop::ItemVisual visual;
        visual.name = row.name;
        visual.code = row.cells[0];
        visual.artworkKey = visual.code;
        visual.quality = row.quality;
        visual.summary = row.cells[2] + L"  ·  Item level " + row.cells[3];
        const auto* tables = archiveTables(row.itemVersion);
        if (!tables) {
            visual.properties = L"Choose matching v" + std::to_wstring(row.itemVersion) + L" tables under Item data.";
        } else if (row.unreadable) {
            visual.properties = L"Full properties could not be decoded with the selected tables.";
        } else {
            visual = bettermule::desktop::describeItem(
                bettermule::readArchivedItem(row.record, tables, row.itemVersion), *tables);
        }
        if (row.itemVersion == 99) visual.artworkKey += L":v99";
        visual.summary += L"\r\n" + row.cells[4] + L"  ·  Archive #" + row.cells[5];
        visual.summary += L"\r\n";
        visual.summary += std::wstring{bettermule::desktop::profileName(row.profile)} +
            L"  ·  v" + std::to_wstring(row.itemVersion);
        return visual;
    }

    void writeReport()
    {
        if (!browsing() || visible_.empty() || !rangeError_.empty()) return;
        resetGridHover();
        const auto path = bettermule::desktop::chooseReportFile(window_,
            copyLookup_ ? L"Export copies in the archive" :
            reviewingBatch() ? L"Export withdrawal batch" : L"Export filtered results (all pages)",
            copyLookup_ ? L"BetterMule-copies.txt" :
            reviewingBatch() ? L"BetterMule-batch.txt" : L"BetterMule-results.txt");
        if (path.empty()) return;
        const auto count = std::to_wstring(visible_.size()) + (visible_.size() == 1 ? L" item" : L" items");
        bettermule::desktop::writeTextReport(path, [&](const auto& append) {
            append(std::wstring{L"\ufeffBetterMule item report\r\n"} +
                (copyLookup_ ? L"Copies of " + copyLookup_->name :
                 reviewingBatch() ? L"Withdrawal batch" : L"Filtered results (all pages)") +
                L" · " + count + L"\r\n");
            if (!showingSubset()) {
                auto scope = std::wstring{currentBrowseProfile().label};
                if (const auto format = currentBrowseFormat()) scope += L" · v" + std::to_wstring(format);
                append(scope + L"\r\n");
            }
            append(L"\r\n");
            for (const auto index : visible_) append(itemVisual(rows_[index]).detailText() + L"\r\n\r\n");
        });
        const auto status = L"Exported report with " + count + L".";
        SetWindowTextW(status_, status.c_str());
    }

    struct CollectionData {
        std::vector<bettermule::desktop::CollectionItem> items;
        std::vector<const Row*> unidentified;
        std::size_t uniqueCopies = 0, setCopies = 0, stored = 0;
    };

    CollectionData collectionData(const bettermule::desktop::ProfileChoice& scope) const
    {
        CollectionData data;
        // The serialized IDs can shift between versions. Use the table key and base code for the catalog identity.
        using Identity = std::tuple<unsigned, std::string, std::string>;
        std::map<Identity, bettermule::desktop::CollectionItem> entries;
        const auto* catalogTables = archiveTables(105) ? archiveTables(105) : archiveTables(99);
        if (catalogTables) {
            for (const auto quality : {7u, 5u}) {
                for (const auto& item : catalogTables->namedCatalog(quality)) {
                    if (!item.catalogEntry) continue;
                    entries.try_emplace({quality, item.code, item.key}, bettermule::desktop::CollectionItem{
                        wide(item.name), wide(item.set), wide(item.code), quality, true, {}});
                }
            }
        }
        for (const auto& row : rows_) {
            if (!scope.includes(row.profile)) continue;
            ++data.stored;
            if (row.quality != 5 && row.quality != 7) continue;
            (row.quality == 5 ? data.setCopies : data.uniqueCopies)++;
            const auto* tables = archiveTables(row.itemVersion);
            if (!row.namedItemId || !tables) {
                data.unidentified.push_back(&row);
                continue;
            }
            const auto code = utf8(row.cells[0]);
            const auto* named = tables->namedItem(row.quality, *row.namedItemId, code);
            if (!named) {
                data.unidentified.push_back(&row);
                continue;
            }
            auto& item = entries.try_emplace({row.quality, code, named->key}, bettermule::desktop::CollectionItem{
                row.name, wide(named->set), row.cells[0], row.quality, named->catalogEntry, {}}).first->second;
            item.ids.push_back(row.id);
        }
        data.items.reserve(entries.size());
        for (auto& [identity, item] : entries) data.items.push_back(std::move(item));
        std::ranges::stable_sort(data.items, [](const auto& left, const auto& right) {
            if (left.quality != right.quality) return left.quality > right.quality;
            return std::tie(left.set, left.name) < std::tie(right.set, right.name);
        });
        return data;
    }

    void openCollection()
    {
        if (!browsing() || path_.empty()) return;
        resetGridHover();
        using bettermule::desktop::CollectionDialog;
        auto data = collectionData(profileChoices[collectionScope_]);
        const auto selectScope = [&](std::size_t index) {
            data = collectionData(profileChoices[index]);
            collectionScope_ = index;
            return data.unidentified.size();
        };
        CollectionDialog dialog{data.items, data.unidentified.size(), collectionScope_, selectScope, {},
            [&](HWND owner) { writeCollectionReport(data, profileChoices[collectionScope_].label, owner); }, std::nullopt};
        const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(CollectionDialog::resource),
                                            window_, CollectionDialog::procedure, reinterpret_cast<LPARAM>(&dialog));
        if (result == -1) throw std::runtime_error("Could not open the collection view.");
        if (result == CollectionDialog::showCopies && dialog.chosen) {
            const auto& item = data.items.at(*dialog.chosen);
            auto title = item.name;
            if (collectionScope_) title += L" · " + std::wstring{profileChoices[collectionScope_].label};
            const auto returnPage = copyLookup_ ? copyLookup_->returnPage : firstVisible_;
            copyLookup_ = CopyLookup{std::move(title), {item.ids.begin(), item.ids.end()}, returnPage, {}};
            showBrowser(true);
            filter();
            SetFocus(reviewPicks_);
        }
    }

    void writeCollectionReport(const CollectionData& data, std::wstring_view scope, HWND owner)
    {
        const auto output = bettermule::desktop::chooseReportFile(owner,
            L"Export collection summary", L"BetterMule-collection.txt");
        if (output.empty()) return;
        struct Progress {
            std::size_t owned = 0, identified = 0;
            std::vector<std::wstring> missing;
            std::size_t total() const { return owned + missing.size(); }
        };
        Progress uniqueProgress, setProgress;
        std::map<std::wstring, Progress> setPieces;
        for (const auto& item : data.items) {
            auto& progress = item.quality == 7 ? uniqueProgress : setProgress;
            const bool owned = !item.ids.empty();
            if (owned) ++progress.identified;
            if (!item.catalog) continue;
            if (owned) ++progress.owned;
            else progress.missing.push_back(item.name);
            if (item.quality == 5) {
                auto& set = setPieces[item.set.empty() ? L"Unnamed set" : item.set];
                if (owned) ++set.owned;
                else set.missing.push_back(item.name);
            }
        }

        bettermule::desktop::writeTextReport(output, [&](const auto& append) {
            append(L"\ufeffBetterMule collection summary\r\n" + path_.filename().wstring() +
                L"\r\n" + std::wstring{scope} + L" · " + std::to_wstring(data.stored) + L" stored items\r\n\r\n");
            append(L"Unique items · " + std::to_wstring(data.uniqueCopies) + L" copies · " +
                std::to_wstring(uniqueProgress.identified) + L" identified types\r\n");
            append(L"Set items · " + std::to_wstring(data.setCopies) + L" copies · " +
                std::to_wstring(setProgress.identified) + L" identified types\r\n");
            append(L"Unidentified unique or set records · " + std::to_wstring(data.unidentified.size()) + L"\r\n\r\n");
            const auto progressLine = [](const Progress& progress) {
                if (!progress.total()) return std::wstring{L"Catalog unavailable"};
                return std::to_wstring(progress.owned) + L" of " + std::to_wstring(progress.total()) +
                    L" owned · " + std::to_wstring(progress.missing.size()) + L" missing";
            };
            append(L"Catalog progress · Loaded game tables\r\nUnique items · " + progressLine(uniqueProgress) +
                L"\r\nSet pieces · " + progressLine(setProgress) + L"\r\n");
            if (!data.unidentified.empty()) append(L"Unidentified records may affect the missing counts.\r\n");
            for (const auto quality : {7u, 5u}) {
                append(quality == 7 ? L"\r\nUnique items\r\n" : L"\r\nSet items\r\n");
                std::optional<std::wstring> previousSet;
                for (const auto& item : data.items) {
                    if (item.quality != quality || item.ids.empty()) continue;
                    if (quality == 5 && (!previousSet || item.set != *previousSet)) {
                        append(L"\r\n" + (item.set.empty() ? L"Unnamed set" : item.set) + L"\r\n");
                        previousSet = item.set;
                    }
                    append(L"  " + item.name + L" × " + std::to_wstring(item.ids.size()) + L"\r\n    Archive IDs");
                    for (const auto id : item.ids) append(L" #" + std::to_wstring(id));
                    append(L"\r\n");
                }
            }
            if (!uniqueProgress.missing.empty()) {
                append(L"\r\nMissing unique items\r\n");
                for (const auto& item : uniqueProgress.missing) append(L"  " + item + L"\r\n");
            }
            if (!setPieces.empty()) {
                append(L"\r\nSet completion and missing pieces\r\n");
                for (const auto& [setName, progress] : setPieces) {
                    append(L"\r\n" + setName + L" · " + progressLine(progress) + L"\r\n");
                    for (const auto& item : progress.missing) append(L"  " + item + L"\r\n");
                }
            }
            if (!data.unidentified.empty()) {
                append(L"\r\nUnidentified records\r\n");
                for (const auto* row : data.unidentified)
                    append(L"  " + row->cells[2] + L" · " + row->cells[0] + L" · Archive #" + row->cells[5] + L"\r\n");
            }
        });
        SetWindowTextW(status_, L"Exported collection summary.");
    }

    void renderGrid(std::size_t first, std::size_t end)
    {
        for (auto index = first; index < end; ++index) {
            gridItems_.push_back(itemVisual(rows_[visible_[index]]));
        }
        artwork_.cachePage(gridItems_);
        InvalidateRect(grid_, nullptr, FALSE);
    }

    void paintGrid()
    {
        using bettermule::desktop::qualityColors;
        const bettermule::desktop::BufferedPaint paint(grid_);
        const auto dc = paint.dc();
        const auto clip = paint.clip();
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        const auto fill = [&](RECT area, COLORREF color) {
            SetDCBrushColor(dc, color);
            FillRect(dc, &area, brush);
        };
        fill(clip, RGB(18, 24, 33));
        const auto oldFont = SelectObject(dc, font_);
        SetBkMode(dc, TRANSPARENT);
        for (std::size_t index = 0; index < gridItems_.size(); ++index) {
            const auto& item = gridItems_[index];
            const auto card = gridCard(index);
            RECT intersection{};
            if (!IntersectRect(&intersection, &clip, &card)) continue;
            const auto& row = rows_[visible_[firstVisible_ + index]];
            const bool picked = picks_.contains(row.id);
            const auto accent = qualityColors[item.quality];
            fill(card, picked ? RGB(37, 61, 93) : RGB(29, 38, 51));
            SetDCBrushColor(dc, picked ? RGB(139, 195, 255) : RGB(49, 63, 81));
            FrameRect(dc, &card, brush);
            fill({card.left + scaled(4), card.top + scaled(8), card.left + scaled(7), card.bottom - scaled(8)}, accent);
            RECT icon{card.left + scaled(12), card.top + scaled(7), card.right - scaled(8), card.top + scaled(61)};
            if (!artwork_.drawItem(dc, item.artworkKey, icon)) {
                SetTextColor(dc, accent);
                DrawTextW(dc, item.code.c_str(), -1, &icon, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            RECT title{card.left + scaled(10), icon.bottom, card.right - scaled(5), card.top + scaled(84)};
            SetTextColor(dc, accent);
            DrawTextW(dc, item.name.c_str(), -1, &title,
                      DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (comparing_) {
                const auto highest = rows_[visible_.front()].match.value_or(0);
                RECT number{title.left, title.bottom, title.right, card.bottom - scaled(7)};
                SetTextColor(dc, RGB(149, 225, 219));
                DrawTextW(dc, row.cells[1].c_str(), -1, &number, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                if (highest > 0 && row.match && *row.match >= 0 && rows_[visible_.back()].match.value_or(0) >= 0) {
                    RECT bar{number.left, number.bottom, number.right, number.bottom + scaled(3)};
                    fill(bar, RGB(53, 78, 91));
                    const double ratio = static_cast<double>(*row.match) / highest;
                    bar.right = bar.left + static_cast<LONG>((bar.right - bar.left) * ratio);
                    fill(bar, RGB(94, 195, 188));
                }
            }
            if (picked) {
                RECT check{card.right - scaled(22), card.top + scaled(4), card.right - scaled(3), card.top + scaled(24)};
                fill(check, RGB(139, 195, 255));
                SetTextColor(dc, RGB(18, 24, 33));
                DrawTextW(dc, L"✓", -1, &check, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }
        if (gridItems_.empty()) {
            RECT viewport{};
            GetClientRect(grid_, &viewport);
            SetTextColor(dc, RGB(178, 191, 212));
            const auto* message = path_.empty() ? L"Open an archive or import a GoMule collection." :
                                  copyLookup_ ? L"No copies remain in the archive." :
                                  reviewingBatch() ? L"No items in the withdrawal batch." :
                                  rows_.empty() ? L"This archive is empty." : L"No items match these filters.";
            DrawTextW(dc, rangeError_.empty() ? message : rangeError_.c_str(), -1, &viewport,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        SelectObject(dc, oldFont);
    }

    std::optional<std::size_t> gridHit(POINT point) const
    {
        if (point.x < scaled(8) || point.y < scaled(6)) return std::nullopt;
        const auto column = (point.x - scaled(8)) / scaled(104);
        const auto columns = gridColumns();
        if (static_cast<std::size_t>(column) >= columns) return std::nullopt;
        const auto index = ((point.y - scaled(6)) / scaled(gridStride())) * columns + column;
        if (index >= gridItems_.size()) return std::nullopt;
        const auto bounds = gridCard(index);
        return PtInRect(&bounds, point) ? std::optional{index} : std::nullopt;
    }

    void resetGridHover()
    {
        KillTimer(grid_, 1);
        hoveredCard_.reset();
        gridPopup_.hide();
    }

    static LRESULT CALLBACK gridDispatch(HWND grid, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR subclass, DWORD_PTR data)
    {
        auto& self = *reinterpret_cast<ArchiveWindow*>(data);
        try {
            switch (message) {
            case WM_PAINT: self.paintGrid(); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_NCHITTEST: return HTCLIENT;
            case WM_MOUSEMOVE: {
                const auto hit = self.gridHit({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
                if (hit == self.hoveredCard_) return 0;
                self.resetGridHover();
                if (hit && GetForegroundWindow() == self.window_) {
                    TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, grid, 0};
                    TrackMouseEvent(&tracking);
                    self.hoveredCard_ = hit;
                    SetTimer(grid, 1, 90, nullptr);
                }
                return 0;
            }
            case WM_MOUSELEAVE: self.resetGridHover(); return 0;
            case WM_TIMER: {
                KillTimer(grid, 1);
                POINT pointer{};
                if (self.hoveredCard_ && GetForegroundWindow() == self.window_ &&
                    GetCursorPos(&pointer) && WindowFromPoint(pointer) == grid) {
                    self.gridPopup_.show(self.window_, pointer, self.gridItems_[*self.hoveredCard_]);
                }
                return 0;
            }
            case WM_LBUTTONDOWN:
                if (const auto hit = self.gridHit({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
                    const auto id = self.rows_[self.visible_[self.firstVisible_ + *hit]].id;
                    self.setVisibleMark(id, !self.picks_.contains(id));
                    if (self.reviewingBatch()) {
                        self.filter(self.firstVisible_);
                        return 0;
                    }
                    const auto bounds = self.gridCard(*hit);
                    InvalidateRect(grid, &bounds, FALSE);
                    self.updatePicks();
                }
                return 0;
            case WM_NCDESTROY: RemoveWindowSubclass(grid, gridDispatch, subclass); break;
            }
        } catch (const std::exception& error) {
            self.showError(error.what());
            return 0;
        }
        return DefSubclassProc(grid, message, wParam, lParam);
    }

    void updatePicks()
    {
        const auto count = picks_.size();
        const auto text = count == 0 ? L"Withdraw selected" : L"Withdraw " + std::to_wstring(count);
        SetWindowTextW(withdraw_, text.c_str());
        EnableWindow(withdraw_, count != 0);
        EnableWindow(clearPicks_, count != 0);
        EnableWindow(clearProfilePicks_, count != 0 && reviewingBatch());
        EnableWindow(reviewPicks_, count != 0 || showingSubset());
        SetWindowTextW(reviewPicks_, showingSubset() ? L"Back to results" : L"Review batch");
        EnableWindow(pagePicks_, firstVisible_ < pageEnd() && rangeError_.empty());
        SetWindowTextW(pagePicks_, pageIsPicked() ? L"Clear page" : L"Select page");
        if (!showingSubset()) {
            std::wstring summary;
            if (count) {
                summary = L"Marked in results  " + std::to_wstring(matchingPicks_);
                const auto outside = count - matchingPicks_;
                if (outside) summary += L"\r\nOutside results  " + std::to_wstring(outside);
            }
            SetWindowTextW(markStatus_, summary.c_str());
        }
    }

    void setVisibleMark(std::size_t id, bool marked)
    {
        const auto changed = marked ? picks_.insert(id).second : picks_.erase(id);
        if (!showingSubset()) {
            if (marked) matchingPicks_ += changed;
            else matchingPicks_ -= changed;
        }
    }

    std::map<std::wstring_view, std::map<unsigned, std::size_t>> markedProfileCounts() const
    {
        std::map<std::wstring_view, std::map<unsigned, std::size_t>> counts;
        for (const auto id : picks_) {
            const auto row = std::ranges::lower_bound(rows_, id, {}, &Row::id);
            if (row != rows_.end() && row->id == id) ++counts[profileName(row->profile)][row->itemVersion];
        }
        return counts;
    }

    void clearProfileSelection()
    {
        if (!browsing() || !reviewingBatch() || picks_.empty()) return;
        resetGridHover();
        const auto counts = markedProfileCounts();
        if (counts.empty()) return;
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot show profiles for this batch.");
        std::vector<std::pair<std::wstring_view, unsigned>> groups;
        const auto append = [&](std::wstring_view profile, unsigned format, std::size_t count) {
            groups.emplace_back(profile, format);
            auto label = std::wstring{profile};
            if (format) label += L" · v" + std::to_wstring(format);
            else label += L" · All formats";
            label += L" (" + std::to_wstring(count) + L")";
            AppendMenuW(menu, MF_STRING, groups.size(), label.c_str());
        };
        for (const auto& [profile, formats] : counts) {
            if (formats.size() > 1) {
                std::size_t total = 0;
                for (const auto& entry : formats) total += entry.second;
                append(profile, 0, total);
            }
            for (const auto& [format, count] : formats) append(profile, format, count);
        }
        RECT anchor{};
        GetWindowRect(clearProfilePicks_, &anchor);
        const auto choice = TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
                                           anchor.right, anchor.bottom, 0, window_, nullptr);
        DestroyMenu(menu);
        if (choice <= 0 || static_cast<std::size_t>(choice) > groups.size()) return;
        const auto [profile, format] = groups[choice - 1];
        for (const auto index : visible_) {
            const auto& row = rows_[index];
            if (profile == profileName(row.profile) && (!format || row.itemVersion == format)) picks_.erase(row.id);
        }
        filter(firstVisible_);
        if (picks_.empty()) SetFocus(reviewPicks_);
    }

    void changePick(const NMLISTVIEW& change)
    {
        if (renderingPage_ || change.iItem < 0 || !(change.uChanged & LVIF_STATE) ||
            !((change.uOldState ^ change.uNewState) & LVIS_STATEIMAGEMASK)) return;
        const auto index = firstVisible_ + static_cast<std::size_t>(change.iItem);
        if (index >= visible_.size()) return;
        const auto id = rows_[visible_[index]].id;
        setVisibleMark(id, (change.uNewState & LVIS_STATEIMAGEMASK) == INDEXTOSTATEIMAGEMASK(2));
        updatePicks();
        if (reviewingBatch()) PostMessageW(window_, refreshPickReview, 0, 0);
    }

    void toggleReview()
    {
        if (!browsing() || (!reviewingPicks_ && picks_.empty())) return;
        if (!reviewingPicks_) browsePage_ = firstVisible_;
        reviewingPicks_ = !reviewingPicks_;
        showBrowser(true);
        filter(reviewingPicks_ ? 0 : browsePage_);
    }

    void returnFromSubset()
    {
        if (!browsing()) return;
        if (!copyLookup_) {
            toggleReview();
            return;
        }
        const auto page = copyLookup_->returnPage;
        copyLookup_.reset();
        showBrowser(true);
        filter(page);
    }

    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
        case refreshPickReview:
            if (reviewingBatch() && browsing()) filter(firstVisible_);
            return 0;
        case WM_CREATE:
            createControls();
            return 0;
        case WM_SIZE:
            layout();
            return 0;
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            updateFonts();
            const auto& bounds = *reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(window_, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                         bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto& info = *reinterpret_cast<MINMAXINFO*>(lParam);
            info.ptMinTrackSize = {scaled(820), scaled(530)};
            return 0;
        }
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
            case openArchive: if (browsing()) openPath(); return 0;
            case refreshArchive: if (browsing() && !path_.empty()) load(path_); return 0;
            case archiveData: if (browsing()) chooseArchiveData(); return 0;
            case focusSearch: if (browsing() && !showingSubset() && !path_.empty()) SetFocus(search_); return 0;
            case focusArchivePath: SetFocus(pathEntry_); return 0;
            case importPane: if (!importJob_.valid()) showImportPane(!importVisible_); return 0;
            case characterPreview: showStorageMenu(); return 0;
            case startImport: beginImport(false); return 0;
            case previewImport: beginImport(true); return 0;
            case browseImportTables: bettermule::desktop::browseGameFolder(window_, tables_); return 0;
            case browseWithdrawalTables: bettermule::desktop::browseGameFolder(window_, withdrawalTables_); return 0;
            case chooseWithdrawalFile: chooseWithdrawalDestination(); return 0;
            case browseWithdrawalOutput:
                if (withdrawVisible_ && (pendingWithdrawal_ || !picks_.empty()))
                    chooseExportParent(withdrawalOut_, L"BetterMule-withdrawal");
                return 0;
            case browseHistoryOutput:
                if (historyVisible_) chooseExportParent(historyOut_, L"BetterMule-recovery");
                return 0;
            case browseGoldOutput:
                if (goldVisible_) chooseExportParent(goldOut_, L"BetterMule-gold");
                return 0;
            case openGoldCopy:
                if (goldVisible_ && lastGoldExport_) openExportedCopy(*lastGoldExport_);
                return 0;
            case openWithdrawalCopy: openLastWithdrawalCopy(); return 0;
            case continueWithdrawal: continueLastWithdrawal(); return 0;
            case browseRuleTables: bettermule::desktop::browseGameFolder(window_, rulesTables_); return 0;
            case withdrawPane: showWithdrawalPane(!withdrawVisible_); return 0;
            case togglePagePicks: changePagePicks(); return 0;
            case togglePickReview: returnFromSubset(); return 0;
            case compareSubset:
                if (browsing() && HIWORD(wParam) == CBN_SELCHANGE) changeSubsetComparison();
                return 0;
            case exportReport: writeReport(); return 0;
            case exportCollection: openCollection(); return 0;
            case clearProfilePicks: clearProfileSelection(); return 0;
            case clearPicks:
                picks_.clear();
                matchingPicks_ = 0;
                if (reviewingBatch()) filter();
                else if (listView_) showPage(firstVisible_);
                else { InvalidateRect(grid_, nullptr, FALSE); updatePicks(); }
                return 0;
            case withdrawTarget:
                if (HIWORD(wParam) == CBN_SELCHANGE) {
                    clearWithdrawalFeedback();
                    withdrawalProfileScope_.reset();
                    showSharedWithdrawalControls();
                }
                return 0;
            case withdrawTab:
                if (HIWORD(wParam) == CBN_SELCHANGE) {
                    clearWithdrawalFeedback();
                    withdrawalProfileScope_.reset();
                }
                return 0;
            case withdrawTables:
                if (HIWORD(wParam) == EN_CHANGE) {
                    clearWithdrawalFeedback();
                    withdrawalProfileScope_.reset();
                }
                return 0;
            case withdrawFile:
                if (HIWORD(wParam) == EN_CHANGE) {
                    loadedWithdrawalStash_.clear();
                    withdrawalTabs_.clear();
                    SendMessageW(withdrawalTab_, CB_RESETCONTENT, 0, 0);
                    clearWithdrawalFeedback();
                    withdrawalProfileScope_.reset();
                }
                return 0;
            case discoverTabs: readWithdrawalTabs(); return 0;
            case executeWithdrawal: runWithdrawal(); return 0;
            case previewWithdrawal: showWithdrawalPreview(); return 0;
            case useMatchingPicks: useMatchingWithdrawalPicks(); return 0;
            case editRules: openRuleEditor(); return 0;
            case cancelRules:
                if (confirmRuleEditorExit() && rulesVisible_) {
                    closeRuleEditor();
                    load(path_);
                }
                return 0;
            case saveRules: applyRules(); return 0;
            case appendRule: if (rulesVisible_) appendSortingRule(); return 0;
            case moveRuleUp:
            case moveRuleDown:
            case toggleRule:
            case addStarterRules:
                if (rulesVisible_) editSortingRule(LOWORD(wParam));
                return 0;
            case importRuleDraft: if (rulesVisible_) importSortingRuleDraft(); return 0;
            case exportRuleDraft: if (rulesVisible_) exportSortingRuleDraft(); return 0;
            case previewRules: if (rulesVisible_) previewSortingRules(); return 0;
            case editRuleText:
            case editRuleTables:
                if (rulesVisible_ && HIWORD(wParam) == EN_CHANGE) SetWindowTextW(rulesStatus_, L"");
                return 0;
            case openHistory: openItemHistory(); return 0;
            case closeHistory: closeItemHistory(); return 0;
            case historyKind:
                if (historyVisible_ && HIWORD(wParam) == CBN_SELCHANGE) refreshItemHistory();
                return 0;
            case exportHistory: exportHistorySelection(); return 0;
            case openHistoryCopy:
                if (historyVisible_ && lastHistoryExport_) openExportedCopy(*lastHistoryExport_);
                return 0;
            case openGold: openGoldBank(); return 0;
            case closeGold:
                showGoldControls(false);
                goldVisible_ = false;
                showArchivePanel(false, L"");
                load(path_);
                SetFocus(goldButton_);
                return 0;
            case goldFile: if (goldVisible_ && HIWORD(wParam) == EN_CHANGE) clearGoldPreview(); return 0;
            case goldRead: readGoldSave(); return 0;
            case goldTab: if (HIWORD(wParam) == CBN_SELCHANGE) showGoldTab(); return 0;
            case goldDeposit: moveGold(bettermule::GoldDirection::deposit); return 0;
            case goldWithdraw: moveGold(bettermule::GoldDirection::withdraw); return 0;
            case goldRecover: recoverGoldCopy(); return 0;
            case openBackup: openArchiveBackup(); return 0;
            case closeBackup:
                if (!backupVisible_ || backupJob_.valid()) return 0;
                showBackupControls(false);
                backupVisible_ = false;
                showArchivePanel(false, L"");
                load(path_);
                SetFocus(backupButton_);
                return 0;
            case startBackup: beginBackup(); return 0;
            case categoryList:
                if (browsing() && HIWORD(wParam) == LBN_SELCHANGE) {
                    if (shownEmptyCategory_ && *shownEmptyCategory_ != selectedCategory())
                        refreshCategoryCounts(selectedCategory());
                    filter();
                }
                return 0;
            case hideEmptyCategories:
                if (browsing() && !path_.empty()) refreshCategoryCounts(selectedCategory());
                return 0;
            case searchBox: if (browsing() && HIWORD(wParam) == EN_CHANGE) filter(); return 0;
            case archiveQuality: if (browsing() && HIWORD(wParam) == CBN_SELCHANGE) filter(); return 0;
            case browseProfile:
            case browseFormat:
                if (browsing() && !showingSubset() && HIWORD(wParam) == CBN_SELCHANGE) {
                    refreshCategoryCounts(selectedCategory());
                    filter();
                }
                return 0;
            case archiveProperty:
                if (browsing() && HIWORD(wParam) == CBN_SELCHANGE) {
                    clearBounds();
                    filter();
                }
                return 0;
            case propertyMinimum:
            case propertyMaximum:
                if (browsing() && HIWORD(wParam) == EN_CHANGE) filter();
                return 0;
            case clearFilters:
                if (browsing() && !path_.empty()) {
                    resetFilters();
                    refreshCategoryCounts(0);
                    filter();
                }
                return 0;
            case pinRange: if (browsing()) pinProperty(); return 0;
            case showRanges: if (browsing()) manageRanges(); return 0;
            case loadFilter:
            case saveFilter:
            case deleteFilter:
                if (browsing()) manageFilter(LOWORD(wParam));
                return 0;
            case archiveView:
                listView_ = !listView_;
                SetWindowTextW(viewChoice_, listView_ ? L"Grid view" : L"List view");
                showBrowser(true);
                if (!path_.empty()) showPage(firstVisible_);
                return 0;
            case previousPage:
                if (firstVisible_ >= activePageSize()) showPage(firstVisible_ - activePageSize());
                return 0;
            case nextPage:
                if (visible_.size() - firstVisible_ > activePageSize()) showPage(firstVisible_ + activePageSize());
                return 0;
            }
            break;
        case WM_DRAWITEM: {
            const auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (draw && draw->hwndItem == withdrawalGrid_) {
                drawWithdrawalPreview(*draw);
                return TRUE;
            }
            break;
        }
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header->hwndFrom == pagePicks_ && header->code == BCN_DROPDOWN) {
                showResultMarksMenu();
                return 0;
            }
            if (header->hwndFrom == items_ && header->code == LVN_ITEMCHANGED) {
                changePick(*reinterpret_cast<const NMLISTVIEW*>(lParam));
            }
            if (header->hwndFrom == historyList_ && header->code == LVN_ITEMCHANGED) {
                EnableWindow(historyExport_, ListView_GetSelectedCount(historyList_) != 0);
            }
            return 0;
        }
        case WM_DROPFILES:
            if (!browsing()) {
                DragFinish(reinterpret_cast<HDROP>(wParam));
                return 0;
            }
            openDroppedFile(reinterpret_cast<HDROP>(wParam));
            return 0;
        case WM_TIMER:
            if (wParam == importTimer) finishImport();
            if (wParam == backupTimer) finishBackup();
            return 0;
        case bettermule::desktop::archiveChanged:
            if (browsing() && lParam) load(*reinterpret_cast<const fs::path*>(lParam));
            return 0;
        case bettermule::desktop::storageClosed:
            std::erase(storageWindows_, reinterpret_cast<HWND>(lParam));
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) resetGridHover();
            break;
        case WM_CLOSE:
            if (importJob_.valid() || backupJob_.valid() || !confirmRuleEditorExit()) return 0;
            break;
        case WM_DESTROY:
            for (const auto storage : std::exchange(storageWindows_, {})) DestroyWindow(storage);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    HWND window_{}, title_{}, open_{}, refresh_{}, pathLabel_{}, pathEntry_{}, categoryLabel_{}, hideEmptyCategories_{},
         categories_{}, searchLabel_{}, search_{}, items_{}, status_{}, markStatus_{}, previous_{}, next_{}, pagePicks_{};
    HWND grid_{}, viewChoice_{}, qualityFilter_{}, browseProfile_{}, formatFilter_{};
    HWND propertyFilter_{}, minLabel_{}, minValue_{}, maxLabel_{}, maxValue_{}, clearFilters_{};
    HWND pin_{}, pinnedMenu_{}, filterName_{}, filterLoad_{}, filterSave_{}, filterDelete_{};
    std::vector<ArchiveFilter> savedFilters_;
    std::vector<PropertyRange> pinned_;
    std::vector<PropertyChoice> properties_;
    std::wstring rangeError_;
    bool comparing_ = false, percent_ = false, updatingFilters_ = false;
    std::size_t profileItemCount_ = 0, unreadable_ = 0;
    bool listView_ = false;
    std::size_t gridCapacity_ = 1;
    std::optional<std::size_t> hoveredCard_;
    ArchiveData legacyArchiveData_, modernArchiveData_;
    bettermule::desktop::StorageArtwork artwork_;
    bettermule::desktop::ItemPopup gridPopup_;
    std::vector<bettermule::desktop::ItemVisual> gridItems_;
    HWND characterButton_{}, archiveDataButton_{}, importButton_{}, sourceLabel_{}, source_{}, tablesLabel_{}, tables_{},
         profileLabel_{}, profile_{}, previewImport_{}, runImport_{}, importReport_{};
    HWND withdraw_{}, clearPicks_{}, reviewPicks_{}, reviewLabel_{}, reviewProfiles_{}, report_{}, collectionReport_{}, withdrawalBack_{},
         withdrawalFileLabel_{}, withdrawalFile_{}, withdrawalChooseFile_{}, withdrawalOpenCopy_{}, withdrawalContinue_{},
         withdrawalTablesLabel_{}, withdrawalTables_{}, withdrawalOutLabel_{}, withdrawalOut_{}, withdrawalOutBrowse_{},
         withdrawalTargetLabel_{}, withdrawalTarget_{}, withdrawalTab_{}, withdrawalReadTabs_{},
         withdrawalRun_{}, withdrawalReport_{}, withdrawalPreview_{}, withdrawalGrid_{}, withdrawalUseMatching_{};
    HWND clearProfilePicks_{};
    std::optional<bettermule::WithdrawalPreview> withdrawalPlacement_;
    std::optional<WithdrawalFormat> mismatchedWithdrawalProfile_;
    std::optional<WithdrawalFormat> withdrawalProfileScope_;
    bettermule::SaveBuffer previewedDestination_;
    std::vector<std::size_t> previewedPartialIds_;
    HWND rulesButton_{}, rulesCancel_{}, rulesTablesLabel_{}, rulesTables_{}, rulesText_{},
         rulesHelp_{}, rulesSave_{}, rulesStatus_{}, rulesAppend_{}, rulesPreview_{}, ruleUp_{}, ruleDown_{},
         ruleImport_{}, ruleExport_{}, ruleToggle_{}, ruleStarter_{};
    std::array<HWND, 8> ruleLabels_{}, ruleFields_{};
    HWND historyButton_{}, historyBack_{}, historyListLabel_{}, historyList_{}, historyOutLabel_{}, historyOut_{}, historyOutBrowse_{},
         historyExport_{}, historyOpenCopy_{}, historyStatus_{}, historyKindLabel_{}, historyKind_{};
    bool historyVisible_ = false;
    HWND backupButton_{}, backupBack_{}, backupFolderLabel_{}, backupFolder_{}, backupRun_{}, backupStatus_{};
    bool backupVisible_ = false;
    std::future<fs::path> backupJob_;
    struct HistoryBatch {
        std::int64_t id;
        std::size_t sharedTab;
    };
    std::vector<HistoryBatch> historyBatches_;
    std::optional<ExportedCopy> lastHistoryExport_;
    fs::path lastExportParent_;
    HWND goldButton_{}, goldBack_{}, goldFileLabel_{}, goldFile_{}, goldRead_{}, goldTabLabel_{}, goldTab_{},
         goldAmountLabel_{}, goldAmount_{}, goldDeposit_{}, goldWithdraw_{}, goldOutLabel_{}, goldOut_{},
         goldOutBrowse_{}, goldOpenCopy_{},
         goldHistoryLabel_{}, goldHistory_{}, goldRecover_{}, goldBalanceLabel_{}, goldBalance_{}, goldStatus_{};
    bool goldVisible_ = false;
    bettermule::SaveBuffer goldSnapshot_;
    std::vector<GoldTarget> goldTabs_;
    std::vector<bettermule::GoldTransferEntry> goldTransfers_;
    std::optional<ExportedCopy> lastGoldExport_;
    bool rulesVisible_ = false;
    std::string openedRuleText_;
    std::wstring openedRuleDraft_;
    bool importVisible_ = false;
    bool withdrawVisible_ = false;
    bool renderingPage_ = false;
    bool reviewingPicks_ = false;
    std::optional<CopyLookup> copyLookup_;
    std::size_t collectionScope_ = 0;
    std::string batchCompareKey_;
    HWND subsetPropertyLabel_{}, subsetProperty_{};
    std::vector<PropertyChoice> subsetProperties_;
    std::size_t browsePage_ = 0;
    std::set<std::size_t> picks_;
    std::size_t matchingPicks_ = 0;
    std::optional<bettermule::ArchiveBatch> pendingWithdrawal_;
    bettermule::desktop::StorageWithdrawalDestination pendingWithdrawalDestination_;
    std::optional<bettermule::desktop::StorageWithdrawalDestination> lastWithdrawalExport_;
    bettermule::SaveBuffer loadedWithdrawalStash_;
    std::vector<WithdrawalTab> withdrawalTabs_;
    std::future<bettermule::GoMuleImportReport> importJob_;
    bool importPreview_ = false;
    HWND tablesBrowse_{}, withdrawalTablesBrowse_{}, rulesTablesBrowse_{};
    HFONT font_{}, titleFont_{};
    UINT dpi_ = 96;
    fs::path path_;
    std::vector<std::wstring> categoryNames_;
    std::optional<std::size_t> shownEmptyCategory_;
    std::vector<HWND> storageWindows_;
    std::vector<Row> rows_;
    std::vector<std::size_t> visible_;
    std::size_t firstVisible_ = 0;
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&common);
    WNDCLASSW type{};
    type.lpfnWndProc = ArchiveWindow::dispatch;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    type.hbrBackground = GetSysColorBrush(COLOR_3DFACE);
    type.lpszClassName = windowClass;
    if (!RegisterClassW(&type)) return 1;

    ArchiveWindow archive;
    const auto window = CreateWindowExW(WS_EX_CONTROLPARENT, windowClass, L"BetterMule",
                                        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                                        MulDiv(1040, GetDpiForSystem(), 96), MulDiv(690, GetDpiForSystem(), 96),
                                        nullptr, nullptr, instance, &archive);
    if (!window) return 1;
    ShowWindow(window, show);
    int arguments = 0;
    if (auto* values = CommandLineToArgvW(GetCommandLineW(), &arguments)) {
        if (arguments == 2) {
            try {
                archive.openFile(values[1]);
            } catch (const std::exception& error) {
                archive.showError(error.what());
            }
        }
        LocalFree(values);
    }
    ACCEL keys[]{
        {FVIRTKEY | FCONTROL, 'O', focusArchivePath},
        {FVIRTKEY | FCONTROL, 'F', focusSearch},
        {FVIRTKEY, VK_F5, refreshArchive},
    };
    const auto accelerators = CreateAcceleratorTableW(keys, static_cast<int>(std::size(keys)));
    MSG message{};
    BOOL result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        const auto root = GetAncestor(message.hwnd, GA_ROOT);
        if (root == window && TranslateAcceleratorW(window, accelerators, &message)) {
            continue;
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN &&
            GetDlgCtrlID(message.hwnd) == archivePath) {
            SendMessageW(window, WM_COMMAND, openArchive, 0);
            continue;
        }
        if (message.message != WM_KEYDOWN || message.wParam != VK_TAB ||
            !IsDialogMessageW(root, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (accelerators) DestroyAcceleratorTable(accelerators);
    return result < 0 ? 1 : static_cast<int>(message.wParam);
}
