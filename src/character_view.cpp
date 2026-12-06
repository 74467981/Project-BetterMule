// SPDX-License-Identifier: GPL-3.0-or-later

#define NOMINMAX
#include "desktop_ui.hpp"
#include "game_tables.hpp"
#include "save_format.hpp"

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
constexpr std::array heights{4, 10};
constexpr std::array qualityNames{L"Unknown", L"Low", L"Normal", L"Superior", L"Magic",
                                  L"Set", L"Rare", L"Unique", L"Crafted", L"Tempered"};
constexpr std::array<COLORREF, 10> qualityFill{
    RGB(230, 233, 239), RGB(230, 233, 239), RGB(218, 227, 238), RGB(218, 227, 238),
    RGB(205, 222, 251), RGB(204, 235, 217), RGB(248, 234, 176), RGB(241, 220, 184),
    RGB(252, 216, 193), RGB(228, 218, 243)
};

struct Tile {
    std::wstring name;
    std::wstring code;
    std::wstring details;
    unsigned grid, x, y, width, height, quality;
};

std::vector<Tile> readTiles(const fs::path& character, const fs::path& tableDirectory)
{
    const auto tables = GameTables::fromDirectory(tableDirectory);
    const auto bytes = readSave(character);
    offlineCharacterProfile(bytes);
    const auto records = readCharacterItems(bytes, 105, &tables);
    if (!records.stoppedAt.empty()) {
        throw std::runtime_error("Cannot display an incomplete item list (" + std::string{records.stoppedAt} + ")");
    }

    std::vector<Tile> result;
    std::array<std::array<bool, 100>, heights.size()> occupied{};
    for (std::size_t index = 0; index < records.items.size(); ++index) {
        const auto& item = records.items[index];
        if (item.mode != 0 || (item.page != 1 && item.page != 5)) continue;
        const unsigned grid = item.page == 1 ? 0u : 1u;
        const auto layout = tables.item(item.code);
        const auto size = layout ? layout->size : ItemSize{};
        if (size.width == 0 || size.height == 0 || item.x + size.width > 10 ||
            item.y + size.height > static_cast<unsigned>(heights[grid])) {
            throw std::runtime_error("Item outside its storage grid: " + item.code);
        }
        for (auto y = item.y; y < item.y + size.height; ++y) {
            for (auto x = item.x; x < item.x + size.width; ++x) {
                auto& used = occupied[grid][y * 10 + x];
                if (used) throw std::runtime_error("Overlapping items in the character storage");
                used = true;
            }
        }
        const auto quality = item.quality < qualityNames.size() ? item.quality : 0u;
        const auto name = wide(tables.itemName(item.code));
        auto detail = name + L" (" + wide(item.code) + L")\r\n" + qualityNames[quality] +
            L"  ·  Item level " + std::to_wstring(item.level) + L"  ·  " +
            std::to_wstring(size.width) + L" × " + std::to_wstring(size.height) + L" cells\r\n" +
            L"Source item " + std::to_wstring(index + 1);
        if (!item.socketedItems.empty()) {
            detail += L"\r\nSocket contents";
            for (const auto& socket : item.socketedItems) {
                detail += L"  " + wide(tables.itemName(socket.code));
            }
        }
        result.push_back({name, wide(item.code), std::move(detail), grid, item.x, item.y,
                          size.width, size.height, quality});
    }
    return result;
}

class CharacterView {
public:
    explicit CharacterView(fs::path tables) : initialTables_(std::move(tables)) {}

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
            if (self->owned_) delete self;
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

    static HWND open(HWND owner, const fs::path& tables)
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
        auto view = std::make_unique<CharacterView>(tables);
        const auto dpi = GetDpiForWindow(owner);
        const auto window = CreateWindowExW(WS_EX_CONTROLPARENT, windowClass, L"BetterMule · Character storage",
                                            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                            CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(940, dpi, 96), MulDiv(680, dpi, 96),
                                            nullptr, nullptr, instance, view.get());
        if (!window) throw std::runtime_error("Cannot open the character view");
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
        fileLabel_ = control(L"STATIC", L"Character save", SS_LEFT);
        file_ = control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 202, WS_EX_CLIENTEDGE);
        tablesLabel_ = control(L"STATIC", L"Game tables folder", SS_LEFT);
        tables_ = control(L"EDIT", initialTables_.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 203, WS_EX_CLIENTEDGE);
        load_ = control(L"BUTTON", L"Load preview", WS_TABSTOP | BS_PUSHBUTTON, loadCharacter);
        details_ = control(L"STATIC", L"Load an offline v105 character save to preview its storage.", SS_NOPREFIX);
        DragAcceptFiles(window_, TRUE);
        updateFont();
    }

    void updateFont()
    {
        const auto font = CreateFontW(-scale(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
        for (const auto child : {fileLabel_, file_, tablesLabel_, tables_, load_, details_}) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        if (font_) DeleteObject(font_);
        font_ = font;
    }

    void layout()
    {
        RECT area{};
        GetClientRect(window_, &area);
        const int right = static_cast<int>(area.right) - scale(20);
        const int left = scale(20);
        const int fieldLeft = scale(170);
        const auto place = [](HWND child, int x, int y, int width, int height) {
            MoveWindow(child, x, y, std::max(0, width), std::max(0, height), TRUE);
        };
        place(fileLabel_, left, scale(23), scale(144), scale(26));
        place(file_, fieldLeft, scale(16), right - fieldLeft - scale(135), scale(31));
        place(load_, right - scale(126), scale(16), scale(126), scale(31));
        place(tablesLabel_, left, scale(62), scale(144), scale(26));
        place(tables_, fieldLeft, scale(55), right - fieldLeft, scale(31));
        const int top = scale(128);
        cell_ = std::max(1, std::min({(right - left - scale(25)) / 20,
                                     (static_cast<int>(area.bottom) - top - scale(22)) / 10, scale(45)}));
        origins_ = {{{left, top}, {left + 10 * cell_ + scale(25), top}}};
        place(details_, left, top + 4 * cell_ + scale(18), 10 * cell_,
              static_cast<int>(area.bottom) - top - 4 * cell_ - scale(38));
        InvalidateRect(window_, nullptr, TRUE);
    }

    RECT tileBounds(const Tile& tile) const
    {
        const auto origin = origins_[tile.grid];
        const auto left = origin.x + static_cast<int>(tile.x) * cell_;
        const auto top = origin.y + static_cast<int>(tile.y) * cell_;
        return {left, top, left + static_cast<int>(tile.width) * cell_,
                top + static_cast<int>(tile.height) * cell_};
    }

    void paint()
    {
        PAINTSTRUCT state{};
        const auto dc = BeginPaint(window_, &state);
        const auto oldFont = SelectObject(dc, font_);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        for (std::size_t grid = 0; grid < heights.size(); ++grid) {
            const auto origin = origins_[grid];
            RECT label{origin.x, origin.y - scale(27), origin.x + 10 * cell_, origin.y};
            DrawTextW(dc, grid == 0 ? L"Inventory" : L"Personal stash", -1, &label, DT_LEFT | DT_NOPREFIX);
            for (int y = 0; y < heights[grid]; ++y) {
                for (int x = 0; x < 10; ++x) {
                    RECT cell{origin.x + x * cell_, origin.y + y * cell_,
                              origin.x + (x + 1) * cell_, origin.y + (y + 1) * cell_};
                    FillRect(dc, &cell, GetSysColorBrush(COLOR_WINDOW));
                    FrameRect(dc, &cell, GetSysColorBrush(COLOR_3DSHADOW));
                }
            }
        }
        for (std::size_t index = 0; index < tiles_.size(); ++index) {
            const auto& tile = tiles_[index];
            auto bounds = tileBounds(tile);
            InflateRect(&bounds, -1, -1);
            const auto brush = CreateSolidBrush(qualityFill[tile.quality]);
            FillRect(dc, &bounds, brush);
            DeleteObject(brush);
            FrameRect(dc, &bounds, GetSysColorBrush(index == selected_ ? COLOR_HIGHLIGHT : COLOR_3DSHADOW));
            InflateRect(&bounds, -2, -2);
            if (index == selected_) {
                FrameRect(dc, &bounds, GetSysColorBrush(COLOR_HIGHLIGHT));
            }
            const auto& text = tile.width > 1 ? tile.name : tile.code;
            SetTextColor(dc, RGB(26, 34, 50));
            DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &bounds,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        SelectObject(dc, oldFont);
        EndPaint(window_, &state);
    }

    void load()
    {
        const auto file = readPath(file_);
        const auto tables = readPath(tables_);
        if (file.empty() || tables.empty()) {
            throw std::runtime_error("Enter the character save and the D2R game tables folder.");
        }
        auto extension = file.extension().wstring();
        if (_wcsicmp(extension.c_str(), L".d2s")) {
            throw std::runtime_error("Choose a character save ending in .d2s.");
        }
        tiles_ = readTiles(file, tables);
        selected_ = tiles_.size();
        const auto message = std::to_wstring(tiles_.size()) + L" stored items\r\nSelect an item to inspect it.";
        SetWindowTextW(details_, message.c_str());
        InvalidateRect(window_, nullptr, TRUE);
    }

    void select(POINT point)
    {
        for (std::size_t index = 0; index < tiles_.size(); ++index) {
            const auto box = tileBounds(tiles_[index]);
            if (PtInRect(&box, point)) {
                selected_ = index;
                SetWindowTextW(details_, tiles_[index].details.c_str());
                InvalidateRect(window_, nullptr, TRUE);
                return;
            }
        }
    }

    LRESULT handle(UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
        case WM_CREATE: create(); return 0;
        case WM_SIZE: layout(); return 0;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {scale(740), scale(560)};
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
            if (LOWORD(wParam) == loadCharacter) { load(); return 0; }
            break;
        case WM_DROPFILES: {
            const auto drop = reinterpret_cast<HDROP>(wParam);
            const auto count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
            const auto length = count == 1 ? DragQueryFileW(drop, 0, nullptr, 0) : 0;
            std::wstring path(static_cast<std::size_t>(length) + 1, L'\0');
            const auto copied = length ? DragQueryFileW(drop, 0, path.data(), length + 1) : 0;
            DragFinish(drop);
            if (!copied) throw std::runtime_error("Drop one character save at a time.");
            SetWindowTextW(file_, path.c_str());
            if (!readPath(tables_).empty()) load();
            return 0;
        }
        case WM_LBUTTONDOWN:
            select({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            return 0;
        case WM_PAINT: paint(); return 0;
        }
        return DefWindowProcW(window_, message, wParam, lParam);
    }

    HWND window_{}, fileLabel_{}, file_{}, tablesLabel_{}, tables_{}, load_{}, details_{};
    HFONT font_{};
    const fs::path initialTables_;
    bool owned_ = false;
    int cell_ = 1;
    std::array<POINT, heights.size()> origins_{};
    std::vector<Tile> tiles_;
    std::size_t selected_ = 0;
};

} // namespace

HWND showCharacterView(HWND owner, const fs::path& tables)
{
    return CharacterView::open(owner, tables);
}

} // namespace bettermule::desktop
