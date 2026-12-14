// SPDX-License-Identifier: GPL-3.0-or-later

#define NOMINMAX
#include "desktop_ui.hpp"
#include "archive.hpp"
#include "desktop_game_data.hpp"
#include "save_format.hpp"
#include "storage_artwork.hpp"
#include "item_view.hpp"
#include "move_dialog.hpp"
#include "storage_interaction.hpp"
#include "text_report.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>
#include <utility>

namespace bettermule::desktop {
namespace {

namespace fs = std::filesystem;
constexpr wchar_t windowClass[] = L"BetterMuleCharacterView";
constexpr int loadCharacter = 201;
constexpr int stashTabChoice = 204;
constexpr int stackCategoryChoice = 206;
constexpr int depositItems = 207;
constexpr int stackQuantity = 210;
constexpr int loadArtwork = 212;
constexpr int characterViewChoice = 213;
constexpr int weaponSetChoice = 214;
constexpr int corpseChoice = 216;
constexpr int browseSave = 217;
constexpr int clearMarks = 218;
constexpr int moveItems = 219;
constexpr int previousStacks = 220, nextStacks = 221, fullStack = 222;
constexpr int browseTables = 223;
constexpr int bulkSelect = 224;
constexpr int exportStorageReport = 225;
constexpr int browseStorageOutput = 226;
constexpr UINT_PTR hoverTimer = 1;
constexpr std::array widths{10, 10, 3};
constexpr std::array heights{4, 10, 4};
constexpr std::array<COLORREF, 10> qualityFill{
    RGB(230, 233, 239), RGB(230, 233, 239), RGB(218, 227, 238), RGB(218, 227, 238),
    RGB(205, 222, 251), RGB(204, 235, 217), RGB(248, 234, 176), RGB(241, 220, 184),
    RGB(252, 216, 193), RGB(228, 218, 243)
};

struct Tile : ItemVisual {
    unsigned grid, x, y, width, height;
    std::size_t sourceIndex;
    bool depositable;
    bool marked = false;
};

struct CharacterSnapshot {
    fs::path source;
    fs::path tableDirectory;
    SaveBuffer bytes;
    GameTables tables;
    unsigned version;
};

struct PendingDeposit {
    fs::path archive;
    std::int64_t batch;
    std::size_t count;
};

struct SharedPreview {
    fs::path source;
    fs::path tableDirectory;
    SaveBuffer bytes;
    std::vector<StashTab> tabs;
    GameTables tables;
};

enum class View { character, equipment, mercenary, corpses, sharedGrid, stacks, note };

constexpr std::array equipmentNames{L"", L"Head", L"Amulet", L"Armor", L"Right hand", L"Left hand",
                                    L"Right ring", L"Left ring", L"Belt", L"Boots", L"Gloves",
                                    L"Right hand", L"Left hand"};

struct EquipmentSection {
    std::vector<std::pair<std::wstring, Tile>> rows;
    std::wstring partial;
};

void requireComplete(const ItemList& records)
{
    if (!records.stoppedAt.empty()) {
        throw std::runtime_error("Cannot display an incomplete item list (" + std::string{records.stoppedAt} + ")");
    }
}

Tile makeTile(const ItemRecord& item, const GameTables& tables, std::size_t sourceIndex,
              unsigned grid, unsigned x, unsigned y, ItemSize size, bool depositable = false)
{
    auto visual = describeItem(item, tables);
    visual.summary += L"  ·  " + std::to_wstring(size.width) + L" × " + std::to_wstring(size.height);
    return {std::move(visual), grid, x, y, size.width, size.height, sourceIndex, depositable};
}

EquipmentSection makeEquipmentSection(const ItemList& records, const GameTables& tables)
{
    EquipmentSection result;
    if (!records.stoppedAt.empty()) {
        result.partial = L"Decoded " + std::to_wstring(records.items.size()) + L" of " +
            std::to_wstring(records.declaredCount) + L" items (" + wide(records.stoppedAt) + L").";
    }
    for (std::size_t index = 0; index < records.items.size(); ++index) {
        const auto& item = records.items[index];
        std::wstring location = L"Item " + std::to_wstring(index + 1);
        if (item.mode == 1 && item.bodySlot != 0 && item.bodySlot < equipmentNames.size()) {
            location = equipmentNames[item.bodySlot];
            if (item.bodySlot >= 11) location += L" (II)";
        } else if (item.mode == 2) {
            location = L"Belt slot " + std::to_wstring(item.x + 1);
        }
        const auto layout = tables.item(item.code);
        const auto size = layout ? layout->size : ItemSize{1, 1};
        result.rows.emplace_back(std::move(location), makeTile(item, tables, index + 1, 0, 0, 0, size));
    }
    return result;
}

std::vector<Tile> makeTiles(const ItemList& records, const GameTables& tables, bool shared = false)
{
    requireComplete(records);
    std::vector<Tile> result;
    std::array<std::array<bool, 100>, heights.size()> occupied{};
    for (std::size_t index = 0; index < records.items.size(); ++index) {
        const auto& item = records.items[index];
        if (item.mode != 0 || (item.page != 1 && item.page != 4 && item.page != 5) || (shared && item.page != 5)) {
            if (shared) throw std::runtime_error("Unexpected position in a normal shared tab: " + item.code);
            continue;
        }
        const unsigned grid = shared || item.page == 1 ? 0u : item.page == 5 ? 1u : 2u;
        const auto rowCount = static_cast<unsigned>(shared ? 10 : heights[grid]);
        const auto columnCount = static_cast<unsigned>(widths[grid]);
        const auto layout = tables.item(item.code);
        const auto size = layout ? layout->size : ItemSize{};
        if (size.width == 0 || size.height == 0 || item.x + size.width > columnCount ||
            item.y + size.height > rowCount) {
            throw std::runtime_error("Item outside its storage grid: " + item.code);
        }
        for (auto y = item.y; y < item.y + size.height; ++y) {
            for (auto x = item.x; x < item.x + size.width; ++x) {
                auto& used = occupied[grid][y * 10 + x];
                if (used) throw std::runtime_error("Overlapping items in the storage grid");
                used = true;
            }
        }
        const bool depositable = layout && !layout->questItem && layout->kind != ItemKind::gold &&
                                 item.code != "ear" && canPlaceArchiveItem(item);
        result.push_back(makeTile(item, tables, index + 1, grid, item.x, item.y, size, depositable));
    }
    return result;
}

class CharacterView {
    inline static std::vector<CharacterView*> openViews_;
public:
    CharacterView(HWND archiveWindow, fs::path tables, fs::path archive)
        : archiveWindow_(archiveWindow), initialTables_(std::move(tables)), initialArchive_(std::move(archive)) {}

    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<CharacterView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<CharacterView*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            self->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, message, wParam, lParam);
        if (message == WM_NCDESTROY) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            if (self->owned_) {
                std::erase(openViews_, self);
                SendMessageW(self->archiveWindow_, storageClosed, 0, reinterpret_cast<LPARAM>(window));
                delete self;
            }
            return DefWindowProcW(window, message, wParam, lParam);
        }
        try {
            return self->handle(message, wParam, lParam);
        } catch (const std::exception& error) {
            if (message == WM_CREATE) return -1;
            SetWindowTextW(self->details_, wide(error.what()).c_str());
            return 0;
        }
    }

    static HWND open(HWND owner, const fs::path& tables, const fs::path& archive)
    {
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW type{};
        type.lpfnWndProc = dispatch;
        type.hInstance = instance;
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        type.hbrBackground = GetSysColorBrush(COLOR_3DFACE);
        type.lpszClassName = windowClass;
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            throw std::runtime_error("Cannot register the character view");
        }
        auto view = std::make_unique<CharacterView>(owner, tables, archive);
        const auto dpi = GetDpiForWindow(owner);
        const auto window = CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_APPWINDOW, windowClass, L"BetterMule · Storage",
                                            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                            CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(940, dpi, 96), MulDiv(740, dpi, 96),
                                            nullptr, nullptr, instance, view.get());
        if (!window) throw std::runtime_error("Cannot open the character view");
        openViews_.push_back(view.get());
        view.release()->owned_ = true;
        ShowWindow(window, SW_SHOWNORMAL);
        return window;
    }

    ~CharacterView() { if (font_) DeleteObject(font_); }

private:
    int scale(int value) const { return MulDiv(value, GetDpiForWindow(window_), 96); }

    HWND control(const wchar_t* type, const wchar_t* text, DWORD style, int id = 0, DWORD extended = 0)
    {
        const auto child = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
                                          window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                          GetModuleHandleW(nullptr), nullptr);
        if (!child) throw std::runtime_error("Cannot create character view controls");
        return child;
    }

    void create()
    {
        fileLabel_ = control(L"STATIC", L"Save file", SS_LEFT);
        file_ = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 202, WS_EX_CLIENTEDGE);
        browse_ = control(L"BUTTON", L"Browse…", WS_TABSTOP | BS_PUSHBUTTON, browseSave);
        tablesLabel_ = control(L"STATIC", L"D2R location", SS_LEFT);
        tables_ = control(L"EDIT", initialTables_.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 203, WS_EX_CLIENTEDGE);
        tablesBrowse_ = control(L"BUTTON", L"Browse…", WS_TABSTOP | BS_PUSHBUTTON, browseTables);
        SendMessageW(tables_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Automatic · or select the folder containing D2R.exe"));
        load_ = control(L"BUTTON", L"Load preview", WS_TABSTOP | BS_PUSHBUTTON, loadCharacter);
        artworkLabel_ = control(L"STATIC", L"Artwork folder", SS_LEFT);
        artworkPath_ = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 211, WS_EX_CLIENTEDGE);
        SendMessageW(artworkPath_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Automatic · D2R artwork"));
        artworkApply_ = control(L"BUTTON", L"Apply artwork", WS_TABSTOP | BS_PUSHBUTTON, loadArtwork);
        report_ = control(L"BUTTON", L"Export report…", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, exportStorageReport);
        characterPageLabel_ = control(L"STATIC", L"Character view", SS_LEFT);
        characterPage_ = control(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, characterViewChoice);
        SendMessageW(characterPage_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Storage"));
        SendMessageW(characterPage_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Equipment and belt"));
        SendMessageW(characterPage_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Mercenary"));
        SendMessageW(characterPage_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Corpses"));
        SendMessageW(characterPage_, CB_SETCURSEL, 0, 0);
        weaponSetLabel_ = control(L"STATIC", L"Weapon set", SS_LEFT);
        weaponSet_ = control(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, weaponSetChoice);
        SendMessageW(weaponSet_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Set I"));
        SendMessageW(weaponSet_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Set II"));
        SendMessageW(weaponSet_, CB_SETCURSEL, 0, 0);
        corpseLabel_ = control(L"STATIC", L"Body", SS_LEFT);
        corpse_ = control(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, corpseChoice);
        equipment_ = control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                              LVS_NOSORTHEADER, 215, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(equipment_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        SetWindowSubclass(equipment_, equipmentHover, 1, reinterpret_cast<DWORD_PTR>(this));
        for (const auto* name : {L"Equipped slot", L"Item"}) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT;
            column.pszText = const_cast<wchar_t*>(name);
            ListView_InsertColumn(equipment_, Header_GetItemCount(ListView_GetHeader(equipment_)), &column);
        }
        tabLabel_ = control(L"STATIC", L"Shared stash tab", SS_LEFT);
        tabChoice_ = control(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, stashTabChoice);
        stackCategory_ = control(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, stackCategoryChoice);
        for (const auto* label : {L"All stacked items", L"Runes", L"Gems", L"Materials and consumables"}) {
            SendMessageW(stackCategory_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        SendMessageW(stackCategory_, CB_SETCURSEL, 0, 0);
        stackBack_ = control(L"BUTTON", L"‹", WS_TABSTOP | BS_PUSHBUTTON, previousStacks);
        stackNext_ = control(L"BUTTON", L"›", WS_TABSTOP | BS_PUSHBUTTON, nextStacks);
        stackPageLabel_ = control(L"STATIC", L"", SS_CENTER | SS_CENTERIMAGE);
        stackAll_ = control(L"BUTTON", L"All", WS_TABSTOP | BS_PUSHBUTTON, fullStack);
        detailsLabel_ = control(L"STATIC", L"Item details", SS_LEFT);
        details_ = control(L"EDIT", L"Open an offline v99 or v105 character (.d2s) or shared stash (.d2i).",
                           WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL);
        archiveLabel_ = control(L"STATIC", L"Archive file", SS_LEFT);
        archive_ = control(L"EDIT", initialArchive_.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 208, WS_EX_CLIENTEDGE);
        outputLabel_ = control(L"STATIC", L"New export folder", SS_LEFT);
        output_ = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 209, WS_EX_CLIENTEDGE);
        outputBrowse_ = control(L"BUTTON", L"Choose parent…", WS_TABSTOP | BS_PUSHBUTTON, browseStorageOutput);
        deposit_ = control(L"BUTTON", L"Deposit selected", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, depositItems);
        move_ = control(L"BUTTON", L"Move to...", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, moveItems);
        bulk_ = control(L"BUTTON", L"Select…", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, bulkSelect);
        clearMarks_ = control(L"BUTTON", L"Clear selection", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, clearMarks);
        quantityLabel_ = control(L"STATIC", L"Quantity", SS_LEFT);
        quantity_ = control(L"EDIT", L"1", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, stackQuantity, WS_EX_CLIENTEDGE);
        SendMessageW(quantity_, EM_SETLIMITTEXT, 3, 0);
        DragAcceptFiles(window_, TRUE);
        updateFont();
    }

    void updateFont()
    {
        const auto font = CreateFontW(-scale(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
        for (const auto child : {fileLabel_, file_, browse_, tablesLabel_, tables_, tablesBrowse_, load_, tabLabel_, tabChoice_,
                                 stackCategory_, stackBack_, stackNext_, stackPageLabel_, stackAll_,
                                 details_, archiveLabel_, archive_, outputLabel_, output_, outputBrowse_, deposit_, clearMarks_,
                                 bulk_, move_, quantityLabel_, quantity_, artworkLabel_, artworkPath_, artworkApply_, report_,
                                 characterPageLabel_, characterPage_, weaponSetLabel_, weaponSet_, equipment_,
                                 detailsLabel_, corpseLabel_, corpse_}) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        if (font_) DeleteObject(font_);
        font_ = font;
    }

    void layout()
    {
        hideTooltip();
        RECT area{};
        GetClientRect(window_, &area);
        const int right = static_cast<int>(area.right) - scale(20);
        const int left = scale(20);
        const int fieldLeft = scale(170);
        const auto place = [](HWND child, int x, int y, int width, int height) {
            MoveWindow(child, x, y, std::max(0, width), std::max(0, height), TRUE);
        };
        place(fileLabel_, left, scale(23), scale(144), scale(26));
        place(file_, fieldLeft, scale(16), right - fieldLeft - scale(236), scale(31));
        place(browse_, right - scale(227), scale(16), scale(92), scale(31));
        place(load_, right - scale(126), scale(16), scale(126), scale(31));
        place(tablesLabel_, left, scale(62), scale(144), scale(26));
        place(tables_, fieldLeft, scale(55), right - fieldLeft - scale(101), scale(31));
        place(tablesBrowse_, right - scale(92), scale(55), scale(92), scale(31));
        place(artworkLabel_, left, scale(101), scale(144), scale(26));
        place(artworkPath_, fieldLeft, scale(94), right - fieldLeft - scale(267), scale(31));
        place(artworkApply_, right - scale(258), scale(94), scale(126), scale(31));
        place(report_, right - scale(124), scale(94), scale(124), scale(31));
        const int top = scale(shared_ || characterLoaded_ ? 208 : 169);
        cell_ = std::max(1, std::min({(right - left - scale(25)) / 20,
                                     (static_cast<int>(area.bottom) - top - scale(22)) / 10, scale(45)}));
        const int belowInventory = top + 4 * cell_ + scale(36);
        origins_ = {{{left, top}, {left + 10 * cell_ + scale(25), top}, {left, belowInventory}}};
        ShowWindow(tabLabel_, shared_ ? SW_SHOW : SW_HIDE);
        ShowWindow(tabChoice_, shared_ ? SW_SHOW : SW_HIDE);
        ShowWindow(characterPageLabel_, characterLoaded_ ? SW_SHOW : SW_HIDE);
        ShowWindow(characterPage_, characterLoaded_ ? SW_SHOW : SW_HIDE);
        const bool equippedView = view_ == View::equipment;
        const bool gearView = equippedView || view_ == View::mercenary || view_ == View::corpses;
        ShowWindow(weaponSetLabel_, equippedView ? SW_SHOW : SW_HIDE);
        ShowWindow(weaponSet_, equippedView ? SW_SHOW : SW_HIDE);
        ShowWindow(equipment_, gearView ? SW_SHOW : SW_HIDE);
        ShowWindow(detailsLabel_, gearView ? SW_SHOW : SW_HIDE);
        ShowWindow(corpseLabel_, view_ == View::corpses && !corpses_.empty() ? SW_SHOW : SW_HIDE);
        ShowWindow(corpse_, view_ == View::corpses && !corpses_.empty() ? SW_SHOW : SW_HIDE);
        place(characterPageLabel_, left, scale(142), scale(144), scale(26));
        place(characterPage_, fieldLeft, scale(135), scale(210), scale(170));
        for (auto control : {stackCategory_, stackBack_, stackNext_, stackPageLabel_})
            ShowWindow(control, view_ == View::stacks ? SW_SHOW : SW_HIDE);
        const bool depositing = canDeposit(), moving = canMove();
        const bool moveOnly = moving && !depositing;
        ShowWindow(move_, moving ? SW_SHOW : SW_HIDE);
        place(move_, right - scale(175), scale(135), scale(175), scale(31));
        const bool stackDeposit = depositing && view_ == View::stacks;
        ShowWindow(bulk_, moving && !stackDeposit ? SW_SHOW : SW_HIDE);
        place(bulk_, right - scale(304), scale(135), scale(121), scale(31));
        ShowWindow(quantityLabel_, stackDeposit ? SW_SHOW : SW_HIDE);
        ShowWindow(quantity_, stackDeposit ? SW_SHOW : SW_HIDE);
        ShowWindow(stackAll_, stackDeposit ? SW_SHOW : SW_HIDE);
        for (const auto widget : {archiveLabel_, archive_, outputLabel_, output_, outputBrowse_, deposit_}) {
            ShowWindow(widget, depositing ? SW_SHOW : SW_HIDE);
        }
        ShowWindow(clearMarks_, moving && !stackDeposit ? SW_SHOW : SW_HIDE);
        if (shared_) {
            place(tabLabel_, left, scale(142), scale(144), scale(26));
            const auto reserved = moving && !stackDeposit ? scale(312) : 0;
            place(tabChoice_, fieldLeft, scale(135), std::min(right - fieldLeft - reserved, scale(294)), scale(260));
            const int split = origins_[1].x;
            const int height = static_cast<int>(area.bottom) - top - scale(22);
            stackGrid_.bounds = {left, top, split - scale(12), top + height};
            const int nav = stackGrid_.bounds.right - scale(132);
            place(stackCategory_, left, top - scale(36), nav - left - scale(6), scale(150));
            place(stackBack_, nav, top - scale(36), scale(34), scale(29));
            place(stackPageLabel_, nav + scale(34), top - scale(36), scale(64), scale(29));
            place(stackNext_, nav + scale(98), top - scale(36), scale(34), scale(29));
            place(details_, view_ == View::note ? left : split, top,
                  view_ == View::note ? right - left : right - split,
                  height - scale(stackDeposit ? 210 : depositing ? 166 : moveOnly ? 38 : 0));
            if (moveOnly) place(clearMarks_, split, top + height - scale(32), scale(120), scale(32));
            if (depositing) {
                const int fieldsTop = top + height - scale(158);
                place(quantityLabel_, split, fieldsTop - scale(40), scale(88), scale(24));
                place(quantity_, split + scale(90), fieldsTop - scale(44), scale(70), scale(30));
                place(stackAll_, split + scale(166), fieldsTop - scale(44), scale(64), scale(30));
                place(archiveLabel_, split, fieldsTop, right - split, scale(23));
                place(archive_, split, fieldsTop + scale(23), right - split, scale(30));
                place(outputLabel_, split, fieldsTop + scale(59), right - split, scale(23));
                place(output_, split, fieldsTop + scale(82), right - split - scale(132), scale(30));
                place(outputBrowse_, right - scale(124), fieldsTop + scale(82), scale(124), scale(30));
                place(deposit_, split, fieldsTop + scale(124), scale(180), scale(32));
                place(clearMarks_, split + scale(188), fieldsTop + scale(124), scale(120), scale(32));
            }
        } else if (gearView) {
            const int split = origins_[1].x;
            const int listWidth = split - left - scale(16);
            place(weaponSetLabel_, split, scale(142), scale(100), scale(26));
            place(weaponSet_, split + scale(107), scale(135), scale(114), scale(110));
            place(corpseLabel_, split, scale(142), scale(65), scale(26));
            place(corpse_, split + scale(70), scale(135), std::min(scale(225), right - split - scale(70)), scale(230));
            place(equipment_, left, top, listWidth, static_cast<int>(area.bottom) - top - scale(20));
            ListView_SetColumnWidth(equipment_, 0, scale(117));
            ListView_SetColumnWidth(equipment_, 1, std::max(scale(100), listWidth - scale(140)));
            const int labelTop = equippedView ? top + 4 * cell_ + scale(16) : top;
            place(detailsLabel_, split, labelTop, right - split, scale(22));
            const int detailsTop = labelTop + scale(24);
            place(details_, split, detailsTop, right - split, static_cast<int>(area.bottom) - detailsTop - scale(20));
        } else {
            const int side = left + 3 * cell_ + scale(14);
            const int width = 7 * cell_ - scale(14);
            const int bottom = static_cast<int>(area.bottom) - scale(18);
            const int fieldsTop = bottom - scale(158);
            place(details_, side, belowInventory, width,
                  (depositing ? fieldsTop - scale(8) : bottom - scale(moveOnly ? 38 : 0)) - belowInventory);
            if (moveOnly) place(clearMarks_, side, bottom - scale(32), scale(120), scale(32));
            if (depositing) {
                place(archiveLabel_, side, fieldsTop, width, scale(23));
                place(archive_, side, fieldsTop + scale(23), width, scale(30));
                place(outputLabel_, side, fieldsTop + scale(59), width, scale(23));
                place(output_, side, fieldsTop + scale(82), width - scale(132), scale(30));
                place(outputBrowse_, side + width - scale(124), fieldsTop + scale(82), scale(124), scale(30));
                const int clearWidth = std::min(scale(120), width / 2);
                place(deposit_, side, fieldsTop + scale(124), width - clearWidth - scale(6), scale(32));
                place(clearMarks_, side + width - clearWidth, fieldsTop + scale(124), clearWidth, scale(32));
            }
        }
        InvalidateRect(window_, nullptr, FALSE);
    }

    RECT tileBounds(const Tile& tile) const
    {
        if (view_ == View::stacks) return stackGrid_.cell(tile.x);
        const auto origin = origins_[tile.grid];
        const auto left = origin.x + static_cast<int>(tile.x) * cell_;
        const auto top = origin.y + static_cast<int>(tile.y) * cell_;
        return {left, top, left + static_cast<int>(tile.width) * cell_,
                top + static_cast<int>(tile.height) * cell_};
    }

    RECT beltBounds() const
    {
        const auto origin = origins_[1];
        return {origin.x, origin.y, origin.x + 4 * cell_, origin.y + 4 * cell_};
    }

    void paintTile(HDC dc, const Tile& tile)
    {
        auto bounds = tileBounds(tile);
        InflateRect(&bounds, -1, -1);
        auto imageBounds = bounds;
        InflateRect(&imageBounds, -2, -2);
        const bool drewItem = artwork_.drawItem(dc, tile.artworkKey, imageBounds);
        if (!drewItem) {
            const auto brush = CreateSolidBrush(qualityFill[tile.quality]);
            FillRect(dc, &bounds, brush);
            DeleteObject(brush);
        }
        FrameRect(dc, &bounds, GetSysColorBrush(tile.marked ? COLOR_HIGHLIGHT : COLOR_3DSHADOW));
        InflateRect(&bounds, -2, -2);
        if (tile.marked) FrameRect(dc, &bounds, GetSysColorBrush(COLOR_HIGHLIGHT));
        if (drewItem) return;
        const auto& text = tile.width > 1 ? tile.name : tile.code;
        SetTextColor(dc, RGB(26, 34, 50));
        DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &bounds,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    void paintStacks(HDC dc)
    {
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, RGB(15, 19, 26));
        FillRect(dc, &stackGrid_.bounds, brush);
        for (unsigned slot = 0; slot < StackGrid::capacity; ++slot) {
            auto bounds = stackGrid_.cell(slot);
            InflateRect(&bounds, -1, -1);
            const auto* tile = slot < tiles_.size() ? &tiles_[slot] : nullptr;
            SetDCBrushColor(dc, !tile ? RGB(26, 31, 40) : tile->marked ? RGB(48, 80, 107) : RGB(37, 45, 56));
            FillRect(dc, &bounds, brush);
            if (!tile) continue;
            auto icon = bounds;
            InflateRect(&icon, -scale(5), -scale(5));
            icon.bottom -= scale(19);
            if (!artwork_.drawItem(dc, tile->artworkKey, icon)) {
                SetTextColor(dc, RGB(227, 233, 245));
                DrawTextW(dc, tile->code.c_str(), -1, &icon, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            const auto count = stackRecords_[tile->sourceIndex - 1].stackSize.value_or(1);
            RECT label{bounds.left, icon.bottom, bounds.right, bounds.bottom};
            SetTextColor(dc, !tile->depositable ? RGB(175, 183, 199) :
                count >= advancedStackLimit ? RGB(255, 207, 102) : RGB(155, 232, 214));
            const auto text = std::to_wstring(count);
            DrawTextW(dc, text.c_str(), -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (tile->marked) {
                SetDCBrushColor(dc, RGB(255, 209, 113));
                FrameRect(dc, &bounds, brush);
                InflateRect(&bounds, -1, -1);
                FrameRect(dc, &bounds, brush);
            }
        }
    }

    void paintEquipment(HDC dc)
    {
        const auto bounds = beltBounds();
        RECT label{bounds.left, bounds.top - scale(27), bounds.right, bounds.top};
        DrawTextW(dc, L"Belt contents", -1, &label, DT_LEFT);
        FillRect(dc, &bounds, GetSysColorBrush(COLOR_WINDOW));
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                RECT cell{bounds.left + x * cell_, bounds.top + y * cell_,
                          bounds.left + (x + 1) * cell_, bounds.top + (y + 1) * cell_};
                FrameRect(dc, &cell, GetSysColorBrush(COLOR_3DSHADOW));
            }
        }
        for (const auto& tile : belt_) paintTile(dc, tile);
    }

    void paint()
    {
        const BufferedPaint paint(window_);
        const auto dc = paint.dc();
        const auto clip = paint.clip();
        FillRect(dc, &clip, GetSysColorBrush(COLOR_3DFACE));
        const auto oldFont = SelectObject(dc, font_);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        const std::size_t gridCount = view_ == View::character ? heights.size() : view_ == View::sharedGrid ? 1 : 0;
        for (std::size_t grid = 0; grid < gridCount; ++grid) {
            const auto origin = origins_[grid];
            const int columns = widths[grid];
            const int rows = view_ == View::sharedGrid ? 10 : heights[grid];
            RECT label{origin.x, origin.y - scale(27), origin.x + std::max(columns * cell_, scale(126)), origin.y};
            constexpr std::array names{L"Inventory", L"Personal stash", L"Horadric Cube"};
            const auto* name = view_ == View::sharedGrid ? L"Shared stash" : names[grid];
            DrawTextW(dc, name, -1, &label, DT_LEFT | DT_NOPREFIX);
            const RECT storage{origin.x, origin.y, origin.x + columns * cell_, origin.y + rows * cell_};
            FillRect(dc, &storage, GetSysColorBrush(COLOR_WINDOW));
            const auto panel = view_ == View::sharedGrid ? StoragePanel::shared : static_cast<StoragePanel>(grid);
            if (artwork_.drawBackground(dc, panel, storage)) continue;
            for (int y = 0; y < rows; ++y) {
                for (int x = 0; x < columns; ++x) {
                    RECT cell{origin.x + x * cell_, origin.y + y * cell_,
                              origin.x + (x + 1) * cell_, origin.y + (y + 1) * cell_};
                    FrameRect(dc, &cell, GetSysColorBrush(COLOR_3DSHADOW));
                }
            }
        }
        if (view_ == View::equipment) paintEquipment(dc);
        if (view_ == View::stacks) paintStacks(dc);
        if (gridCount != 0) {
            for (const auto& tile : tiles_) paintTile(dc, tile);
        }
        if (dropGrid_) {
            auto bounds = gridBounds(*dropGrid_);
            const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            SetDCBrushColor(dc, RGB(68, 232, 183));
            for (int i = 0; i < scale(3); ++i) {
                FrameRect(dc, &bounds, brush);
                InflateRect(&bounds, -1, -1);
            }
        }
        SelectObject(dc, oldFont);

    }

    std::size_t selectedSharedTab() const
    {
        return static_cast<std::size_t>(SendMessageW(tabChoice_, CB_GETCURSEL, 0, 0));
    }

    void cacheTileArtwork()
    {
        for (const auto* group : {&tiles_, &belt_}) {
            for (const auto& tile : *group) artwork_.cacheItem(tile);
        }
    }

    void applyArtwork()
    {
        const auto directory = readPath(artworkPath_);
        artwork_.load(directory, artworkInstallation_);
        artworkDirectory_ = directory;
        cacheTileArtwork();
        InvalidateRect(window_, nullptr, FALSE);
    }

    void useGameArtwork(const fs::path& installation)
    {
        if (artworkInstallation_ == installation) return;
        if (artworkDirectory_.empty()) artwork_.load({}, installation);
        artworkInstallation_ = installation;
    }

    bool canDeposit() const
    {
        return canMove() && moveVersion() == 105;
    }

    static bool canMoveFromTab(const StashTab& tab)
    {
        return writableSharedTab(tab) || (tab.version == 99 && tab.format == 1 && tab.type == 0 && !tab.withdrawOnly);
    }

    bool canMove() const
    {
        if (view_ == View::character) return snapshot_.has_value();
        if (!shared_ || (view_ != View::sharedGrid && view_ != View::stacks)) return false;
        const auto index = selectedSharedTab();
        return index < shared_->tabs.size() && canMoveFromTab(shared_->tabs[index]);
    }

    unsigned moveVersion() const
    {
        if (snapshot_) return snapshot_->version;
        const auto index = selectedSharedTab();
        return shared_ && index < shared_->tabs.size() ? shared_->tabs[index].version : 0;
    }

    void loadEquipment(const ItemList& records, const GameTables& tables)
    {
        equipmentItems_.clear();
        belt_.clear();
        for (std::size_t index = 0; index < records.items.size(); ++index) {
            const auto& item = records.items[index];
            if (item.mode == 1) {
                const auto info = tables.item(item.code);
                const auto size = info ? info->size : ItemSize{1, 1};
                equipmentItems_.emplace_back(item.bodySlot, makeTile(item, tables, index + 1, 0, 0, 0, size));
            } else if (item.mode == 2) {
                // The raw slot counts across four columns, starting at the bottom row.
                belt_.push_back(makeTile(item, tables, index + 1, 1, item.x % 4, 3 - item.x / 4, {1, 1}));
            }
        }
    }

    void appendEquipmentRow(std::wstring slot, std::wstring name, LPARAM item)
    {
        LVITEMW row{};
        row.mask = LVIF_TEXT | LVIF_PARAM;
        row.iItem = ListView_GetItemCount(equipment_);
        row.pszText = slot.data();
        row.lParam = item;
        const int index = ListView_InsertItem(equipment_, &row);
        if (index >= 0) ListView_SetItemText(equipment_, index, 1, name.data());
    }

    void populateEquipment()
    {
        ListView_DeleteAllItems(equipment_);
        const bool alternate = SendMessageW(weaponSet_, CB_GETCURSEL, 0, 0) == 1;
        for (unsigned slot = 1; slot <= 10; ++slot) {
            const auto stored = alternate && (slot == 4 || slot == 5) ? slot + 7 : slot;
            bool found = false;
            for (std::size_t index = 0; index < equipmentItems_.size(); ++index) {
                const auto& [location, tile] = equipmentItems_[index];
                if (location != stored) continue;
                appendEquipmentRow(equipmentNames[slot], tile.name + L" (" + tile.code + L")", static_cast<LPARAM>(index));
                found = true;
            }
            if (!found) appendEquipmentRow(equipmentNames[slot], L"Empty", -1);
        }
        for (std::size_t index = 0; index < equipmentItems_.size(); ++index) {
            const auto& [slot, tile] = equipmentItems_[index];
            if (slot != 0 && slot < equipmentNames.size()) continue;
            appendEquipmentRow(L"Slot " + std::to_wstring(slot), tile.name + L" (" + tile.code + L")",
                               static_cast<LPARAM>(index));
        }
        SetWindowTextW(details_, L"Select an equipped item or belt slot to view its properties.");
        InvalidateRect(window_, nullptr, FALSE);
    }

    void loadOtherEquipment(SaveBytes bytes, unsigned version, const ItemList& character, const GameTables& tables)
    {
        corpses_.clear();
        mercenary_.reset();
        otherGearError_.clear();
        SendMessageW(corpse_, CB_RESETCONTENT, 0, 0);
        try {
            const auto parts = readCharacterOtherItems(bytes, version, character, &tables);
            for (const auto& corpse : parts.corpses) {
                corpses_.push_back(makeEquipmentSection(corpse, tables));
                const auto label = L"Body " + std::to_wstring(corpses_.size()) + L" (" +
                                   std::to_wstring(corpse.declaredCount) + L")";
                SendMessageW(corpse_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            }
            if (parts.mercenary) mercenary_ = makeEquipmentSection(*parts.mercenary, tables);
            SendMessageW(corpse_, CB_SETCURSEL, 0, 0);
        } catch (const std::runtime_error& error) {
            otherGearError_ = wide(error.what());
        }
    }

    const EquipmentSection* otherEquipment() const
    {
        if (view_ == View::mercenary) return mercenary_ ? &*mercenary_ : nullptr;
        if (view_ == View::corpses) {
            const auto index = static_cast<std::size_t>(SendMessageW(corpse_, CB_GETCURSEL, 0, 0));
            return index < corpses_.size() ? &corpses_[index] : nullptr;
        }
        return nullptr;
    }

    void populateOtherEquipment()
    {
        ListView_DeleteAllItems(equipment_);
        const auto* section = otherEquipment();
        if (!section) {
            const auto* message = view_ == View::corpses ? L"No bodies recorded in this save."
                : L"No mercenary equipment section in this save.";
            if (view_ == View::mercenary && !corpses_.empty() && !corpses_.back().partial.empty()) {
                message = L"Cannot locate mercenary equipment after an incomplete corpse item list.";
            }
            SetWindowTextW(details_, otherGearError_.empty() ? message : otherGearError_.c_str());
            return;
        }
        for (std::size_t index = 0; index < section->rows.size(); ++index) {
            const auto& [location, tile] = section->rows[index];
            appendEquipmentRow(location, tile.name + L" (" + tile.code + L")", static_cast<LPARAM>(index));
        }
        const auto* message = section->rows.empty() ? L"No items in this section." : L"Select an item to view its properties.";
        SetWindowTextW(details_, section->partial.empty() ? message : section->partial.c_str());
    }

    void changeCharacterView()
    {
        if (!characterLoaded_ || pending_) return;
        constexpr std::array views{View::character, View::equipment, View::mercenary, View::corpses};
        const auto index = static_cast<std::size_t>(SendMessageW(characterPage_, CB_GETCURSEL, 0, 0));
        if (index >= views.size()) return;
        view_ = views[index];
        if (view_ == View::equipment) populateEquipment();
        else if (view_ == View::mercenary || view_ == View::corpses) populateOtherEquipment();
        else showTileCount();
        updateDepositControls();
        layout();
    }

    const Tile* equipmentTile(int rowIndex) const
    {
        LVITEMW row{};
        row.mask = LVIF_PARAM;
        row.iItem = rowIndex;
        if (rowIndex < 0 || !ListView_GetItem(equipment_, &row)) return nullptr;
        const auto index = static_cast<std::size_t>(row.lParam);
        if (view_ == View::equipment) {
            return index < equipmentItems_.size() ? &equipmentItems_[index].second : nullptr;
        }
        const auto* section = otherEquipment();
        return section && index < section->rows.size() ? &section->rows[index].second : nullptr;
    }

    void setLoadedPath(const fs::path& file)
    {
        loadedPath_ = file;
        auto title = L"BetterMule · " + file.filename().wstring();
        if (file == exportedCopyPath_) {
            const auto folder = file.parent_path().parent_path().filename();
            title += L" · Exported copy";
            if (!folder.empty()) title += L" (" + folder.wstring() + L")";
        }
        SetWindowTextW(window_, title.c_str());
    }

    void load(std::size_t preferredTab = 0, LRESULT preferredStackCategory = 0)
    {
        if (pending_) throw std::runtime_error("Export the pending archive batch before opening another save.");
        hideTooltip();
        const auto file = readPath(file_);
        const auto tables = readPath(tables_);
        if (file.empty()) throw std::runtime_error("Choose a save file.");
        const auto extension = file.extension().wstring();
        const bool shared = _wcsicmp(extension.c_str(), L".d2i") == 0;
        if (!shared && _wcsicmp(extension.c_str(), L".d2s")) {
            throw std::runtime_error("Choose a character (.d2s) or shared stash (.d2i) file.");
        }
        auto bytes = readSave(file);
        fs::path installation;
        if (shared) {
            auto tabs = readStashTabs(bytes);
            if (tabs.empty() || (tabs.front().version != 99 && tabs.front().version != 105)) {
                throw std::runtime_error("Shared stash preview supports nonempty v99 and v105 files.");
            }
            auto gameTables = loadGameTables(tables, tabs.front().version, &installation);
            useGameArtwork(installation);
            shared_ = SharedPreview{file, tables, std::move(bytes), std::move(tabs), std::move(gameTables)};
            snapshot_.reset();
            characterLoaded_ = false;
            equipmentItems_.clear();
            belt_.clear();
            mercenary_.reset();
            corpses_.clear();
            SendMessageW(stackCategory_, CB_SETCURSEL, preferredStackCategory, 0);
            SendMessageW(tabChoice_, CB_RESETCONTENT, 0, 0);
            for (std::size_t index = 0; index < shared_->tabs.size(); ++index) {
                const auto& tab = shared_->tabs[index];
                constexpr std::array names{L"Shared grid", L"Stacked items", L"Chronicle"};
                const auto description = tab.type < names.size() ? names[tab.type] : L"Unknown tab";
                auto label = std::to_wstring(index + 1) + L" · " + description;
                if (tab.withdrawOnly) label += L" (withdraw-only)";
                SendMessageW(tabChoice_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            }
            SendMessageW(tabChoice_, CB_SETCURSEL, preferredTab < shared_->tabs.size() ? preferredTab : 0, 0);
            showSharedTab();
            setLoadedPath(file);
            loadedInstallation_ = installation;
            return;
        }
        const auto version = validateCharacterHeader(bytes);
        bool supportsDirectMove = true;
        if (version == 105) {
            offlineCharacterProfile(bytes);
        } else if (version == 99) {
            constexpr std::size_t legacyFlags = 36;
            if (bytes.size() <= legacyFlags || (bytes[legacyFlags] & 0x02) != 0) {
                throw std::runtime_error("Choose a local offline character.");
            }
            supportsDirectMove = (bytes[legacyFlags] & 0x20) != 0;
        } else {
            throw std::runtime_error("Character storage preview supports v99 and v105.");
        }
        auto gameTables = loadGameTables(tables, version, &installation);
        const auto records = readCharacterItems(bytes, version, &gameTables);
        tiles_ = makeTiles(records, gameTables);
        loadEquipment(records, gameTables);
        loadOtherEquipment(bytes, version, records, gameTables);
        useGameArtwork(installation);
        cacheTileArtwork();
        snapshot_.reset();
        if (supportsDirectMove) {
            snapshot_.emplace(CharacterSnapshot{file, tables, std::move(bytes), std::move(gameTables), version});
        }
        stackRecords_.clear();
        shared_.reset();
        characterLoaded_ = true;
        view_ = View::character;
        SendMessageW(characterPage_, CB_SETCURSEL, 0, 0);
        SendMessageW(weaponSet_, CB_SETCURSEL, 0, 0);
        showTileCount();
        updateDepositControls();
        layout();
        setLoadedPath(file);
        loadedInstallation_ = installation;
    }

    void showTileCount()
    {
        const auto message = std::to_wstring(tiles_.size()) + (tiles_.size() == 1 ? L" stored item" : L" stored items") +
            (tiles_.empty() ? std::wstring{} : canMove() ? L"\r\nHover to inspect. Click an item or use Select… to mark several." :
                                                            L"\r\nHover over an item to inspect it.");
        SetWindowTextW(details_, message.c_str());
    }

    void showSharedTab()
    {
        cancelPress();
        hideTooltip();
        const auto index = selectedSharedTab();
        if (!shared_ || index >= shared_->tabs.size()) return;
        const auto& tab = shared_->tabs[index];
        tiles_.clear();
        stackRecords_.clear();
        view_ = View::note;
        updateDepositControls();
        layout();
        if (tab.type == 2) {
            SetWindowTextW(details_, L"Chronicle tab · Collection tracking preview is pending.");
            return;
        }
        if ((tab.version != 105 && !(tab.version == 99 && tab.type == 0)) || tab.type > 1) {
            throw std::runtime_error("This shared stash tab format is unsupported in the preview.");
        }
        auto records = readStashItems(stashTabContents(shared_->bytes, tab), tab.version, &shared_->tables);
        requireComplete(records);
        if (tab.type == 0) {
            tiles_ = makeTiles(records, shared_->tables, true);
            cacheTileArtwork();
            view_ = View::sharedGrid;
            showTileCount();
            updateDepositControls();
        } else {
            stackRecords_ = std::move(records.items);
            view_ = View::stacks;
            showStacks();
        }
        layout();
    }

    std::vector<std::size_t> filteredStacks() const
    {
        std::vector<std::size_t> filtered;
        const auto selection = SendMessageW(stackCategory_, CB_GETCURSEL, 0, 0);
        const auto* runes = shared_->tables.codesForType("rune");
        const auto* gems = shared_->tables.codesForType("gem");
        for (std::size_t index = 0; index < stackRecords_.size(); ++index) {
            const auto& record = stackRecords_[index];
            const bool rune = runes && std::ranges::find(*runes, record.code) != runes->end();
            const bool gem = gems && std::ranges::find(*gems, record.code) != gems->end();
            if ((selection == 1 && !rune) || (selection == 2 && !gem) || (selection == 3 && (rune || gem))) continue;
            filtered.push_back(index);
        }
        return filtered;
    }

    void showStacks(std::size_t page = 0)
    {
        hideTooltip();
        tiles_.clear();
        const auto filtered = filteredStacks();
        std::size_t total = 0;
        for (auto index : filtered) total += stackRecords_[index].stackSize.value_or(1);
        stackPages_ = StackGrid::pages(filtered.size());
        stackPage_ = std::min(page, stackPages_ - 1);
        const auto start = stackPage_ * StackGrid::capacity;
        for (auto i = start; i < std::min(filtered.size(), start + StackGrid::capacity); ++i) {
            const auto index = filtered[i];
            const auto& record = stackRecords_[index];
            auto visual = describeItem(record, shared_->tables);
            const bool movable = canDeposit() && canExtractSharedStack(record, &shared_->tables);
            visual.summary = visual.code + L"   ·   " + std::to_wstring(record.stackSize.value_or(1)) +
                (movable ? L" in stack" : L"   ·   Read only");
            tiles_.push_back({std::move(visual), 0, static_cast<unsigned>(i - start), 0, 1, 1, index + 1, movable});
        }
        cacheTileArtwork();
        const auto label = std::to_wstring(stackPage_ + 1) + L" / " + std::to_wstring(stackPages_);
        SetWindowTextW(stackPageLabel_, label.c_str());
        stackSummary_ = std::to_wstring(filtered.size()) + L" stacks   ·   " + std::to_wstring(total) + L" items";
        if (!filtered.empty()) {
            stackSummary_ += L"\r\nHover for details.";
            if (canDeposit()) stackSummary_ += L" Select a rune or gem to move it.";
        }
        SetWindowTextW(details_, stackSummary_.c_str());
        SetWindowTextW(quantity_, L"1");
        updateDepositControls();
        InvalidateRect(window_, &stackGrid_.bounds, FALSE);
    }

    std::wstring comboLabel(HWND combo) const
    {
        const auto index = SendMessageW(combo, CB_GETCURSEL, 0, 0);
        if (index == CB_ERR) return {};
        const auto length = SendMessageW(combo, CB_GETLBTEXTLEN, index, 0);
        if (length == CB_ERR) return {};
        std::wstring label(static_cast<std::size_t>(length) + 1, L'\0');
        if (SendMessageW(combo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(label.data())) == CB_ERR) return {};
        label.resize(static_cast<std::size_t>(length));
        return label;
    }

    void writeStorageReport()
    {
        if (pending_ || loadedPath_.empty() || view_ == View::note) return;
        if (readPath(file_) != loadedPath_) throw std::runtime_error("Load the selected save before exporting a report.");
        const auto path = chooseReportFile(window_, L"Export the current save view",
            loadedPath_.stem().wstring() + L"-items.txt");
        if (path.empty()) return;

        auto scope = comboLabel(shared_ ? tabChoice_ : characterPage_);
        if (view_ == View::stacks) scope += L" · " + comboLabel(stackCategory_);
        if (view_ == View::equipment) scope += L" · " + comboLabel(weaponSet_);
        if (view_ == View::corpses && otherEquipment()) scope += L" · " + comboLabel(corpse_);
        std::size_t entries = 0;
        writeTextReport(path, [&](const auto& append) {
            append(L"\ufeffBetterMule save report\r\n" + loadedPath_.filename().wstring() + L"\r\n" + scope + L"\r\n\r\n");
            const auto entry = [&](const std::wstring& location, const ItemVisual& item) {
                append(location + L"\r\n" + item.detailText() + L"\r\n\r\n");
                ++entries;
            };
            const auto cell = [](const Tile& tile) {
                return L" · Column " + std::to_wstring(tile.x + 1) + L", row " + std::to_wstring(tile.y + 1);
            };

            if (view_ == View::character || view_ == View::sharedGrid) {
                constexpr std::array containers{L"Inventory", L"Personal stash", L"Horadric Cube"};
                for (const auto& tile : tiles_) {
                    entry((shared_ ? L"Shared stash" : containers[tile.grid]) + cell(tile), tile);
                }
            } else if (view_ == View::stacks) {
                for (const auto index : filteredStacks()) {
                    const auto& item = stackRecords_[index];
                    entry(L"Quantity " + std::to_wstring(item.stackSize.value_or(1)), describeItem(item, shared_->tables));
                }
            } else if (view_ == View::equipment) {
                for (int row = 0; row < ListView_GetItemCount(equipment_); ++row) {
                    if (const auto* tile = equipmentTile(row)) {
                        std::array<wchar_t, 64> slot{};
                        ListView_GetItemText(equipment_, row, 0, slot.data(), static_cast<int>(slot.size()));
                        entry(slot.data(), *tile);
                    }
                }
                for (const auto& tile : belt_) entry(L"Belt" + cell(tile), tile);
            } else if (const auto* section = otherEquipment()) {
                if (!section->partial.empty()) append(section->partial + L"\r\n\r\n");
                for (const auto& [location, tile] : section->rows) entry(location, tile);
            } else if (!otherGearError_.empty()) {
                append(otherGearError_ + L"\r\n\r\n");
            }
            append(L"Entries " + std::to_wstring(entries) + L"\r\n");
        });
        const auto message = L"Exported report with " + std::to_wstring(entries) +
            (entries == 1 ? L" entry.\r\n" : L" entries.\r\n") + path.wstring();
        SetWindowTextW(details_, message.c_str());
    }

    std::optional<std::size_t> selectedStack() const
    {
        if (view_ != View::stacks || !canDeposit()) return std::nullopt;
        for (const auto& tile : tiles_) {
            if (tile.marked && tile.depositable) return tile.sourceIndex - 1;
        }
        return std::nullopt;
    }

    void turnStackPage(bool forward)
    {
        if (pending_ || view_ != View::stacks || press_) return;
        if (forward && stackPage_ + 1 < stackPages_) showStacks(stackPage_ + 1);
        if (!forward && stackPage_) showStacks(stackPage_ - 1);
    }

    unsigned readStackQuantity() const
    {
        const auto text = readText(quantity_);
        if (text.empty() || text.size() > 3 ||
            !std::ranges::all_of(text, [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; })) {
            throw std::runtime_error("Enter a whole number for the quantity.");
        }
        return static_cast<unsigned>(std::stoul(text));
    }

    Tile* tileAt(POINT point)
    {
        if (view_ != View::equipment && view_ != View::character && view_ != View::sharedGrid &&
            view_ != View::stacks) return nullptr;
        auto& candidates = view_ == View::equipment ? belt_ : tiles_;
        const auto found = std::ranges::find_if(candidates, [&](const Tile& tile) {
            const auto bounds = tileBounds(tile);
            return PtInRect(&bounds, point) != FALSE;
        });
        return found == candidates.end() ? nullptr : &*found;
    }

    void hideTooltip()
    {
        KillTimer(window_, hoverTimer);
        hoverTile_ = nullptr;
        tooltip_.hide();
    }

    const Tile* hoveredTile(HWND control, POINT point)
    {
        if (control == window_) return tileAt(point);
        LVHITTESTINFO hit{};
        hit.pt = point;
        return equipmentTile(ListView_HitTest(control, &hit));
    }

    void hover(HWND control, POINT point)
    {
        const auto* tile = hoveredTile(control, point);
        if ((tile == hoverTile_ && control == hoverControl_) || GetForegroundWindow() != window_) return;
        hideTooltip();
        if (!tile) return;
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, control, 0};
        TrackMouseEvent(&tracking);
        hoverControl_ = control;
        hoverTile_ = tile;
        SetTimer(window_, hoverTimer, 90, nullptr);
    }

    static LRESULT CALLBACK equipmentHover(HWND control, UINT message, WPARAM wParam, LPARAM lParam,
                                           UINT_PTR subclass, DWORD_PTR data)
    {
        auto& self = *reinterpret_cast<CharacterView*>(data);
        if (message == WM_MOUSEMOVE) self.hover(control, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        if (message == WM_MOUSELEAVE || message == WM_MOUSEWHEEL || message == WM_VSCROLL) self.hideTooltip();
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control, equipmentHover, subclass);
        return DefSubclassProc(control, message, wParam, lParam);
    }

    void showTooltip()
    {
        KillTimer(window_, hoverTimer);
        POINT cursor{};
        if (!hoverTile_ || GetForegroundWindow() != window_ ||
            !GetCursorPos(&cursor) || WindowFromPoint(cursor) != hoverControl_) return;
        auto point = cursor;
        ScreenToClient(hoverControl_, &point);
        const auto* tile = hoveredTile(hoverControl_, point);
        if (!tile || tile != hoverTile_) return;
        tooltip_.show(window_, cursor, *tile);
    }

    void select(POINT point)
    {
        auto* tile = tileAt(point);
        if (!tile || !canMove() || pending_ || !tile->depositable) return;
        if (view_ == View::stacks) {
            const bool enable = !tile->marked;
            clearSelection();
            SetWindowTextW(quantity_, L"1");
            SetWindowTextW(details_, enable ? tile->detailText().c_str() : stackSummary_.c_str());
            tile->marked = enable;
        } else tile->marked = !tile->marked;
        const auto dirty = tileBounds(*tile);
        InvalidateRect(window_, &dirty, FALSE);
        updateDepositControls();
    }

    void clearSelection()
    {
        if (pending_) return;
        for (auto& tile : tiles_) {
            if (!tile.marked) continue;
            tile.marked = false;
            const auto dirty = tileBounds(tile);
            InvalidateRect(window_, &dirty, FALSE);
        }
        updateDepositControls();
    }

    void showBulkSelection()
    {
        if (pending_ || press_ || !canMove() || view_ == View::stacks) return;
        const auto menu = CreatePopupMenu();
        if (!menu) throw std::runtime_error("Cannot show the selection menu.");
        constexpr UINT all = 1, inventory = 2, personal = 3, cube = 4;
        const auto append = [&](UINT command, const wchar_t* name, std::optional<unsigned> grid) {
            const auto count = std::ranges::count_if(tiles_, [grid](const Tile& tile) {
                return canMarkStoredItem(tile, grid);
            });
            const auto label = std::wstring{name} + L" (" + std::to_wstring(count) + L")";
            AppendMenuW(menu, MF_STRING | (count ? MF_ENABLED : MF_GRAYED), command, label.c_str());
        };
        if (shared_) append(all, L"Current tab", {});
        else {
            append(inventory, L"Inventory", 0);
            append(personal, L"Personal stash", 1);
            append(cube, L"Horadric Cube contents", 2);
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            append(all, L"All three containers", {});
        }
        RECT anchor{};
        GetWindowRect(bulk_, &anchor);
        const auto choice = static_cast<UINT>(TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_NONOTIFY, anchor.left, anchor.bottom, 0, window_, nullptr));
        DestroyMenu(menu);
        if (choice < all || choice > cube || pending_ || !canMove() || view_ == View::stacks) return;
        const auto grid = choice == all ? std::nullopt : std::optional<unsigned>{choice - inventory};
        const auto added = markStoredItems(tiles_, grid);
        if (!added) return;
        updateDepositControls();
        InvalidateRect(window_, nullptr, FALSE);
        const auto total = std::ranges::count_if(tiles_, &Tile::marked);
        const auto message = std::to_wstring(added) + L" added to selection.\r\n" +
            std::to_wstring(total) + (canDeposit() ? L" selected for deposit or move." : L" selected for move.");
        SetWindowTextW(details_, message.c_str());
    }

    void updateDepositControls()
    {
        const auto marked = std::ranges::count_if(tiles_, &Tile::marked);
        const auto stack = selectedStack();
        const auto button = pending_ ? L"Retry export" : view_ == View::stacks ? L"Deposit from stack" :
            marked == 0 ? L"Deposit selected" :
                        L"Deposit " + std::to_wstring(marked) + (marked == 1 ? L" item" : L" items");
        SetWindowTextW(deposit_, button.c_str());
        EnableWindow(deposit_, pending_ || (canDeposit() && (marked > 0 || stack.has_value())));
        EnableWindow(move_, !pending_ && canMove() && (marked > 0 || stack.has_value()));
        EnableWindow(report_, !pending_ && (characterLoaded_ || shared_.has_value()) && view_ != View::note);
        EnableWindow(bulk_, !pending_ && canMove() && view_ != View::stacks &&
            std::ranges::any_of(tiles_, [](const Tile& tile) {
                return canMarkStoredItem(tile, std::nullopt);
            }));
        EnableWindow(clearMarks_, !pending_ && marked > 0);
        EnableWindow(quantity_, !pending_ && stack.has_value());
        EnableWindow(stackAll_, !pending_ && stack.has_value());
        EnableWindow(stackBack_, !pending_ && stackPage_ > 0);
        EnableWindow(stackNext_, !pending_ && stackPage_ + 1 < stackPages_);
        for (const auto widget : {file_, browse_, tables_, tablesBrowse_, load_, archive_, tabChoice_, stackCategory_, characterPage_}) {
            EnableWindow(widget, !pending_);
        }
    }

    bool matchesMove(const MoveFile& file) const
    {
        if (pending_ || (!shared_ && !snapshot_)) return false;
        return readPath(file_) == file.path && loadedPath_ == file.path &&
               readPath(tables_) == (shared_ ? shared_->tableDirectory : snapshot_->tableDirectory) &&
               file.original == (shared_ ? shared_->bytes : snapshot_->bytes);
    }

    RECT gridBounds(unsigned grid) const
    {
        if (view_ == View::stacks) return stackGrid_.bounds;
        const auto origin = origins_[grid];
        const auto rows = view_ == View::sharedGrid ? 10 : heights[grid];
        return {origin.x, origin.y, origin.x + widths[grid] * cell_, origin.y + rows * cell_};
    }

    struct Drop {
        CharacterView* view;
        unsigned grid;
    };

    std::optional<Drop> dropAt(POINT point) const
    {
        ClientToScreen(window_, &point);
        const auto hit = WindowFromPoint(point);
        for (auto* view : openViews_) {
            if (view->window_ != hit || view == this || view->archiveWindow_ != archiveWindow_ ||
                view->pending_ || !view->canMove() || view->moveVersion() != moveVersion() || (shared_ && view->shared_) ||
                !IsWindowEnabled(hit)) continue;
            ScreenToClient(hit, &point);
            for (unsigned grid = 0; grid < (view->shared_ ? 1u : 3u); ++grid) {
                const auto bounds = view->gridBounds(grid);
                if (PtInRect(&bounds, point)) return Drop{view, grid};
            }
            break;
        }
        return std::nullopt;
    }

    void highlightDrop(std::optional<Drop> drop)
    {
        for (auto* view : openViews_) {
            std::optional<unsigned> grid;
            if (drop && drop->view == view) grid = drop->grid;
            if (view->dropGrid_ == grid) continue;
            view->dropGrid_ = grid;
            InvalidateRect(view->window_, nullptr, FALSE);
        }
    }

    void cancelPress()
    {
        if (!press_) return;
        press_.reset();
        highlightDrop(std::nullopt);
        if (GetCapture() == window_) ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    }

    bool dragging(POINT point)
    {
        return press_ && press_->moved(point, GetSystemMetricsForDpi(SM_CXDRAG, GetDpiForWindow(window_)),
                                     GetSystemMetricsForDpi(SM_CYDRAG, GetDpiForWindow(window_)));
    }

    void releasePress(POINT point)
    {
        if (!press_) return;
        const auto wasDrag = dragging(point);
        const auto press = *press_;
        cancelPress();
        const auto* tile = tileAt(press.start);
        if (!tile || tile->sourceIndex != press.sourceIndex || !tile->depositable || !canMove() || pending_) return;
        if (!wasDrag) {
            if (tileAt(point) == tile) select(point);
        } else if (const auto drop = dropAt(point)) {
            moveSelected(drop, tile->marked ? nullptr : tile);
        }
    }

    void moveSelected(std::optional<Drop> drop = {}, const Tile* single = nullptr)
    {
        if (pending_ || !canMove()) return;
        using Page = CharacterDestination;
        struct Target {
            CharacterView* view;
            fs::path file;
            std::size_t tab;
            Page page;
            std::wstring label;
        };
        std::vector<Target> targets;
        const auto sourceTab = shared_ ? selectedSharedTab() + 1 : 0;
        const auto version = moveVersion();
        for (auto* view : openViews_) {
            if (view->pending_ || view->archiveWindow_ != archiveWindow_) continue;
            const auto& file = view->loadedPath_;
            const auto prefix = file.filename().wstring() + L"   ·   ";
            if (view->snapshot_ && view != this && view->snapshot_->version == version) {
                targets.push_back({view, file, 0, Page::inventory, prefix + L"Inventory"});
                targets.push_back({view, file, 0, Page::personalStash, prefix + L"Personal stash"});
                targets.push_back({view, file, 0, Page::cube, prefix + L"Horadric Cube"});
            } else if (view->shared_ && (!shared_ || view == this)) {
                for (std::size_t i = 0; i < view->shared_->tabs.size(); ++i) {
                    const auto& tab = view->shared_->tabs[i];
                    if (tab.version != version || !canMoveFromTab(tab) || i + 1 == sourceTab) continue;
                    targets.push_back({view, file, i + 1, Page::inventory, prefix + L"Tab " +
                        std::to_wstring(i + 1) + (tab.type ? L" · Rune and gem stacks" : L"")});
                }
            }
        }
        if (targets.empty()) throw std::runtime_error("Open a character or shared stash with the same item version.");
        if (drop) {
            constexpr std::array pages{Page::inventory, Page::personalStash, Page::cube};
            std::erase_if(targets, [&](const Target& candidate) {
                return candidate.view != drop->view || (candidate.tab
                    ? candidate.tab != candidate.view->selectedSharedTab() + 1
                    : candidate.page != pages[drop->grid]);
            });
            if (targets.size() != 1) return;
        } else {
            const auto menu = CreatePopupMenu();
            if (!menu) throw std::runtime_error("Could not open the destination menu");
            for (std::size_t i = 0; i < targets.size(); ++i)
                AppendMenuW(menu, MF_STRING, i + 1, targets[i].label.c_str());
            RECT rect{};
            GetWindowRect(move_, &rect);
            const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN, rect.right, rect.bottom,
                                               0, window_, nullptr);
            DestroyMenu(menu);
            if (!choice) return;
            std::swap(targets.front(), targets.at(choice - 1));
        }
        const auto& target = targets.front();
        auto* other = target.view;
        if (std::ranges::find(openViews_, other) == openViews_.end()) return;
        if (other != this && (other->selectedStack() ||
            std::ranges::any_of(other->tiles_, [](const Tile& tile) { return tile.marked; }))) {
            throw std::runtime_error("Clear the selection in the destination window before moving items.");
        }
        std::error_code installationError;
        const bool sameInstallation = !loadedInstallation_.empty() && !other->loadedInstallation_.empty() &&
            fs::equivalent(loadedInstallation_, other->loadedInstallation_, installationError);
        if (!sameInstallation && (loadedInstallation_ != other->loadedInstallation_ ||
                                  readPath(tables_) != readPath(other->tables_)))
            throw std::runtime_error("Use the same game tables in both windows.");
        std::vector<std::size_t> indices;
        std::vector<const Tile*> selected;
        const auto stack = single && view_ == View::stacks
            ? std::optional<std::size_t>{single->sourceIndex - 1} : selectedStack();
        if (stack) indices.push_back(*stack + 1);
        else for (const auto& tile : tiles_) {
            if (single ? &tile != single : !tile.marked) continue;
            indices.push_back(tile.sourceIndex);
            selected.push_back(&tile);
        }
        const auto& data = shared_ ? shared_->tables : snapshot_->tables;
        const auto plan = planDirectMove(loadedPath_, sourceTab, indices, stack && !single ? readStackQuantity() : 1,
                                         target.file, target.tab, target.page, data);
        if (!matchesMove(plan.files.front()) || !other->matchesMove(plan.files.back()))
            throw std::runtime_error("Reload both windows. A save or its tables have changed.");
        auto report = loadedPath_.wstring() + L"\r\n→ " + target.label + L"\r\n" + target.file.wstring() + L"\r\n";
        report += plan.preview.stacks.empty() ? L"\r\nGray: occupied. Blue: incoming.\r\n" :
                                               L"\r\nCurrent + incoming → final count\r\n";
        const auto cache = [&](const std::string& code) {
            ItemVisual icon;
            icon.artworkKey = icon.code = wide(code);
            icon.sprite = wide(data.inventoryImage(code));
            artwork_.cacheItem(icon);
        };
        std::vector<std::wstring> keys;
        for (const auto& p : plan.preview.incoming) {
            std::wstring name;
            if (stack) {
                cache(p.code);
                keys.push_back(wide(p.code));
                name = wide(data.itemName(p.code));
            } else {
                // Grid items retain source order, including distinct visuals for the same base code.
                const auto& item = *selected.at(keys.size());
                name = item.name;
                keys.push_back(item.artworkKey);
            }
            report += L"\r\n" + name + L"   ·   Column " +
                std::to_wstring(p.x + 1) + L", row " + std::to_wstring(p.y + 1);
        }
        for (const auto& s : plan.preview.stacks) {
            cache(s.code);
            report += L"\r\n" + wide(data.itemName(s.code)) + L"   ·   " +
                std::to_wstring(s.before) + L" + " + std::to_wstring(s.added) + L" → " +
                std::to_wstring(s.before + s.added);
        }
        MoveDialog state{artwork_, plan, report, readPath(output_), keys, storageExportParent()};
        EnableWindow(archiveWindow_, FALSE);
        if (other != this) EnableWindow(other->window_, FALSE);
        const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(300), window_,
                                            MoveDialog::procedure, reinterpret_cast<LPARAM>(&state));
        if (other != this) EnableWindow(other->window_, TRUE);
        EnableWindow(archiveWindow_, TRUE);
        if (result == -1) throw std::runtime_error("Could not open the move preview");
        if (result != IDOK) return;
        const auto& output = state.output;
        const auto reopen = [&](CharacterView* view, const MoveFile& file, std::size_t tab) {
            view->exportedCopyPath_ = output / "saves" / file.path.filename();
            view->lastExportParent_ = output.parent_path();
            SetWindowTextW(view->file_, view->exportedCopyPath_.c_str());
            SetWindowTextW(view->output_, L"");
            view->load(tab ? tab - 1 : 0);
            SetWindowTextW(view->details_, L"Move complete. Viewing the exported copy.");
        };
        try {
            if (other != this) reopen(this, plan.files.front(), sourceTab);
            reopen(other, plan.files.back(), target.tab);
        } catch (const std::exception&) {
            throw std::runtime_error("Export completed. Open the edited copies from the new saves folder.");
        }
    }

    fs::path storageExportParent() const
    {
        if (!lastExportParent_.empty()) return lastExportParent_;
        const auto archiveParent = readPath(archive_).parent_path();
        return archiveParent.empty() ? loadedPath_.parent_path() : archiveParent;
    }

    void chooseStorageExportParent()
    {
        if (!pending_ && !canDeposit()) return;
        auto parent = chooseExportParent(window_, output_, L"BetterMule-storage-export", storageExportParent());
        if (!parent.empty()) lastExportParent_ = std::move(parent);
    }

    void deposit()
    {
        const auto tab = shared_ ? selectedSharedTab() : 0;
        const auto category = SendMessageW(stackCategory_, CB_GETCURSEL, 0, 0);
        const auto output = readPath(output_);
        if (output.empty() || fs::exists(output) || !fs::is_directory(fs::absolute(output).parent_path())) {
            throw std::runtime_error("Choose a new export folder inside an existing directory.");
        }
        if (!pending_) {
            const auto archive = readPath(archive_);
            if (!canDeposit() || !isArchivePath(archive)) {
                throw std::runtime_error("Choose a supported source and a .sqlite3, .sqlite, or .db archive.");
            }
            const auto& source = shared_ ? shared_->source : snapshot_->source;
            const auto& tables = shared_ ? shared_->tableDirectory : snapshot_->tableDirectory;
            const auto& bytes = shared_ ? shared_->bytes : snapshot_->bytes;
            if (readPath(file_) != source || readPath(tables_) != tables || readSave(source) != bytes) {
                throw std::runtime_error("Reload the storage preview before depositing. The source changed.");
            }
            std::vector<std::size_t> indices;
            for (const auto& tile : tiles_) {
                if (tile.marked) indices.push_back(tile.sourceIndex);
            }
            const auto stack = selectedStack();
            if (indices.empty() && !stack) return;
            const auto batch = stack
                ? depositSharedStack(archive, bytes, source.filename(), tab + 1, *stack + 1,
                                     readStackQuantity(), shared_->tables)
                : shared_
                ? depositSharedItems(archive, bytes, source.filename(), tab + 1, std::move(indices), &shared_->tables)
                : depositCharacterItems(archive, bytes, source.filename(), std::move(indices), &snapshot_->tables);
            pending_ = PendingDeposit{archive, batch.batch, batch.count};
            updateDepositControls();
        }

        fs::path newSave;
        try {
            const auto saved = readArchiveExport(pending_->archive, pending_->batch);
            newSave = output / "saves" / saved.filename;
            const std::array copies{SaveCopy{saved.filename, saved.character}};
            publishCopies(output, copies);
        } catch (const std::exception& error) {
            const auto message = L"Archive batch " + std::to_wstring(pending_->batch) +
                L" was stored. Retry export now or export later from Item history.\r\n" + wide(error.what());
            SetWindowTextW(details_, message.c_str());
            return;
        }
        const auto saved = std::move(*pending_);
        pending_.reset();
        updateDepositControls();
        exportedCopyPath_ = newSave;
        SetWindowTextW(file_, newSave.c_str());
        SetWindowTextW(output_, L"");
        load(tab, category);
        const auto message = std::to_wstring(saved.count) + L" saved to archive batch " + std::to_wstring(saved.batch) +
                             L".\r\nPreviewing the exported copy.";
        SetWindowTextW(details_, message.c_str());
        SendMessageW(archiveWindow_, archiveChanged, 0, reinterpret_cast<LPARAM>(&saved.archive));
    }

    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
        case WM_CREATE: create(); return 0;
        case WM_SIZE: layout(); return 0;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {scale(storageMinWidth), scale(storageMinHeight)};
            return 0;
        case WM_DPICHANGED: {
            updateFont();
            const auto& bounds = *reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(window_, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
                         bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            return 0;
        }
        case WM_COMMAND:
            hideTooltip();
            if (LOWORD(wParam) == loadCharacter) { load(); return 0; }
            if (LOWORD(wParam) == exportStorageReport) { writeStorageReport(); return 0; }
            if (LOWORD(wParam) == browseStorageOutput) { chooseStorageExportParent(); return 0; }
            if (LOWORD(wParam) == browseTables) { browseGameFolder(window_, tables_); return 0; }
            if (LOWORD(wParam) == browseSave) {
                const auto path = chooseFile(window_, L"D2R saves (*.d2s;*.d2i)\0*.d2s;*.d2i\0");
                if (!path.empty()) {
                    const StorageOpenRequest request{path};
                    SendMessageW(window_, openStorageFile, 0, reinterpret_cast<LPARAM>(&request));
                }
                return 0;
            }
            if (LOWORD(wParam) == loadArtwork) { applyArtwork(); return 0; }
            if (LOWORD(wParam) == characterViewChoice && HIWORD(wParam) == CBN_SELCHANGE) {
                changeCharacterView();
                return 0;
            }
            if (LOWORD(wParam) == weaponSetChoice && HIWORD(wParam) == CBN_SELCHANGE && view_ == View::equipment) {
                populateEquipment();
                return 0;
            }
            if (LOWORD(wParam) == corpseChoice && HIWORD(wParam) == CBN_SELCHANGE && view_ == View::corpses) {
                populateOtherEquipment();
                return 0;
            }
            if (LOWORD(wParam) == depositItems) { deposit(); return 0; }
            if (LOWORD(wParam) == moveItems) { moveSelected(); return 0; }
            if (LOWORD(wParam) == bulkSelect) { showBulkSelection(); return 0; }
            if (LOWORD(wParam) == previousStacks || LOWORD(wParam) == nextStacks) {
                turnStackPage(LOWORD(wParam) == nextStacks);
                return 0;
            }
            if (LOWORD(wParam) == fullStack) {
                if (const auto stack = selectedStack())
                    SetWindowTextW(quantity_, std::to_wstring(*stackRecords_[*stack].stackSize).c_str());
                return 0;
            }
            if (LOWORD(wParam) == clearMarks) { clearSelection(); return 0; }
            if (LOWORD(wParam) == stashTabChoice && HIWORD(wParam) == CBN_SELCHANGE) { showSharedTab(); return 0; }
            if (LOWORD(wParam) == stackCategoryChoice && HIWORD(wParam) == CBN_SELCHANGE && view_ == View::stacks) {
                showStacks();
                return 0;
            }
            break;
        case WM_DROPFILES: {
            const auto drop = reinterpret_cast<HDROP>(wParam);
            const auto count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
            const auto length = count == 1 ? DragQueryFileW(drop, 0, nullptr, 0) : 0;
            std::wstring path(static_cast<std::size_t>(length) + 1, L'\0');
            const auto copied = length ? DragQueryFileW(drop, 0, path.data(), length + 1) : 0;
            DragFinish(drop);
            if (pending_) throw std::runtime_error("Export the pending archive batch first.");
            if (!copied) throw std::runtime_error("Drop one save file at a time.");
            const fs::path file{path.c_str()};
            const StorageOpenRequest request{file};
            SendMessageW(window_, openStorageFile, 0, reinterpret_cast<LPARAM>(&request));
            return 0;
        }
        case openStorageFile: {
            if (pending_) throw std::runtime_error("Export the pending archive batch first.");
            const auto& request = *reinterpret_cast<const StorageOpenRequest*>(lParam);
            if (request.archiveExport) exportedCopyPath_ = request.file;
            SetWindowTextW(file_, request.file.c_str());
            load(request.preferredTab ? request.preferredTab - 1 : 0);
            return 0;
        }
        case storageMatches: {
            std::error_code error;
            return !loadedPath_.empty() && fs::equivalent(loadedPath_,
                *reinterpret_cast<const fs::path*>(lParam), error);
        }
        case storageWithdrawalDestination: {
            if (pending_ || loadedPath_.empty() || readPath(file_) != loadedPath_) return FALSE;
            auto& destination = *reinterpret_cast<StorageWithdrawalDestination*>(lParam);
            if (snapshot_ && snapshot_->version == 105) {
                destination = {loadedPath_, 0};
                return TRUE;
            }
            if (!shared_) return FALSE;
            const auto first = std::ranges::find_if(shared_->tabs, writableSharedTab);
            if (first == shared_->tabs.end()) return FALSE;
            const auto current = selectedSharedTab();
            const auto preferred = current < shared_->tabs.size() && writableSharedTab(shared_->tabs[current])
                ? current : static_cast<std::size_t>(first - shared_->tabs.begin());
            destination = {loadedPath_, preferred + 1};
            return TRUE;
        }
        case WM_NOTIFY: {
            const auto* change = reinterpret_cast<const NMLISTVIEW*>(lParam);
            if (change->hdr.hwndFrom == equipment_ && change->hdr.code == LVN_ITEMCHANGED) {
                if ((change->uNewState & LVIS_SELECTED) && !(change->uOldState & LVIS_SELECTED)) {
                    if (const auto* tile = equipmentTile(change->iItem)) {
                        auto detail = tile->detailText();
                        if (const auto* section = otherEquipment(); section && !section->partial.empty()) {
                            detail = section->partial + L"\r\n\r\n" + detail;
                        }
                        SetWindowTextW(details_, detail.c_str());
                    } else {
                        SetWindowTextW(details_, L"This equipment slot is empty.");
                    }
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            hideTooltip();
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const auto* tile = tileAt(point);
            if (tile && tile->depositable && canMove() && !pending_) {
                SetFocus(window_);
                SetCapture(window_);
                if (GetCapture() == window_) press_ = ItemPress{point, tile->sourceIndex};
            }
            return 0;
        }
        case WM_LBUTTONUP: releasePress({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}); return 0;
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE: cancelPress(); break;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) cancelPress();
            if (wParam == VK_NEXT || wParam == VK_PRIOR) turnStackPage(wParam == VK_NEXT);
            break;
        case WM_MOUSEWHEEL: {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(window_, &point);
            if (view_ == View::stacks && PtInRect(&stackGrid_.bounds, point)) {
                turnStackPage(GET_WHEEL_DELTA_WPARAM(wParam) < 0);
                return 0;
            }
            break;
        }
        case WM_RBUTTONUP:
            if (const auto* tile = tileAt({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}); tile && !pending_) {
                SetWindowTextW(details_, tile->detailText().c_str());
            }
            return 0;
        case WM_MOUSEMOVE: {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (dragging(point)) {
                const auto drop = dropAt(point);
                highlightDrop(drop);
                SetCursor(LoadCursorW(nullptr, drop ? IDC_HAND : IDC_NO));
            } else if (!press_) hover(window_, point);
            return 0;
        }
        case WM_MOUSELEAVE: hideTooltip(); return 0;
        case WM_TIMER:
            if (wParam == hoverTimer) showTooltip();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) { cancelPress(); hideTooltip(); }
            break;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: paint(); return 0;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    HWND window_{}, fileLabel_{}, file_{}, browse_{}, tablesLabel_{}, tables_{}, tablesBrowse_{}, load_{}, details_{},
         tabLabel_{}, tabChoice_{}, stackCategory_{}, archiveLabel_{}, archive_{}, outputLabel_{},
         output_{}, outputBrowse_{}, deposit_{}, clearMarks_{}, quantityLabel_{}, quantity_{}, artworkLabel_{}, artworkPath_{}, artworkApply_{},
         characterPageLabel_{}, characterPage_{}, weaponSetLabel_{}, weaponSet_{}, equipment_{}, detailsLabel_{},
         corpseLabel_{}, corpse_{};
    HWND bulk_{}, move_{}, report_{};
    HFONT font_{};
    ItemPopup tooltip_;
    HWND hoverControl_{};
    const Tile* hoverTile_ = nullptr;
    HWND archiveWindow_{};
    const fs::path initialTables_;
    const fs::path initialArchive_;
    bool owned_ = false;
    int cell_ = 1;
    std::array<POINT, heights.size()> origins_{};
    std::vector<Tile> tiles_;
    bool characterLoaded_ = false;
    std::vector<std::pair<unsigned, Tile>> equipmentItems_;
    std::vector<Tile> belt_;
    std::vector<EquipmentSection> corpses_;
    std::optional<EquipmentSection> mercenary_;
    std::wstring otherGearError_;
    fs::path loadedPath_, loadedInstallation_, exportedCopyPath_, lastExportParent_;
    std::optional<SharedPreview> shared_;
    std::optional<CharacterSnapshot> snapshot_;
    std::optional<PendingDeposit> pending_;
    std::vector<ItemRecord> stackRecords_;
    HWND stackBack_{}, stackNext_{}, stackPageLabel_{}, stackAll_{};
    StackGrid stackGrid_;
    std::size_t stackPage_ = 0, stackPages_ = 1;
    std::wstring stackSummary_;
    std::optional<ItemPress> press_;
    std::optional<unsigned> dropGrid_;
    View view_ = View::character;
    StorageArtwork artwork_;
    fs::path artworkDirectory_, artworkInstallation_;
};

} // namespace

HWND showStorageView(HWND owner, const fs::path& tables, const fs::path& archive)
{
    return CharacterView::open(owner, tables, archive);
}

} // namespace bettermule::desktop
