// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <windows.h>
#include <filesystem>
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

HWND showCharacterView(HWND owner, const std::filesystem::path& tableDirectory);

} // namespace bettermule::desktop
