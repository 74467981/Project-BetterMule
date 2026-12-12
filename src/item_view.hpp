// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "desktop_ui.hpp"
#include "game_tables.hpp"
#include "items.hpp"
#include <array>

namespace bettermule::desktop {

inline constexpr std::array qualityNames{L"Unknown", L"Low", L"Normal", L"Superior", L"Magic",
    L"Set", L"Rare", L"Unique", L"Crafted", L"Tempered"};
inline constexpr std::array<COLORREF, qualityNames.size()> qualityColors{
    RGB(160, 174, 193), RGB(168, 175, 191), RGB(225, 233, 244), RGB(225, 233, 244), RGB(139, 169, 255),
    RGB(120, 213, 144), RGB(255, 215, 110), RGB(221, 175, 114), RGB(255, 160, 111), RGB(218, 172, 245)
};

struct ItemVisual {
    std::wstring name, code, sprite, artworkKey;
    std::optional<unsigned> variant;
    unsigned quality = 0;
    std::string namedArtKey;
    std::wstring summary, properties;
    std::wstring detailText() const;
};

ItemVisual describeItem(const ItemRecord& item, const GameTables& tables);
std::wstring propertyLabel(std::string_view key);
const NamedItem* resolveNamedItem(const ItemRecord& item, const GameTables& tables);

class ItemPopup {
public:
    ItemPopup() = default;
    ItemPopup(const ItemPopup&) = delete;
    ItemPopup& operator=(const ItemPopup&) = delete;
    ~ItemPopup();
    void show(HWND owner, POINT pointer, const ItemVisual& item);
    void hide();

private:
    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void paint(HWND window) const;
    HWND window_{};
    HFONT font_{}, titleFont_{};
    int padding_{}, titleHeight_{}, summaryHeight_{};
    COLORREF accent_{};
    std::wstring title_, summary_, properties_;
};

// Draw a complete invalid region into a bitmap before presenting it.
class BufferedPaint {
public:
    explicit BufferedPaint(HWND window);
    BufferedPaint(const BufferedPaint&) = delete;
    BufferedPaint& operator=(const BufferedPaint&) = delete;
    ~BufferedPaint();
    HDC dc() const { return bitmap_ ? buffer_ : target_; }
    RECT clip() const { return state_.rcPaint; }

private:
    HWND window_{};
    PAINTSTRUCT state_{};
    HDC target_{}, buffer_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_{};
};

} // namespace bettermule::desktop
