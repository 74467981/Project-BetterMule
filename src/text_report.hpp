// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "desktop_ui.hpp"
#include <algorithm>

namespace bettermule::desktop {

inline std::filesystem::path chooseReportFile(HWND owner, const wchar_t* title, std::wstring_view suggested)
{
    std::wstring name(32768, L'\0');
    if (suggested.size() >= name.size()) throw std::runtime_error("Report filename is too long.");
    std::copy(suggested.begin(), suggested.end(), name.begin());
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrTitle = title;
    dialog.lpstrFilter = L"Text report (*.txt)\0*.txt\0";
    dialog.lpstrDefExt = L"txt";
    dialog.lpstrFile = name.data();
    dialog.nMaxFile = static_cast<DWORD>(name.size());
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetSaveFileNameW(&dialog)) {
        if (CommDlgExtendedError()) throw std::runtime_error("Cannot show the report export dialog.");
        return {};
    }
    return std::filesystem::path{name.c_str()};
}

template<typename Write>
void writeTextReport(const std::filesystem::path& path, Write write)
{
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_EXISTS) throw std::runtime_error("Choose a new report filename.");
        throw std::runtime_error("Cannot create the report in that folder.");
    }
    const auto append = [&](std::wstring_view part) {
        const auto bytes = utf8(part);
        DWORD written = 0;
        if (!WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
            written != bytes.size()) throw std::runtime_error("Could not write the report.");
    };
    try {
        write(append);
        if (!FlushFileBuffers(file)) throw std::runtime_error("Could not save the report.");
    } catch (...) {
        FILE_DISPOSITION_INFO disposition{TRUE};
        SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
        CloseHandle(file);
        throw;
    }
    CloseHandle(file);
}

} // namespace bettermule::desktop
