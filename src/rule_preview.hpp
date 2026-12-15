// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "archive.hpp"
#include "item_view.hpp"
#include <algorithm>
#include <commctrl.h>

namespace bettermule::desktop {

struct RulePreviewDialog {
    static constexpr int resource = 320, categories = 321, groups = 322, total = 323, changes = 324, overall = 325,
                         view = 326, openRelated = 327;
    enum View { draft, incoming, outgoing };
    const ArchiveRulePreview& data;
    const GameTables* tables;

    void start(HWND dialog) const
    {
        const auto list = GetDlgItem(dialog, categories);
        for (const auto& category : data.categories) {
            const auto current = category.count - category.incoming + category.outgoing;
            auto label = wide(category.name) + L" (";
            if (current != category.count) label += std::to_wstring(current) + L" → ";
            label += std::to_wstring(category.count) + L")";
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(list, LB_SETCURSEL, 0, 0);
        for (const auto label : {L"Draft contents", L"Incoming by source", L"Outgoing by destination"}) {
            SendDlgItemMessageW(dialog, view, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        SendDlgItemMessageW(dialog, view, CB_SETCURSEL, draft, 0);
        const auto movement = data.moved == 1 ? L"1 item would change category" :
            std::to_wstring(data.moved) + L" items would change category";
        SetDlgItemTextW(dialog, overall, movement.c_str());
        const auto contents = GetDlgItem(dialog, groups);
        ListView_SetExtendedListViewStyle(contents, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        constexpr std::array labels{L"Base item", L"Code", L"Quality", L"Count", L"Moving in"};
        constexpr std::array widths{110, 36, 52, 40, 55};
        for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
            RECT width{0, 0, widths[i], 0};
            MapDialogRect(dialog, &width);
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT | LVCF_WIDTH;
            column.pszText = const_cast<wchar_t*>(labels[i]);
            column.cx = width.right;
            ListView_InsertColumn(contents, i, &column);
        }
        refresh(dialog);
    }

    void refresh(HWND dialog) const
    {
        const auto selected = static_cast<std::size_t>(SendDlgItemMessageW(dialog, categories, LB_GETCURSEL, 0, 0));
        if (selected >= data.categories.size()) return;
        const auto& category = data.categories[selected];
        const auto contents = GetDlgItem(dialog, groups);
        const auto mode = SendDlgItemMessageW(dialog, view, CB_GETCURSEL, 0, 0);
        const auto heading = mode == incoming ? L"From category" : mode == outgoing ? L"To category" : L"Moving in";
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT;
        column.pszText = const_cast<wchar_t*>(heading);
        ListView_SetColumn(contents, 4, &column);
        RECT width{0, 0, mode == draft ? 110 : 92, 0};
        MapDialogRect(dialog, &width);
        ListView_SetColumnWidth(contents, 0, width.right);
        width.right = mode == draft ? 55 : 73;
        MapDialogRect(dialog, &width);
        ListView_SetColumnWidth(contents, 4, width.right);
        SendMessageW(contents, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(contents);
        const auto addRow = [&](const std::string& code, unsigned quality, std::size_t count, std::wstring detail,
                                const ArchiveRuleMove* move = nullptr) {
            const auto qualityIndex = quality < qualityNames.size() ? quality : 0;
            std::array cells{wide(tables ? tables->itemName(code) : code), wide(code),
                             std::wstring{qualityNames[qualityIndex]}, std::to_wstring(count), std::move(detail)};
            LVITEMW row{};
            row.mask = LVIF_TEXT | LVIF_PARAM;
            row.iItem = ListView_GetItemCount(contents);
            row.pszText = cells.front().data();
            row.lParam = reinterpret_cast<LPARAM>(move);
            const auto inserted = ListView_InsertItem(contents, &row);
            if (inserted < 0) return;
            for (std::size_t i = 1; i < cells.size(); ++i)
                ListView_SetItemText(contents, inserted, static_cast<int>(i), cells[i].data());
        };
        if (mode == draft) {
            for (const auto& item : data.items) {
                if (item.category == category.name)
                    addRow(item.code, item.quality, item.count, std::to_wstring(item.incoming));
            }
        } else {
            for (const auto& move : data.moves) {
                if (mode == incoming && move.to == category.name)
                    addRow(move.code, move.quality, move.count, wide(move.from), &move);
                if (mode == outgoing && move.from == category.name)
                    addRow(move.code, move.quality, move.count, wide(move.to), &move);
            }
        }
        SendMessageW(contents, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(contents, nullptr, TRUE);
        EnableWindow(GetDlgItem(dialog, openRelated), FALSE);
        const auto label = wide(category.name) + L" · " + std::to_wstring(category.count) +
            (category.count == 1 ? L" item in draft" : L" items in draft");
        SetDlgItemTextW(dialog, total, label.c_str());
        const auto change = L"Moving in " + std::to_wstring(category.incoming) +
            L"    ·    Moving out " + std::to_wstring(category.outgoing);
        SetDlgItemTextW(dialog, changes, change.c_str());
    }

    static const ArchiveRuleMove* rowMove(HWND contents, int index)
    {
        LVITEMW row{};
        row.mask = LVIF_PARAM;
        row.iItem = index;
        return index >= 0 && ListView_GetItem(contents, &row) ?
            reinterpret_cast<const ArchiveRuleMove*>(row.lParam) : nullptr;
    }

    void followMove(HWND dialog, int row) const
    {
        const auto contents = GetDlgItem(dialog, groups);
        const auto* move = rowMove(contents, row);
        if (!move) return;
        const bool showingIncoming = SendDlgItemMessageW(dialog, view, CB_GETCURSEL, 0, 0) == incoming;
        const auto& name = showingIncoming ? move->from : move->to;
        const auto category = std::find_if(data.categories.begin(), data.categories.end(),
            [&](const ArchiveRuleCategory& entry) { return entry.name == name; });
        if (category == data.categories.end()) return;
        SendDlgItemMessageW(dialog, categories, LB_SETCURSEL, category - data.categories.begin(), 0);
        SendDlgItemMessageW(dialog, view, CB_SETCURSEL, showingIncoming ? outgoing : incoming, 0);
        refresh(dialog);
        LVFINDINFOW match{};
        match.flags = LVFI_PARAM;
        match.lParam = reinterpret_cast<LPARAM>(move);
        const int related = ListView_FindItem(contents, -1, &match);
        if (related >= 0) {
            ListView_SetItemState(contents, related, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(contents, related, FALSE);
        }
        SetFocus(contents);
    }

    static INT_PTR CALLBACK procedure(HWND dialog, UINT message, WPARAM w, LPARAM l)
    {
        if (message == WM_INITDIALOG) SetWindowLongPtrW(dialog, DWLP_USER, l);
        const auto* state = reinterpret_cast<const RulePreviewDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (!state) return FALSE;
        try {
            if (message == WM_INITDIALOG) {
                state->start(dialog);
                return TRUE;
            }
            if (message == WM_COMMAND) {
                if (LOWORD(w) == IDCANCEL) {
                    EndDialog(dialog, IDCANCEL);
                    return TRUE;
                }
                if ((LOWORD(w) == categories && HIWORD(w) == LBN_SELCHANGE) ||
                    (LOWORD(w) == view && HIWORD(w) == CBN_SELCHANGE)) {
                    state->refresh(dialog);
                    return TRUE;
                }
                if (LOWORD(w) == openRelated) {
                    state->followMove(dialog, ListView_GetNextItem(GetDlgItem(dialog, groups), -1, LVNI_SELECTED));
                    return TRUE;
                }
            }
            if (message == WM_NOTIFY) {
                const auto* notice = reinterpret_cast<const NMHDR*>(l);
                if (notice->idFrom == groups && notice->code == LVN_ITEMCHANGED) {
                    const auto* change = reinterpret_cast<const NMLISTVIEW*>(l);
                    if ((change->uOldState ^ change->uNewState) & LVIS_SELECTED) {
                        const auto contents = notice->hwndFrom;
                        const auto row = ListView_GetNextItem(contents, -1, LVNI_SELECTED);
                        EnableWindow(GetDlgItem(dialog, openRelated), rowMove(contents, row) != nullptr);
                    }
                }
                if (notice->idFrom == groups && notice->code == NM_DBLCLK) {
                    state->followMove(dialog, reinterpret_cast<const NMITEMACTIVATE*>(l)->iItem);
                    return TRUE;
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
