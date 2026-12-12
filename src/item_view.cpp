// SPDX-License-Identifier: GPL-3.0-or-later

#define NOMINMAX
#include "item_view.hpp"
#include <algorithm>
#include <cwctype>

namespace bettermule::desktop {
namespace {

constexpr auto popupClass = L"BetterMuleItemPopup";
constexpr COLORREF background = RGB(22, 28, 38);
constexpr COLORREF secondaryText = RGB(178, 191, 212);
constexpr COLORREF propertyText = RGB(207, 220, 247);
constexpr UINT textStyle = DT_NOPREFIX | DT_WORDBREAK;

void appendLine(std::wstring& text, const std::wstring& line)
{
    if (!text.empty()) text += L"\r\n";
    text += line;
}

} // namespace

std::wstring propertyLabel(std::string_view name)
{
    if (name == "item_level") return L"Item level";
    if (name == "sockets") return L"Total sockets";
    if (name == "item_magicbonus") return L"Magic find (%)";
    if (name == "item_goldbonus") return L"Extra gold (%)";
    if (name == "item_fastercastrate") return L"Faster cast rate (%)";
    if (name == "item_fasterattackrate") return L"Increased attack speed (%)";
    if (name == "item_fastergethitrate") return L"Faster hit recovery (%)";
    if (name == "item_fastermovevelocity") return L"Faster run/walk (%)";
    if (name == "item_fasterblockrate") return L"Faster block rate (%)";
    if (name == "item_crushingblow") return L"Crushing blow (%)";
    if (name == "item_deadlystrike") return L"Deadly strike (%)";
    if (name == "item_openwounds") return L"Open wounds (%)";
    if (name == "item_armor_percent") return L"Enhanced defense (%)";
    if (name == "armorclass") return L"Defense bonus";
    if (name == "tohit") return L"Attack rating";
    if (name == "lifedrainmindam") return L"Life stolen per hit (%)";
    if (name == "manadrainmindam") return L"Mana stolen per hit (%)";
    if (name == "magicdamagereduction" || name == "magic_damage_reduction") return L"Magic damage reduced";
    if (name == "normal_damage_reduction") return L"Damage reduced";
    if (name == "damageresist") return L"Damage reduced (%)";
    if (name == "mindamage") return L"Minimum damage";
    if (name == "maxdamage") return L"Maximum damage";
    if (name == "maxhp") return L"Life";
    if (name == "maxmana") return L"Mana";
    if (name == "maxstamina") return L"Stamina";
    if (name == "item_maxmana_percent") return L"Maximum mana (%)";
    if (name == "item_maxhp_percent") return L"Maximum life (%)";
    if (name == "item_allskills") return L"All skills";
    if (name == "item_addclassskills") return L"Class skills";
    if (name == "item_addskill_tab") return L"Skill tree bonus";
    if (name == "item_singleskill") return L"Single skill bonus";
    if (name == "lightmindam") return L"Minimum lightning damage";
    if (name == "lightmaxdam") return L"Maximum lightning damage";
    if (name == "poisonresist") return L"Poison resistance (%)";
    if (name == "fireresist") return L"Fire resistance (%)";
    if (name == "coldresist") return L"Cold resistance (%)";
    if (name == "lightresist") return L"Lightning resistance (%)";
    if (name.starts_with("item_")) name.remove_prefix(5);
    auto label = wide(name);
    std::ranges::replace(label, L'_', L' ');
    if (!label.empty()) label.front() = static_cast<wchar_t>(std::towupper(label.front()));
    return label;
}

ItemVisual describeItem(const ItemRecord& item, const GameTables& tables)
{
    ItemVisual view;
    view.name = wide(tables.itemName(item.code));
    view.code = wide(item.code);
    view.sprite = wide(tables.inventoryImage(item.code));
    view.variant = item.graphicVariant;
    view.artworkKey = view.variant ? view.code + L":" + std::to_wstring(*view.variant) : view.code;
    view.quality = item.quality < qualityNames.size() ? item.quality : 0;
    view.summary = qualityNames[view.quality] + std::wstring{L"  ·  Item level "} + std::to_wstring(item.level);
    if (const auto* named = resolveNamedItem(item, tables)) {
        const auto base = view.name;
        view.name = wide(named->name);
        view.summary = base + L"\r\n" + view.summary;
        if (!named->set.empty()) appendLine(view.summary, wide(named->set));
        if (named->requiredLevel) appendLine(view.summary, L"Required level  " + std::to_wstring(named->requiredLevel));
        for (const unsigned char ch : named->key) {
            if (ch >= 'A' && ch <= 'Z') view.namedArtKey += static_cast<char>(ch - 'A' + 'a');
            else if (ch == ' ') view.namedArtKey += '_';
            else if (ch != '\'') view.namedArtKey += static_cast<char>(ch);
        }
        view.artworkKey += L":" + std::to_wstring(view.quality) + L":" + std::to_wstring(*item.namedItemId);
    }
    if (item.defense) appendLine(view.properties, L"Defense  " + std::to_wstring(*item.defense));
    if (item.maxDurability) appendLine(view.properties, L"Durability  " + std::to_wstring(item.durability.value_or(0)) +
                                                       L" / " + std::to_wstring(*item.maxDurability));
    if (item.quantity) appendLine(view.properties, L"Quantity  " + std::to_wstring(*item.quantity));
    if (item.sockets) appendLine(view.properties, L"Sockets  " + std::to_wstring(item.socketedItems.size()) +
                                                 L" / " + std::to_wstring(*item.sockets) + L" occupied");
    if (!item.socketedItems.empty()) {
        std::wstring sockets = L"Socket contents";
        for (const auto& socket : item.socketedItems) sockets += L"  " + wide(tables.itemName(socket.code));
        appendLine(view.properties, sockets);
    }
    for (const auto& stat : item.stats) {
        const auto value = displayedStatValue(stat, tables);
        auto line = propertyLabel(statKey(stat.id, tables));
        const bool percent = line.ends_with(L" (%)");
        if (percent) line.resize(line.size() - 4);
        line += L"  " + std::to_wstring(value) + (percent ? L"%" : L"");
        if (stat.layer) line += L"  (layer " + std::to_wstring(stat.layer) + L")";
        if (stat.group == 6) line += L"  ·  Runeword";
        else if (stat.group != 0) line += L"  ·  Set bonus";
        appendLine(view.properties, line);
    }
    return view;
}

const NamedItem* resolveNamedItem(const ItemRecord& item, const GameTables& tables)
{
    return item.namedItemId ? tables.namedItem(item.quality, *item.namedItemId, item.code) : nullptr;
}

std::wstring ItemVisual::detailText() const
{
    return name + L" (" + code + L")\r\n" + summary +
        (properties.empty() ? L"" : L"\r\n\r\n" + properties);
}

ItemPopup::~ItemPopup()
{
    if (window_) DestroyWindow(window_);
    if (font_) DeleteObject(font_);
    if (titleFont_) DeleteObject(titleFont_);
}

void ItemPopup::hide()
{
    if (window_ && IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
}

void ItemPopup::show(HWND owner, POINT pointer, const ItemVisual& item)
{
    if (!window_) {
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW type{};
        type.hInstance = instance;
        type.lpfnWndProc = dispatch;
        type.lpszClassName = popupClass;
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
            popupClass, L"Item details", WS_POPUP, 0, 0, 0, 0, owner, nullptr, instance, this);
        if (!window_) return;
    }
    const auto scale = [dpi = GetDpiForWindow(owner)](int value) { return MulDiv(value, dpi, 96); };
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    if (!GetMonitorInfoW(MonitorFromPoint(pointer, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const auto area = monitor.rcWork;
    if (font_) DeleteObject(font_);
    if (titleFont_) DeleteObject(titleFont_);
    font_ = CreateFontW(-scale(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
    titleFont_ = CreateFontW(-scale(17), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
    padding_ = scale(14);
    accent_ = qualityColors[item.quality];
    title_ = item.name;
    summary_ = item.summary;
    properties_ = item.properties;
    const auto width = std::min<LONG>(scale(290), area.right - area.left);
    const auto dc = GetDC(window_);
    if (!dc) return;
    const auto previous = SelectObject(dc, titleFont_);
    const auto measure = [&](const std::wstring& text) {
        RECT rect{0, 0, width - 2 * padding_, 0};
        return DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, textStyle | DT_CALCRECT);
    };
    titleHeight_ = measure(title_);
    SelectObject(dc, font_);
    summaryHeight_ = measure(summary_);
    const int body = measure(properties_);
    SelectObject(dc, previous);
    ReleaseDC(window_, dc);
    const auto height = std::min<LONG>(titleHeight_ + summaryHeight_ + body + (body ? 4 : 3) * padding_,
                                      area.bottom - area.top);
    const int offset = scale(16);
    const auto x = pointer.x + offset + width <= area.right ? pointer.x + offset : pointer.x - offset - width;
    const auto y = pointer.y + offset + height <= area.bottom ? pointer.y + offset : pointer.y - offset - height;
    SetWindowPos(window_, HWND_TOPMOST, std::clamp(x, area.left, area.right - width),
        std::clamp(y, area.top, area.bottom - height), width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(window_, nullptr, FALSE);
    UpdateWindow(window_);
}

LRESULT CALLBACK ItemPopup::dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<ItemPopup*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCDESTROY && self) self->window_ = nullptr;
    if (message == WM_PAINT && self) { self->paint(window); return 0; }
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;
    return DefWindowProcW(window, message, wParam, lParam);
}

void ItemPopup::paint(HWND window) const
{
    const BufferedPaint paint(window);
    const auto dc = paint.dc();
    RECT area{};
    GetClientRect(window, &area);
    SetDCBrushColor(dc, background);
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetDCBrushColor(dc, accent_);
    RECT stripe{0, 0, area.right, std::max(2, padding_ / 4)};
    FillRect(dc, &stripe, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetBkMode(dc, TRANSPARENT);
    const auto previous = SelectObject(dc, titleFont_);
    RECT text{padding_, padding_, area.right - padding_, area.bottom - padding_};
    SetTextColor(dc, accent_);
    DrawTextW(dc, title_.c_str(), -1, &text, textStyle);
    SelectObject(dc, font_);
    text.top += titleHeight_ + padding_ / 2;
    SetTextColor(dc, secondaryText);
    DrawTextW(dc, summary_.c_str(), -1, &text, textStyle);
    text.top += summaryHeight_ + padding_;
    SetTextColor(dc, propertyText);
    DrawTextW(dc, properties_.c_str(), -1, &text, textStyle);
    SelectObject(dc, previous);
}

BufferedPaint::BufferedPaint(HWND window) : window_(window), target_(BeginPaint(window, &state_))
{
    const auto rect = clip();
    if (rect.left >= rect.right || rect.top >= rect.bottom) return;
    buffer_ = CreateCompatibleDC(target_);
    if (!buffer_) return;
    bitmap_ = CreateCompatibleBitmap(target_, rect.right - rect.left, rect.bottom - rect.top);
    if (!bitmap_) return;
    previous_ = SelectObject(buffer_, bitmap_);
    SetViewportOrgEx(buffer_, -rect.left, -rect.top, nullptr);
}

BufferedPaint::~BufferedPaint()
{
    if (bitmap_) {
        const auto rect = clip();
        BitBlt(target_, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
               buffer_, rect.left, rect.top, SRCCOPY);
        SelectObject(buffer_, previous_);
        DeleteObject(bitmap_);
    }
    if (buffer_) DeleteDC(buffer_);
    EndPaint(window_, &state_);
}

} // namespace bettermule::desktop
