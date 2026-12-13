// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "desktop_ui.hpp"
#include "save_format.hpp"
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cwctype>
#include <functional>
#include <optional>
#include <vector>

namespace bettermule::desktop {

struct CollectionScope {
    const wchar_t* label;
    std::optional<CharacterProfile> profile;

    bool includes(CharacterProfile item) const
    {
        return !profile || (item.era == profile->era && item.hardcore == profile->hardcore);
    }
};

inline constexpr std::array collectionScopes{
    CollectionScope{L"All profiles", std::nullopt},
    CollectionScope{L"Warlock · Softcore", CharacterProfile{3, false}},
    CollectionScope{L"Warlock · Hardcore", CharacterProfile{3, true}},
    CollectionScope{L"Expansion · Softcore", CharacterProfile{2, false}},
    CollectionScope{L"Expansion · Hardcore", CharacterProfile{2, true}},
};

struct CollectionItem {
    std::wstring name, set, code;
    unsigned quality = 0;
    bool catalog = false;
    std::vector<std::size_t> ids;
};

struct CollectionDialog {
    static constexpr int resource = 310, exportText = 316;
    static constexpr int summary = 311, query = 312, status = 313, kind = 314, list = 315, detail = 317;
    static constexpr int showCopies = 318, profile = 319;
    const std::vector<CollectionItem>& items;
    std::size_t unidentified;
    std::size_t scope;
    std::function<std::size_t(std::size_t)> loadScope;
    std::vector<std::size_t> shown;
    std::function<void(HWND)> exportReport;
    std::optional<std::size_t> chosen;

    static std::wstring lower(std::wstring text)
    {
        std::ranges::transform(text, text.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
        return text;
    }

    void start(HWND dialog)
    {
        const auto combo = [&](int id, const auto& labels) {
            const auto control = GetDlgItem(dialog, id);
            for (const auto label : labels) SendMessageW(control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
            SendMessageW(control, CB_SETCURSEL, 0, 0);
        };
        combo(status, std::array{L"All statuses", L"Owned", L"Missing"});
        combo(kind, std::array{L"All types", L"Unique items", L"Set items"});
        const auto profiles = GetDlgItem(dialog, profile);
        for (const auto& entry : collectionScopes)
            SendMessageW(profiles, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.label));
        SendMessageW(profiles, CB_SETCURSEL, scope, 0);
        const auto contents = GetDlgItem(dialog, list);
        ListView_SetExtendedListViewStyle(contents, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        constexpr std::array labels{L"Item", L"Set", L"Status", L"Copies"};
        constexpr std::array widths{184, 128, 62, 42};
        for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
            RECT width{0, 0, widths[i], 0};
            MapDialogRect(dialog, &width);
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT | LVCF_WIDTH;
            column.pszText = const_cast<wchar_t*>(labels[i]);
            column.cx = width.right;
            ListView_InsertColumn(contents, i, &column);
        }
        updateSummary(dialog);
        refresh(dialog);
    }

    void updateSummary(HWND dialog) const
    {
        std::wstring stats;
        for (const auto quality : {7u, 5u}) {
            std::size_t owned = 0, total = 0;
            for (const auto& item : items) {
                if (!item.catalog || item.quality != quality) continue;
                ++total;
                if (!item.ids.empty()) ++owned;
            }
            if (!stats.empty()) stats += L"    ·    ";
            stats += quality == 7 ? L"Unique items  " : L"Set pieces  ";
            stats += total ? std::to_wstring(owned) + L" / " + std::to_wstring(total) : L"Catalog unavailable";
        }
        if (unidentified) stats += L"    ·    Unidentified records  " + std::to_wstring(unidentified);
        SetDlgItemTextW(dialog, summary, stats.c_str());
    }

    void refresh(HWND dialog)
    {
        const auto search = lower(readText(GetDlgItem(dialog, query)));
        const auto statusFilter = SendDlgItemMessageW(dialog, status, CB_GETCURSEL, 0, 0);
        const auto typeFilter = SendDlgItemMessageW(dialog, kind, CB_GETCURSEL, 0, 0);
        const auto contents = GetDlgItem(dialog, list);
        SendMessageW(contents, WM_SETREDRAW, FALSE, 0);
        shown.clear();
        ListView_DeleteAllItems(contents);
        for (std::size_t index = 0; index < items.size(); ++index) {
            const auto& item = items[index];
            const bool owned = !item.ids.empty();
            if ((statusFilter == 1 && !owned) || (statusFilter == 2 && owned) ||
                (typeFilter == 1 && item.quality != 7) || (typeFilter == 2 && item.quality != 5)) continue;
            if (!search.empty() && lower(item.name).find(search) == search.npos &&
                lower(item.set).find(search) == search.npos && lower(item.code).find(search) == search.npos) continue;
            LVITEMW row{};
            row.mask = LVIF_TEXT;
            row.iItem = static_cast<int>(shown.size());
            row.pszText = const_cast<wchar_t*>(item.name.c_str());
            const auto inserted = ListView_InsertItem(contents, &row);
            if (inserted < 0) continue;
            shown.push_back(index);
            auto state = owned ? std::wstring{L"Owned"} : std::wstring{L"Missing"};
            const auto count = std::to_wstring(item.ids.size());
            ListView_SetItemText(contents, inserted, 1, const_cast<wchar_t*>(item.set.c_str()));
            ListView_SetItemText(contents, inserted, 2, state.data());
            ListView_SetItemText(contents, inserted, 3, const_cast<wchar_t*>(count.c_str()));
        }
        SendMessageW(contents, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(contents, nullptr, TRUE);
        EnableWindow(GetDlgItem(dialog, showCopies), FALSE);
        const auto note = std::to_wstring(shown.size()) + (shown.size() == 1 ? L" matching entry" : L" matching entries");
        SetDlgItemTextW(dialog, detail, note.c_str());
    }

    void showItem(HWND dialog, int row) const
    {
        if (row < 0 || static_cast<std::size_t>(row) >= shown.size()) {
            EnableWindow(GetDlgItem(dialog, showCopies), FALSE);
            return;
        }
        const auto& item = items[shown[row]];
        EnableWindow(GetDlgItem(dialog, showCopies), !item.ids.empty());
        if (item.ids.empty()) {
            SetDlgItemTextW(dialog, detail, L"No identified copy in this profile selection.");
            return;
        }
        std::wstring ids = L"Archive IDs";
        for (const auto id : item.ids) ids += L"  #" + std::to_wstring(id);
        SetDlgItemTextW(dialog, detail, ids.c_str());
    }

    void chooseCopies(HWND dialog)
    {
        const auto row = ListView_GetNextItem(GetDlgItem(dialog, list), -1, LVNI_SELECTED);
        if (row < 0 || static_cast<std::size_t>(row) >= shown.size() || items[shown[row]].ids.empty()) return;
        chosen = shown[row];
        EndDialog(dialog, showCopies);
    }

    static INT_PTR CALLBACK procedure(HWND dialog, UINT message, WPARAM w, LPARAM l)
    {
        if (message == WM_INITDIALOG) SetWindowLongPtrW(dialog, DWLP_USER, l);
        auto* state = reinterpret_cast<CollectionDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (!state) return FALSE;
        try {
            if (message == WM_INITDIALOG) {
                state->start(dialog);
                return TRUE;
            }
            if (message == WM_COMMAND) {
                const auto id = LOWORD(w);
                if (id == IDCANCEL) {
                    EndDialog(dialog, id);
                    return TRUE;
                }
                if (id == showCopies) {
                    state->chooseCopies(dialog);
                    return TRUE;
                }
                if (id == exportText) {
                    try {
                        if (state->exportReport) state->exportReport(dialog);
                    } catch (const std::exception& error) {
                        MessageBoxW(dialog, wide(error.what()).c_str(), L"Collection report", MB_OK | MB_ICONERROR);
                    }
                    return TRUE;
                }
                if (id == profile && HIWORD(w) == CBN_SELCHANGE) {
                    const auto selected = SendDlgItemMessageW(dialog, profile, CB_GETCURSEL, 0, 0);
                    if (selected >= 0 && static_cast<std::size_t>(selected) < collectionScopes.size()) {
                        state->scope = static_cast<std::size_t>(selected);
                        state->unidentified = state->loadScope(state->scope);
                        state->updateSummary(dialog);
                        state->refresh(dialog);
                    }
                    return TRUE;
                }
                if ((id == query && HIWORD(w) == EN_CHANGE) ||
                    ((id == status || id == kind) && HIWORD(w) == CBN_SELCHANGE)) {
                    state->refresh(dialog);
                    return TRUE;
                }
            }
            if (message == WM_NOTIFY && w == list) {
                const auto* header = reinterpret_cast<const NMHDR*>(l);
                if (header->code == LVN_ITEMCHANGED) {
                    const auto* selection = reinterpret_cast<const NMLISTVIEW*>(l);
                    if ((selection->uNewState & LVIS_SELECTED) && !(selection->uOldState & LVIS_SELECTED))
                        state->showItem(dialog, selection->iItem);
                    else if ((selection->uOldState & LVIS_SELECTED) && !(selection->uNewState & LVIS_SELECTED))
                        state->showItem(dialog, ListView_GetNextItem(GetDlgItem(dialog, list), -1, LVNI_SELECTED));
                } else if (header->code == NM_DBLCLK && reinterpret_cast<const NMITEMACTIVATE*>(l)->iItem >= 0) {
                    state->chooseCopies(dialog);
                } else if (header->code == NM_CUSTOMDRAW) {
                    auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(l);
                    if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
                        SetWindowLongPtrW(dialog, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW);
                        return TRUE;
                    }
                    const auto index = draw->nmcd.dwItemSpec;
                    if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT && index < state->shown.size() &&
                        !(draw->nmcd.uItemState & CDIS_SELECTED)) {
                        const auto& item = state->items[state->shown[index]];
                        const auto background = GetSysColor(COLOR_WINDOW);
                        if (GetRValue(background) + GetGValue(background) + GetBValue(background) > 500) {
                            draw->clrText = item.ids.empty() ? RGB(137, 65, 24) : RGB(21, 105, 74);
                            SetWindowLongPtrW(dialog, DWLP_MSGRESULT, CDRF_NEWFONT);
                            return TRUE;
                        }
                    }
                }
            }
        } catch (const std::exception&) {
            EndDialog(dialog, -1);
            return TRUE;
        }
        return FALSE;
    }
};

} // namespace bettermule::desktop
