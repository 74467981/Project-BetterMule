// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "archive.hpp"
#include "desktop_ui.hpp"
#include "storage_artwork.hpp"

namespace bettermule::desktop {

struct MoveDialog {
    const StorageArtwork& artwork;
    const DirectMove& plan;
    const std::wstring& report;
    std::filesystem::path output;
    std::span<const std::wstring> artworkKeys;
    std::filesystem::path initialParent{};

    static INT_PTR CALLBACK procedure(HWND dialog, UINT msg, WPARAM w, LPARAM l)
    {
        if (msg == WM_INITDIALOG) {
            SetWindowLongPtrW(dialog, DWLP_USER, l);
            const auto& state = *reinterpret_cast<MoveDialog*>(l);
            SetDlgItemTextW(dialog, 302, state.report.c_str());
            SetDlgItemTextW(dialog, 303, state.output.c_str());
            SetFocus(GetDlgItem(dialog, 303));
            return FALSE;
        }
        auto* state = reinterpret_cast<MoveDialog*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (!state) return FALSE;
        try {
            if (msg == WM_DRAWITEM && w == 301) {
                state->artwork.drawPlacement(*reinterpret_cast<DRAWITEMSTRUCT*>(l), state->plan.preview,
                    reinterpret_cast<HFONT>(SendMessageW(dialog, WM_GETFONT, 0, 0)), GetDpiForWindow(dialog),
                    state->artworkKeys);
                return TRUE;
            }
            if (msg == WM_COMMAND && LOWORD(w) == IDCANCEL) {
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            }
            if (msg == WM_COMMAND && LOWORD(w) == 304) {
                chooseExportParent(dialog, GetDlgItem(dialog, 303), L"BetterMule-move", state->initialParent);
                return TRUE;
            }
            if (msg == WM_COMMAND && LOWORD(w) == IDOK) {
                state->output = readPath(GetDlgItem(dialog, 303));
                if (!state->output.empty()) state->output = std::filesystem::absolute(state->output);
                if (state->output.empty() || std::filesystem::exists(state->output) ||
                    !std::filesystem::is_directory(state->output.parent_path()))
                    throw std::runtime_error("Choose a new folder inside an existing directory.");
                state->plan.publish(state->output);
                EndDialog(dialog, IDOK);
                return TRUE;
            }
        } catch (const std::exception& error) {
            MessageBoxW(dialog, wide(error.what()).c_str(), L"Move failed", MB_ICONERROR);
            return TRUE;
        }
        return FALSE;
    }
};

} // namespace bettermule::desktop
