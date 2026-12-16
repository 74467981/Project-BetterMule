// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "save_format.hpp"

#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <filesystem>
#include <memory>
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
inline constexpr UINT storageWithdrawalDestination = WM_APP + 6;
inline constexpr int storageMinWidth = 740, storageMinHeight = 650;

struct StorageWithdrawalDestination {
    std::filesystem::path file;
    std::size_t preferredTab = 0;
    std::filesystem::path tableDirectory;
    CharacterProfile profile{};
    unsigned itemVersion = 0;
};

struct StorageOpenRequest {
    const std::filesystem::path& file;
    std::size_t preferredTab = 0;
    bool archiveExport = false;
};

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

inline std::filesystem::path chooseFolder(HWND owner, const wchar_t* title,
                                          const std::filesystem::path& initial = {})
{
    const auto init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(init)) throw std::runtime_error("Cannot initialize the Windows folder picker.");
    struct ComSession { ~ComSession() { CoUninitialize(); } } session;
    IFileOpenDialog* rawDialog = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&rawDialog)))) {
        throw std::runtime_error("Cannot create the Windows folder picker.");
    }
    const std::unique_ptr<IFileOpenDialog, void(*)(IFileOpenDialog*)> dialog(rawDialog,
        [](IFileOpenDialog* item) { item->Release(); });
    if (FAILED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR)) ||
        FAILED(dialog->SetTitle(title))) {
        throw std::runtime_error("Cannot configure the Windows folder picker.");
    }
    if (!initial.empty()) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
            dialog->SetFolder(folder);
            folder->Release();
        }
    }
    const auto result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    IShellItem* rawItem = nullptr;
    if (FAILED(result) || FAILED(dialog->GetResult(&rawItem))) {
        throw std::runtime_error("Cannot read the selected folder.");
    }
    const std::unique_ptr<IShellItem, void(*)(IShellItem*)> item(rawItem, [](IShellItem* value) { value->Release(); });
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        throw std::runtime_error("Cannot read the selected folder path.");
    }
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> selected(path, CoTaskMemFree);
    return std::filesystem::path{selected.get()};
}

inline void browseGameFolder(HWND owner, HWND entry)
{
    const auto selected = chooseFolder(owner, L"Choose the D2R installation or exported tables folder");
    if (!selected.empty()) SetWindowTextW(entry, selected.c_str());
}

inline std::filesystem::path suggestExportFolder(const std::filesystem::path& parent, std::wstring_view name)
{
    namespace fs = std::filesystem;
    if (!fs::is_directory(parent)) throw std::runtime_error("Choose an existing parent folder.");
    auto candidate = parent / name;
    for (std::size_t suffix = 2; fs::exists(fs::symlink_status(candidate)); ++suffix) {
        candidate = parent / (std::wstring{name} + L"-" + std::to_wstring(suffix));
    }
    return candidate;
}

inline std::filesystem::path chooseExportParent(HWND owner, HWND entry, std::wstring_view name,
                                                const std::filesystem::path& defaultParent)
{
    namespace fs = std::filesystem;
    auto initial = readPath(entry).parent_path();
    if (initial.empty()) initial = defaultParent;
    if (!initial.empty()) initial = fs::absolute(initial);
    auto parent = chooseFolder(owner, L"Choose the parent folder for a new export", initial);
    if (!parent.empty()) SetWindowTextW(entry, suggestExportFolder(parent, name).c_str());
    return parent;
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
