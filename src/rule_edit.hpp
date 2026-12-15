// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace bettermule::desktop {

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
