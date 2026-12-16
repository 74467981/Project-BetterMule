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

struct RuleTextEdit {
    std::size_t first, last;
    std::wstring replacement;
    std::size_t selectionStart, selectionEnd;
};

inline constexpr std::wstring_view disabledRulePrefix = L"# disabled: ";

struct RuleLine {
    std::size_t first, last, next;
    std::wstring_view body;
    std::size_t content;

    bool contains(std::size_t start, std::size_t end) const
    {
        return start >= first && start <= last && end <= next;
    }

    bool disabled() const { return content != body.npos && body.substr(content).starts_with(disabledRulePrefix); }
    bool isRule() const { return content != body.npos && (body[content] != L'#' || disabled()); }
};

inline RuleLine readRuleLine(std::wstring_view text, std::size_t first)
{
    const auto newline = text.find(L'\n', first);
    auto last = newline == text.npos ? text.size() : newline;
    if (last > first && text[last - 1] == L'\r') --last;
    const auto body = text.substr(first, last - first);
    return {first, last, newline == text.npos ? text.size() : newline + 1, body, body.find_first_not_of(L" \t")};
}

inline constexpr std::wstring_view starterRules =
    L"Runes | type=rune\r\n"
    L"Gems | type=gem\r\n"
    L"Jewels | type=jewl\r\n"
    L"Rings | type=ring\r\n"
    L"Amulets | type=amul\r\n"
    L"Charms | type=char\r\n"
    L"Sets | quality=set\r\n"
    L"Uniques | quality=unique\r\n"
    L"Weapons | type=weap\r\n"
    L"Armor | type=armo\r\n"
    L"Potions | type=poti\r\n";

inline std::optional<RuleTextEdit> insertStarterRules(std::wstring_view text)
{
    if (text.find(starterRules) != text.npos) return std::nullopt;
    std::size_t position = 0;
    while (position < text.size()) {
        const auto line = readRuleLine(text, position);
        const auto separator = line.body.find(L'|');
        if (line.isRule() && !line.disabled() && separator != line.body.npos) {
            const auto conditions = line.body.substr(separator + 1);
            const auto first = conditions.find_first_not_of(L" \t");
            if (first != conditions.npos && first == conditions.find_last_not_of(L" \t") &&
                conditions[first] == L'*') break;
        }
        position = line.next;
    }
    std::wstring replacement;
    if (position == text.size() && !text.empty() && text.back() != L'\n') replacement = L"\r\n";
    const auto selectionStart = position + replacement.size();
    replacement.append(starterRules);
    return RuleTextEdit{position, position, std::move(replacement), selectionStart, selectionStart};
}

inline std::optional<RuleTextEdit> moveRuleLine(std::wstring_view text, std::size_t selectionStart,
                                                 std::size_t selectionEnd, bool earlier)
{
    const auto swap = [&](RuleLine top, RuleLine bottom, bool selectTop) {
        const auto middle = text.substr(top.last, bottom.first - top.last);
        std::wstring replacement{bottom.body};
        replacement.append(middle);
        replacement.append(top.body);
        const auto start = selectTop ? top.first : top.first + bottom.body.size() + middle.size();
        return RuleTextEdit{top.first, bottom.last, std::move(replacement), start,
                            start + (selectTop ? bottom.body.size() : top.body.size())};
    };
    std::optional<RuleLine> previous, selected;
    for (std::size_t first = 0; first < text.size();) {
        const auto current = readRuleLine(text, first);
        if (current.isRule()) {
            if (selected) return swap(*selected, current, false);
            if (current.contains(selectionStart, selectionEnd)) {
                if (earlier) {
                    if (previous) return swap(*previous, current, true);
                    return std::nullopt;
                }
                selected = current;
            }
            previous = current;
        }
        first = current.next;
    }
    return std::nullopt;
}

inline std::optional<RuleTextEdit> toggleRuleLine(std::wstring_view text, std::size_t selectionStart,
                                                 std::size_t selectionEnd)
{
    const auto newline = selectionStart == 0 ? text.npos : text.rfind(L'\n', selectionStart - 1);
    const auto line = readRuleLine(text, newline == text.npos ? 0 : newline + 1);
    if (!line.contains(selectionStart, selectionEnd) || !line.isRule()) return std::nullopt;
    std::wstring replacement{line.body};
    if (line.disabled()) replacement.erase(line.content, disabledRulePrefix.size());
    else replacement.insert(line.content, disabledRulePrefix);
    const auto end = line.first + replacement.size();
    return RuleTextEdit{line.first, line.last, std::move(replacement), line.first, end};
}

} // namespace bettermule::desktop
