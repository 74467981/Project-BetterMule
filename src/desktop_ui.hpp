// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <windows.h>
#include <commdlg.h>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace bettermule::desktop {

inline std::wstring wide(std::string_view text)
{
    if (text.empty()) return {};
    const auto length = static_cast<int>(text.size());
    const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    std::wstring result(units, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), length, result.data(), units);
    return result;
}

inline std::wstring readText(HWND control)
{
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(control)) + 1, L'\0');
    text.resize(GetWindowTextW(control, text.data(), static_cast<int>(text.size())));
    return text;
}

inline std::string utf8(std::wstring_view text)
{
    if (text.empty()) return {};
    const auto length = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
                                          nullptr, 0, nullptr, nullptr);
    if (bytes == 0) throw std::runtime_error("Text contains invalid Unicode");
    std::string result(bytes, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, result.data(), bytes, nullptr, nullptr);
    return result;
}

inline std::filesystem::path readPath(HWND control)
{
    const auto text = readText(control);
    const auto first = text.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return {};
    auto path = std::wstring_view{text}.substr(first, text.find_last_not_of(L" \t") - first + 1);
    if (path.size() > 1 && path.front() == L'"' && path.back() == L'"') {
        path = path.substr(1, path.size() - 2);
    }
    return std::filesystem::path{path};
}

inline constexpr UINT archiveChanged = WM_APP + 1;
inline constexpr UINT openStorageFile = WM_APP + 2;
inline constexpr UINT storageClosed = WM_APP + 3;
inline constexpr UINT storageMatches = WM_APP + 4;
inline constexpr int storageMinWidth = 740, storageMinHeight = 650;

inline std::filesystem::path chooseFile(HWND owner, const wchar_t* filter)
{
    std::wstring filename(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = filename.data();
    dialog.nMaxFile = static_cast<DWORD>(filename.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (GetOpenFileNameW(&dialog)) return std::filesystem::path{filename.c_str()};
    if (CommDlgExtendedError()) throw std::runtime_error("Cannot show the Open file dialog.");
    return {};
}

inline bool isStoragePath(const std::filesystem::path& path)
{
    const auto extension = path.extension().wstring();
    return _wcsicmp(extension.c_str(), L".d2s") == 0 || _wcsicmp(extension.c_str(), L".d2i") == 0;
}

inline bool isArchivePath(const std::filesystem::path& path)
{
    const auto extension = path.extension().wstring();
    return _wcsicmp(extension.c_str(), L".sqlite3") == 0 || _wcsicmp(extension.c_str(), L".sqlite") == 0 ||
           _wcsicmp(extension.c_str(), L".db") == 0;
}

HWND showStorageView(HWND owner, const std::filesystem::path& tableDirectory,
                     const std::filesystem::path& archive);

} // namespace bettermule::desktop
