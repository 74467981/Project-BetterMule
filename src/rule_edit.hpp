// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "archive.hpp"
#include "desktop_ui.hpp"

#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace bettermule::desktop {

inline std::wstring ruleEditorText(std::wstring_view decoded)
{
    if (decoded.starts_with(L'\ufeff')) decoded.remove_prefix(1);
    std::wstring draft;
    draft.reserve(decoded.size());
    for (std::size_t index = 0; index < decoded.size(); ++index) {
        const auto ch = decoded[index];
        if (ch == L'\r' || ch == L'\n') {
            if (ch == L'\r' && index + 1 < decoded.size() && decoded[index + 1] == L'\n') ++index;
            draft += L"\r\n";
        } else {
            draft += ch;
        }
    }
    if (draft.size() >= static_cast<std::size_t>(std::numeric_limits<int>::max()))
        throw std::runtime_error("The rules file is too large for the editor.");
    return draft;
}

inline std::wstring readRuleDraft(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("Cannot open the rules file.");
    const auto size = input.tellg();
    if (size < 0 || size >= std::numeric_limits<int>::max())
        throw std::runtime_error("The rules file is too large for the editor.");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Cannot read the complete rules file.");
    if (bytes.find('\0') != bytes.npos) throw std::runtime_error("Save the rules file as UTF-8 text.");
    const auto decoded = wide(bytes);
    if (utf8(decoded) != bytes) throw std::runtime_error("Save the rules file as UTF-8 text.");
    auto draft = ruleEditorText(decoded);
    std::istringstream rules{utf8(draft)};
    parseArchiveRules(rules);
    return draft;
}

struct RuleMoveEdit {
    std::size_t first, last;
    std::wstring replacement;
    std::size_t selectionStart, selectionEnd;
};

inline std::optional<RuleMoveEdit> moveRuleLine(std::wstring_view text, std::size_t selectionStart,
                                                 std::size_t selectionEnd, bool earlier)
{
    struct Line {
        std::size_t first, last;
    };
    const auto swap = [&](Line top, Line bottom, bool selectTop) {
        const auto topText = text.substr(top.first, top.last - top.first);
        const auto bottomText = text.substr(bottom.first, bottom.last - bottom.first);
        const auto middle = text.substr(top.last, bottom.first - top.last);
        std::wstring replacement{bottomText};
        replacement.append(middle);
        replacement.append(topText);
        const auto start = selectTop ? top.first : top.first + bottomText.size() + middle.size();
        return RuleMoveEdit{top.first, bottom.last, std::move(replacement), start,
                            start + (selectTop ? bottomText.size() : topText.size())};
    };
    std::optional<Line> previous, selected;
    for (std::size_t first = 0; first < text.size();) {
        const auto newline = text.find(L'\n', first);
        const auto next = newline == text.npos ? text.size() : newline + 1;
        auto last = newline == text.npos ? next : newline;
        if (last > first && text[last - 1] == L'\r') --last;
        const auto line = text.substr(first, last - first);
        const auto content = line.find_first_not_of(L" \t");
        if (content != line.npos && line[content] != L'#') {
            const Line current{first, last};
            if (selected) return swap(*selected, current, false);
            if (selectionStart >= first && selectionStart <= last && selectionEnd <= next) {
                if (earlier) {
                    if (previous) return swap(*previous, current, true);
                    return std::nullopt;
                }
                selected = current;
            }
            previous = current;
        }
        first = next;
    }
    return std::nullopt;
}

} // namespace bettermule::desktop
