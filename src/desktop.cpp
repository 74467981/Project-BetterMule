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
#include "desktop_ui.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cwctype>
#include <future>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace {

namespace fs = std::filesystem;

enum Control { openArchive = 101, refreshArchive, categoryList, searchBox, itemList,
               focusSearch, archivePath, focusArchivePath, previousPage, nextPage, importPane, startImport,
               importSource, importTables, importProfile, importResults, characterPreview };
constexpr UINT_PTR importTimer = 1;

constexpr wchar_t windowClass[] = L"BetterMuleArchiveWindow";
constexpr std::array columnNames{L"Code", L"Quality", L"Level", L"Category", L"Item ID", L"Batch"};
constexpr std::array qualityNames{L"Unknown", L"Low", L"Normal", L"Superior", L"Magic",
                                  L"Set", L"Rare", L"Unique", L"Crafted", L"Tempered"};
constexpr std::size_t pageSize = 100;

using bettermule::desktop::readPath;
using bettermule::desktop::readText;
using bettermule::desktop::wide;

struct Row {
    std::array<std::wstring, columnNames.size()> cells;
    std::size_t category;
};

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
        SetWindowTextW(importVisible_ ? importReport_ : status_, wide(message).c_str());
    }

    void load(const fs::path& path)
    {
        const auto contents = bettermule::readArchiveContents(path);
        std::unordered_map<std::string_view, std::size_t> categoryIndices;
        std::vector<std::wstring> categories;
        std::vector<std::wstring> labels;
        categories.reserve(contents.categories.size() + 1);
        labels.reserve(contents.categories.size() + 1);
        categories.push_back(L"");
        labels.push_back(L"All items  (" + std::to_wstring(contents.items.size()) + L")");
        for (const auto& category : contents.categories) {
            categoryIndices.emplace(category.name, categories.size());
            categories.push_back(wide(category.name));
            labels.push_back(categories.back() + L"  (" + std::to_wstring(category.count) + L")");
        }
        std::vector<Row> rows;
        rows.reserve(contents.items.size());
        for (const auto& item : contents.items) {
            const auto quality = item.quality < qualityNames.size() ? qualityNames[item.quality] : qualityNames[0];
            const auto category = categoryIndices.at(item.category);
            rows.push_back({{wide(item.code), quality, std::to_wstring(item.level), categories[category],
                             std::to_wstring(item.id), std::to_wstring(item.batch)}, category});
        }

        const bool sameArchive = path_ == path;
        const auto current = SendMessageW(categories_, LB_GETCURSEL, 0, 0);
        auto selected = categories.begin();
        if (sameArchive && current != LB_ERR) {
            selected = std::ranges::find(categories, categoryNames_[static_cast<std::size_t>(current)]);
        }
        const auto selection = selected == categories.end() ? 0 : selected - categories.begin();
        path_ = path;
        rows_ = std::move(rows);
        categoryNames_ = std::move(categories);
        SendMessageW(categories_, LB_RESETCONTENT, 0, 0);
        for (const auto& label : labels) {
            SendMessageW(categories_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(categories_, LB_SETCURSEL, static_cast<WPARAM>(selection), 0);
        EnableWindow(refresh_, TRUE);
        EnableWindow(categories_, TRUE);
        EnableWindow(search_, TRUE);
        SetWindowTextW(pathEntry_, path_.c_str());
        if (!sameArchive) {
            SetWindowTextW(search_, L"");
        }
        if (!importVisible_) filter();
    }

private:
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
        dpi_ = GetDpiForWindow(window_);
        title_ = makeControl(0, L"STATIC", L"Archive", SS_LEFT);
        open_ = makeControl(0, L"BUTTON", L"&Open archive", WS_TABSTOP | BS_PUSHBUTTON, openArchive);
        refresh_ = makeControl(0, L"BUTTON", L"&Refresh", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, refreshArchive);
        importButton_ = makeControl(0, L"BUTTON", L"Import GoMule", WS_TABSTOP | BS_PUSHBUTTON, importPane);
        characterButton_ = makeControl(0, L"BUTTON", L"Storage preview", WS_TABSTOP | BS_PUSHBUTTON, characterPreview);
        pathLabel_ = makeControl(0, L"STATIC", L"Archive file", SS_LEFT);
        pathEntry_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, archivePath);
        SendMessageW(pathEntry_, EM_SETLIMITTEXT, 32767, 0);
        categoryLabel_ = makeControl(0, L"STATIC", L"Categories", SS_LEFT);
        categories_ = makeControl(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | WS_DISABLED |
                                  LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, categoryList);
        searchLabel_ = makeControl(0, L"STATIC", L"Search code or ID", SS_LEFT);
        search_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | WS_DISABLED | ES_AUTOHSCROLL, searchBox);
        status_ = makeControl(0, L"STATIC", L"Enter an archive path or drop an archive file here.",
                              SS_LEFT | SS_NOPREFIX);
        items_ = makeControl(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT |
                             LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, itemList);
        previous_ = makeControl(0, L"BUTTON", L"Previous", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, previousPage);
        next_ = makeControl(0, L"BUTTON", L"Next", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, nextPage);
        sourceLabel_ = makeControl(0, L"STATIC", L"GoMule file or folder", SS_LEFT);
        source_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, importSource);
        tablesLabel_ = makeControl(0, L"STATIC", L"Game tables folder", SS_LEFT);
        tables_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, importTables);
        profileLabel_ = makeControl(0, L"STATIC", L"Collection profile", SS_LEFT);
        profile_ = makeControl(0, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, importProfile);
        for (const auto* label : {L"Select a profile", L"Warlock · Softcore", L"Warlock · Hardcore",
                                  L"Expansion · Softcore", L"Expansion · Hardcore"}) {
            SendMessageW(profile_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        SendMessageW(profile_, CB_SETCURSEL, 0, 0);
        runImport_ = makeControl(0, L"BUTTON", L"Import items", WS_TABSTOP | BS_PUSHBUTTON, startImport);
        importReport_ = makeControl(WS_EX_CLIENTEDGE, L"EDIT", L"Enter an archive path, a GoMule source, and the matching D2R tables.",
                                    WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                    importResults);
        showImportPane(false);
        ListView_SetExtendedListViewStyle(items_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        for (std::size_t index = 0; index < columnNames.size(); ++index) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT;
            column.pszText = const_cast<wchar_t*>(columnNames[index]);
            ListView_InsertColumn(items_, static_cast<int>(index), &column);
        }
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
        for (const auto control : {open_, refresh_, importButton_, characterButton_, pathLabel_, pathEntry_, categoryLabel_, categories_,
                                    searchLabel_, search_, items_, status_, previous_, next_, sourceLabel_, source_,
                                    tablesLabel_, tables_, profileLabel_, profile_, runImport_, importReport_}) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(nextFont), TRUE);
        }
        SendMessageW(title_, WM_SETFONT, reinterpret_cast<WPARAM>(nextTitle), TRUE);
        if (font_) DeleteObject(font_);
        if (titleFont_) DeleteObject(titleFont_);
        font_ = nextFont;
        titleFont_ = nextTitle;
    }

    int scaled(int pixels) const { return MulDiv(pixels, static_cast<int>(dpi_), 96); }

    void layout()
    {
        if (!items_) return;
        RECT area{};
        GetClientRect(window_, &area);
        const int right = area.right - scaled(22);
        const int tableLeft = scaled(248);
        const int tableTop = scaled(147);
        const int tableBottom = std::max(tableTop, static_cast<int>(area.bottom) - scaled(51));
        const auto place = [this](HWND control, int x, int y, int width, int height) {
            MoveWindow(control, scaled(x), scaled(y), std::max(0, width), std::max(0, height), TRUE);
        };
        place(title_, 22, 14, scaled(220), scaled(42));
        MoveWindow(characterButton_, right - scaled(558), scaled(19), scaled(150), scaled(34), TRUE);
        MoveWindow(importButton_, right - scaled(398), scaled(19), scaled(148), scaled(34), TRUE);
        MoveWindow(open_, right - scaled(241), scaled(19), scaled(146), scaled(34), TRUE);
        MoveWindow(refresh_, right - scaled(86), scaled(19), scaled(86), scaled(34), TRUE);
        place(pathLabel_, 22, 70, scaled(92), scaled(25));
        place(pathEntry_, 122, 62, right - scaled(122), scaled(31));
        place(sourceLabel_, 22, 116, scaled(168), scaled(25));
        place(source_, 193, 108, right - scaled(193), scaled(31));
        place(tablesLabel_, 22, 158, scaled(168), scaled(25));
        place(tables_, 193, 150, right - scaled(193), scaled(31));
        place(profileLabel_, 22, 200, scaled(168), scaled(25));
        place(profile_, 193, 192, scaled(243), scaled(156));
        MoveWindow(runImport_, right - scaled(146), scaled(190), scaled(146), scaled(34), TRUE);
        place(importReport_, 22, 238, right - scaled(22), static_cast<int>(area.bottom) - scaled(261));
        place(categoryLabel_, 22, 117, scaled(205), scaled(24));
        place(categories_, 22, 147, scaled(206), tableBottom - tableTop);
        place(searchLabel_, 248, 116, scaled(129), scaled(25));
        place(search_, 382, 107, right - scaled(382), scaled(31));
        MoveWindow(items_, tableLeft, tableTop, std::max(0, right - tableLeft), tableBottom - tableTop, TRUE);
        MoveWindow(status_, tableLeft, tableBottom + scaled(13), std::max(0, right - tableLeft - scaled(170)),
                   scaled(24), TRUE);
        MoveWindow(previous_, right - scaled(168), tableBottom + scaled(10), scaled(84), scaled(30), TRUE);
        MoveWindow(next_, right - scaled(75), tableBottom + scaled(10), scaled(75), scaled(30), TRUE);

        const std::array widths{scaled(88), scaled(100), scaled(66),
                                std::max(scaled(140), right - tableLeft - scaled(430)),
                                scaled(88), scaled(65)};
        for (std::size_t index = 0; index < widths.size(); ++index) {
            ListView_SetColumnWidth(items_, static_cast<int>(index), widths[index]);
        }
    }

    void openPath()
    {
        const auto path = readPath(pathEntry_);
        if (path.empty()) {
            SetFocus(pathEntry_);
            throw std::runtime_error("Enter the path to a BetterMule archive.");
        }
        load(path);
    }

    void showImportPane(bool visible)
    {
        importVisible_ = visible;
        SetWindowTextW(importButton_, visible ? L"Back to archive" : L"Import GoMule");
        for (const auto control : {open_, refresh_, characterButton_, categoryLabel_, categories_, searchLabel_, search_,
                                    items_, status_, previous_, next_}) {
            ShowWindow(control, visible ? SW_HIDE : SW_SHOW);
        }
        for (const auto control : {sourceLabel_, source_, tablesLabel_, tables_, profileLabel_, profile_,
                                    runImport_, importReport_}) {
            ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        }
        if (!visible) filter();
    }

    void beginImport()
    {
        if (importJob_.valid()) return;
        const auto destination = readPath(pathEntry_);
        const auto source = readPath(source_);
        const auto directory = readPath(tables_);
        const auto index = SendMessageW(profile_, CB_GETCURSEL, 0, 0);
        if (destination.empty() || source.empty() || directory.empty() || index < 1 || index > 4) {
            throw std::runtime_error("Enter all three paths and select the collection profile.");
        }
        if (!bettermule::desktop::isArchivePath(destination)) {
            throw std::runtime_error("Use an archive filename ending in .sqlite3, .sqlite, or .db.");
        }
        const bettermule::CharacterProfile profile{index <= 2 ? 3u : 2u, index % 2 == 0};
        if (!SetTimer(window_, importTimer, 100, nullptr)) {
            throw std::runtime_error("Cannot start the import worker.");
        }
        try {
            importJob_ = std::async(std::launch::async, bettermule::importGoMuleCollection,
                                    destination, source, profile, directory);
        } catch (...) {
            KillTimer(window_, importTimer);
            throw;
        }
        for (const auto control : {importButton_, runImport_, pathEntry_, source_, tables_, profile_}) {
            EnableWindow(control, FALSE);
        }
        SetWindowTextW(importReport_, L"Importing GoMule items…");
    }

    void finishImport()
    {
        if (!importJob_.valid() || importJob_.wait_for(std::chrono::seconds{0}) != std::future_status::ready) {
            return;
        }
        KillTimer(window_, importTimer);
        for (const auto control : {importButton_, runImport_, pathEntry_, source_, tables_, profile_}) {
            EnableWindow(control, TRUE);
        }
        const auto report = importJob_.get();
        std::wstring details = L"Imported " + std::to_wstring(report.imported) + L" items from " +
            std::to_wstring(report.files.size()) + L" files\r\n" + std::to_wstring(report.repeated) +
            L" already imported · " + std::to_wstring(report.empty) + L" empty · " +
            std::to_wstring(report.failed) + L" failed\r\n\r\n";
        for (const auto& file : report.files) {
            details += file.source.filename().wstring() + L"   ";
            if (!file.error.empty()) details += wide(file.error);
            else if (file.batch.repeated) details += L"Already imported";
            else if (file.batch.count == 0) details += L"Empty";
            else details += std::to_wstring(file.batch.count) + L" items imported";
            details += L"\r\n";
        }
        if (report.imported || report.repeated) {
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
            throw std::runtime_error("Drop one BetterMule archive file at a time.");
        }
        filename.resize(copied);
        load(fs::path{filename});
    }

    void filter()
    {
        if (path_.empty()) return;
        auto query = readText(search_);
        const auto first = query.find_first_not_of(L" \t");
        query = first == std::wstring::npos ? L"" : query.substr(first, query.find_last_not_of(L" \t") - first + 1);
        std::ranges::transform(query, query.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
        const auto selection = SendMessageW(categories_, LB_GETCURSEL, 0, 0);
        visible_.clear();
        for (std::size_t index = 0; index < rows_.size(); ++index) {
            const auto& row = rows_[index];
            const bool inCategory = selection <= 0 || static_cast<std::size_t>(selection) == row.category;
            if (inCategory && (row.cells[0].find(query) != std::wstring::npos || row.cells[4] == query)) {
                visible_.push_back(index);
            }
        }
        showPage(0);
    }

    void showPage(std::size_t first)
    {
        firstVisible_ = first;
        const auto end = first + std::min(pageSize, visible_.size() - first);
        SendMessageW(items_, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(items_);
        for (auto index = first; index < end; ++index) {
            const auto& cells = rows_[visible_[index]].cells;
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = static_cast<int>(index - first);
            item.pszText = const_cast<wchar_t*>(cells[0].c_str());
            const int row = ListView_InsertItem(items_, &item);
            if (row >= 0) {
                for (std::size_t column = 1; column < cells.size(); ++column) {
                    ListView_SetItemText(items_, row, static_cast<int>(column), const_cast<wchar_t*>(cells[column].c_str()));
                }
            }
        }
        SendMessageW(items_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(items_, nullptr, TRUE);
        EnableWindow(previous_, first > 0);
        EnableWindow(next_, end < visible_.size());
        const auto status = visible_.size() > pageSize
            ? L"Items " + std::to_wstring(first + 1) + L"–" + std::to_wstring(end) +
              L" of " + std::to_wstring(visible_.size()) + L" matching"
            : std::to_wstring(visible_.size()) + L" of " + std::to_wstring(rows_.size()) + L" items";
        SetWindowTextW(status_, status.c_str());
    }

    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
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
            info.ptMinTrackSize = {scaled(820), scaled(490)};
            return 0;
        }
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
            case openArchive: if (!importVisible_) openPath(); return 0;
            case refreshArchive: if (!importVisible_ && !path_.empty()) load(path_); return 0;
            case focusSearch: if (!importVisible_ && !path_.empty()) SetFocus(search_); return 0;
            case focusArchivePath: SetFocus(pathEntry_); return 0;
            case importPane: if (!importJob_.valid()) showImportPane(!importVisible_); return 0;
            case characterPreview:
                if (IsWindow(characterWindow_)) {
                    ShowWindow(characterWindow_, SW_RESTORE);
                    SetForegroundWindow(characterWindow_);
                } else {
                    characterWindow_ = bettermule::desktop::showStorageView(window_, readPath(tables_),
                                                                            readPath(pathEntry_));
                }
                return 0;
            case startImport: beginImport(); return 0;
            case categoryList: if (HIWORD(wParam) == LBN_SELCHANGE) filter(); return 0;
            case searchBox: if (!importVisible_ && HIWORD(wParam) == EN_CHANGE) filter(); return 0;
            case previousPage: if (firstVisible_ >= pageSize) showPage(firstVisible_ - pageSize); return 0;
            case nextPage: if (visible_.size() - firstVisible_ > pageSize) showPage(firstVisible_ + pageSize); return 0;
            }
            break;
        case WM_DROPFILES:
            if (importVisible_) {
                DragFinish(reinterpret_cast<HDROP>(wParam));
                return 0;
            }
            openDroppedFile(reinterpret_cast<HDROP>(wParam));
            return 0;
        case WM_TIMER:
            if (wParam == importTimer) finishImport();
            return 0;
        case bettermule::desktop::archiveChanged:
            if (!importVisible_ && lParam) load(*reinterpret_cast<const fs::path*>(lParam));
            return 0;
        case WM_CLOSE:
            if (importJob_.valid()) return 0;
            break;
        case WM_DESTROY:
            if (IsWindow(characterWindow_)) DestroyWindow(characterWindow_);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    HWND window_{}, title_{}, open_{}, refresh_{}, pathLabel_{}, pathEntry_{}, categoryLabel_{},
         categories_{}, searchLabel_{}, search_{}, items_{}, status_{}, previous_{}, next_{};
    HWND characterWindow_{}, characterButton_{}, importButton_{}, sourceLabel_{}, source_{}, tablesLabel_{}, tables_{},
         profileLabel_{}, profile_{}, runImport_{}, importReport_{};
    bool importVisible_ = false;
    std::future<bettermule::GoMuleImportReport> importJob_;
    HFONT font_{}, titleFont_{};
    UINT dpi_ = 96;
    fs::path path_;
    std::vector<std::wstring> categoryNames_;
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
                archive.load(values[1]);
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
