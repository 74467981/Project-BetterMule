// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "archive.hpp"
#include "item_view.hpp"
#include <commctrl.h>

namespace bettermule::desktop {

struct RulePreviewDialog {
    static constexpr int resource = 320, categories = 321, groups = 322, total = 323, changes = 324, overall = 325;
    const ArchiveRulePreview& data;
    const GameTables& tables;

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
        SendMessageW(contents, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(contents);
        for (const auto& item : data.items) {
            if (item.category != category.name) continue;
            const auto quality = item.quality < qualityNames.size() ? item.quality : 0;
            std::array cells{wide(tables.itemName(item.code)), wide(item.code),
                             std::wstring{qualityNames[quality]}, std::to_wstring(item.count), std::to_wstring(item.incoming)};
            LVITEMW row{};
            row.mask = LVIF_TEXT;
            row.iItem = ListView_GetItemCount(contents);
            row.pszText = cells.front().data();
            const auto inserted = ListView_InsertItem(contents, &row);
            if (inserted < 0) continue;
            for (std::size_t i = 1; i < cells.size(); ++i)
                ListView_SetItemText(contents, inserted, static_cast<int>(i), cells[i].data());
        }
        SendMessageW(contents, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(contents, nullptr, TRUE);
        const auto label = wide(category.name) + L" · " + std::to_wstring(category.count) +
            (category.count == 1 ? L" item in draft" : L" items in draft");
        SetDlgItemTextW(dialog, total, label.c_str());
        const auto change = L"Moving in " + std::to_wstring(category.incoming) +
            L"    ·    Moving out " + std::to_wstring(category.outgoing);
        SetDlgItemTextW(dialog, changes, change.c_str());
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
                if (LOWORD(w) == categories && HIWORD(w) == LBN_SELCHANGE) {
                    state->refresh(dialog);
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
