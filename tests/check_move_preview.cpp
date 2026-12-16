// SPDX-License-Identifier: GPL-3.0-or-later

#define NOMINMAX
#include "collection_view.hpp"
#include "move_dialog.hpp"
#include "rule_edit.hpp"
#include "rule_preview.hpp"
#include "storage_interaction.hpp"
#include "text_report.hpp"
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace bettermule;
using namespace bettermule::desktop;
namespace fs = std::filesystem;

int main()
{
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_LISTVIEW_CLASSES};
    assert(InitCommonControlsEx(&common));
    std::istringstream ruleSource{"Legacy | code=r01 profile=expansion-hc item_version=99\nAny | *\n"};
    const auto scopedRules = parseArchiveRules(ruleSource);
    assert(scopedRules.front().profile == (CharacterProfile{2, true}));
    assert(scopedRules.front().itemVersion == 99);
    std::istringstream ruleRoundTrip{formatArchiveRules(scopedRules)};
    assert(parseArchiveRules(ruleRoundTrip) == scopedRules);
    std::wstring draft = L"# Draft\r\nAll | *\r\n\r\n  # Keep this comment\r\nРуны | code=r01";
    const auto originalDraft = draft;
    const auto firstRule = draft.find(L"All");
    const auto lastRule = draft.find(L"Руны");
    assert(!moveRuleLine(draft, firstRule, firstRule, true));
    assert(!moveRuleLine(draft, lastRule, lastRule, false));
    assert(!moveRuleLine(draft, firstRule, lastRule + 1, false));
    assert(!moveRuleLine(draft, 0, 0, false));
    const auto up = moveRuleLine(draft, lastRule, draft.size(), true);
    assert(up);
    draft.replace(up->first, up->last - up->first, up->replacement);
    assert(draft == L"# Draft\r\nРуны | code=r01\r\n\r\n  # Keep this comment\r\nAll | *");
    assert(draft.substr(up->selectionStart, up->selectionEnd - up->selectionStart) == L"Руны | code=r01");
    const auto down = moveRuleLine(draft, up->selectionStart, up->selectionEnd, false);
    assert(down);
    draft.replace(down->first, down->last - down->first, down->replacement);
    assert(draft == originalDraft && down->selectionStart == lastRule && down->selectionEnd == draft.size());
    assert(!toggleRuleLine(draft, 0, 0));
    assert(!toggleRuleLine(draft, firstRule, lastRule + 1));
    const auto disabled = toggleRuleLine(draft, lastRule, lastRule);
    assert(disabled);
    draft.replace(disabled->first, disabled->last - disabled->first, disabled->replacement);
    assert(draft.ends_with(L"# disabled: Руны | code=r01"));
    std::istringstream activeRules{utf8(draft)};
    assert(parseArchiveRules(activeRules).size() == 1);
    const auto moveDisabled = moveRuleLine(draft, disabled->selectionStart, disabled->selectionEnd, true);
    assert(moveDisabled);
    draft.replace(moveDisabled->first, moveDisabled->last - moveDisabled->first, moveDisabled->replacement);
    const auto enabled = toggleRuleLine(draft, moveDisabled->selectionStart, moveDisabled->selectionEnd);
    assert(enabled);
    draft.replace(enabled->first, enabled->last - enabled->first, enabled->replacement);
    assert(draft == L"# Draft\r\nРуны | code=r01\r\n\r\n  # Keep this comment\r\nAll | *");
    const auto indented = toggleRuleLine(L"\tRunes | *\r\n", 4, 4);
    assert(indented && indented->replacement == L"\t# disabled: Runes | *");
    const std::wstring existingRules = L"Special | code=r01\r\n# disabled: Paused | *\r\nOther | *";
    const auto starterEdit = insertStarterRules(existingRules);
    assert(starterEdit && starterEdit->first == existingRules.find(L"Other"));
    auto combinedRules = existingRules;
    combinedRules.insert(starterEdit->first, starterEdit->replacement);
    std::istringstream starterSource{utf8(combinedRules)};
    const auto starter = parseArchiveRules(starterSource);
    assert(starter.size() == 13 && starter.front().category == "Special" && starter.back().category == "Other");
    assert(starter[1].type == "rune" && !insertStarterRules(combinedRules));
    const std::vector<CollectionItem> allProfiles{
        {L"Example Ring", L"", L"rin", 7, true, {11, 42}},
        {L"Example Gloves", L"Example Set", L"lgl", 5, true, {}},
        {L"Example Boots", L"Example Set", L"lbt", 5, true, {17}}
    };
    auto collection = allProfiles;
    std::size_t exportedScope = profileChoices.size();
    const auto loadScope = [&](std::size_t index) {
        collection = allProfiles;
        if (!profileChoices[index].includes({3, false})) std::erase(collection[0].ids, 11u);
        if (!profileChoices[index].includes({3, true})) std::erase(collection[0].ids, 42u);
        if (!profileChoices[index].includes({2, false})) collection[2].ids.clear();
        return index == 1 ? std::size_t{2} : std::size_t{0};
    };
    assert(profileChoices[0].includes({2, true}));
    assert(profileChoices[4].includes({2, true}) && !profileChoices[4].includes({3, true}));
    for (const auto& entry : std::span{profileChoices}.subspan(1))
        assert(std::wstring_view{profileName(*entry.profile)} == entry.label);
    CollectionDialog catalogDialog{collection, 0, 0, loadScope, {},
        [&](HWND) { exportedScope = catalogDialog.scope; }, std::nullopt};
    const auto catalogWindow = CreateDialogParamW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(CollectionDialog::resource), nullptr, CollectionDialog::procedure,
        reinterpret_cast<LPARAM>(&catalogDialog));
    assert(catalogWindow);
    const auto list = GetDlgItem(catalogWindow, CollectionDialog::list);
    const auto copies = GetDlgItem(catalogWindow, CollectionDialog::showCopies);
    assert(ListView_GetItemCount(list) == 3);
    assert(!IsWindowEnabled(copies));
    ListView_SetItemState(list, 0, LVIS_SELECTED, LVIS_SELECTED);
    assert(IsWindowEnabled(copies));
    SetDlgItemTextW(catalogWindow, CollectionDialog::query, L"example set");
    assert(ListView_GetItemCount(list) == 2);
    SendDlgItemMessageW(catalogWindow, CollectionDialog::status, CB_SETCURSEL, 2, 0);
    SendMessageW(catalogWindow, WM_COMMAND, MAKEWPARAM(CollectionDialog::status, CBN_SELCHANGE), 0);
    assert(ListView_GetItemCount(list) == 1 && catalogDialog.shown.front() == 1);
    ListView_SetItemState(list, 0, LVIS_SELECTED, LVIS_SELECTED);
    assert(!IsWindowEnabled(copies));
    SendMessageW(catalogWindow, WM_COMMAND, CollectionDialog::exportText, 0);
    assert(exportedScope == 0 && ListView_GetItemCount(list) == 1);
    SendDlgItemMessageW(catalogWindow, CollectionDialog::profile, CB_SETCURSEL, 1, 0);
    SendMessageW(catalogWindow, WM_COMMAND, MAKEWPARAM(CollectionDialog::profile, CBN_SELCHANGE), 0);
    assert(ListView_GetItemCount(list) == 2 && !IsWindowEnabled(copies));
    assert(readText(GetDlgItem(catalogWindow, CollectionDialog::summary)).find(L"Unidentified records  2") !=
           std::wstring::npos);
    SendMessageW(catalogWindow, WM_COMMAND, CollectionDialog::exportText, 0);
    assert(exportedScope == 1);
    SetDlgItemTextW(catalogWindow, CollectionDialog::query, L"Example Ring");
    SendDlgItemMessageW(catalogWindow, CollectionDialog::status, CB_SETCURSEL, 1, 0);
    SendMessageW(catalogWindow, WM_COMMAND, MAKEWPARAM(CollectionDialog::status, CBN_SELCHANGE), 0);
    ListView_SetItemState(list, 0, LVIS_SELECTED, LVIS_SELECTED);
    assert(readText(GetDlgItem(catalogWindow, CollectionDialog::detail)) == L"Archive IDs  #11");
    assert(IsWindowEnabled(copies));
    DestroyWindow(catalogWindow);

    const auto tables = GameTables::fromStreams([](std::string_view filename) {
        std::string source;
        if (filename == "itemstatcost.txt") source = "Stat\tSave Bits\tSave Param Bits\tSave Add\tValShift\nstrength\t8\t0\t0\t0\n";
        else if (filename == "itemtypes.txt") source = "Code\tEquiv1\tEquiv2\nring\t\t\n";
        else if (filename == "uniqueitems.txt") {
            source = "index\tcode\tspawnable\tdisabled\tdisableChronicle\n"
                     "Active\trin\t1\t\t\n"
                     "Disabled\trin\t1\t1\t\n"
                     "Expansion\t\t\t\t\n"
                     "Nonspawnable\trin\t0\t\t\n"
                     "Hidden\trin\t1\t\t1\n"
                     "Bad base\tzzzz\t1\t\t\n"
                     "Later ID\trin\t1\t\t\n";
        } else if (filename == "setitems.txt") {
            source = "index\titem\tset\tenabled\nAvailable\trin\tExample\t1\nExcluded\trin\tExample\t0\n";
        } else {
            source = "code\ttype\tquest\tquestdiffcheck\tinvwidth\tinvheight\n";
            if (filename == "misc.txt") source += "rin\tring\t0\t0\t1\t1\n";
        }
        return std::make_unique<std::istringstream>(source);
    });
    const auto catalog = tables.namedCatalog(7);
    assert(catalog.size() == 6 && catalog[0].catalogEntry && catalog[5].catalogEntry);
    for (unsigned i = 1; i < 5; ++i) assert(!catalog[i].catalogEntry);
    assert(tables.namedItem(7, 1, "rin")->name == "Disabled");
    assert(tables.namedItem(7, 5, "rin")->name == "Later ID");
    assert(tables.namedCatalog(5)[0].catalogEntry && !tables.namedCatalog(5)[1].catalogEntry);

    const ArchiveRulePreview rulePreview{{{"Rings", 3, 1, 0}, {"Empty", 0, 0, 2}, {"Unsorted", 1, 1, 0}},
        {{"Rings", "rin", 7, 2, 1}, {"Rings", "rin", 4, 1}, {"Unsorted", "rin", 2, 1, 1}}, 2,
        {{"Empty", "Rings", "rin", 7, 1}, {"Empty", "Unsorted", "rin", 2, 1}}};
    RulePreviewDialog ruleDialog{rulePreview, &tables};
    const auto ruleWindow = CreateDialogParamW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(RulePreviewDialog::resource), nullptr, RulePreviewDialog::procedure,
        reinterpret_cast<LPARAM>(&ruleDialog));
    assert(ruleWindow);
    const auto groups = GetDlgItem(ruleWindow, RulePreviewDialog::groups);
    const auto relatedButton = GetDlgItem(ruleWindow, RulePreviewDialog::openRelated);
    assert(ListView_GetItemCount(groups) == 2);
    ListView_SetItemState(groups, 0, LVIS_SELECTED, LVIS_SELECTED);
    assert(!IsWindowEnabled(relatedButton));
    wchar_t count[16]{};
    ListView_GetItemText(groups, 0, 3, count, 16);
    assert(std::wstring_view{count} == L"2");
    ListView_GetItemText(groups, 0, 4, count, 16);
    assert(std::wstring_view{count} == L"1");
    assert(readText(GetDlgItem(ruleWindow, RulePreviewDialog::overall)) == L"2 items would change category");
    SendDlgItemMessageW(ruleWindow, RulePreviewDialog::categories, LB_SETCURSEL, 1, 0);
    SendMessageW(ruleWindow, WM_COMMAND, MAKEWPARAM(RulePreviewDialog::categories, LBN_SELCHANGE), 0);
    assert(ListView_GetItemCount(groups) == 0);
    assert(readText(GetDlgItem(ruleWindow, RulePreviewDialog::changes)) == L"Moving in 0    ·    Moving out 2");
    SendDlgItemMessageW(ruleWindow, RulePreviewDialog::categories, LB_SETCURSEL, 2, 0);
    SendMessageW(ruleWindow, WM_COMMAND, MAKEWPARAM(RulePreviewDialog::categories, LBN_SELCHANGE), 0);
    assert(ListView_GetItemCount(groups) == 1);
    assert(readText(GetDlgItem(ruleWindow, RulePreviewDialog::total)) == L"Unsorted · 1 item in draft");
    const auto selectRuleView = [&](RulePreviewDialog::View view) {
        SendDlgItemMessageW(ruleWindow, RulePreviewDialog::view, CB_SETCURSEL, view, 0);
        SendMessageW(ruleWindow, WM_COMMAND, MAKEWPARAM(RulePreviewDialog::view, CBN_SELCHANGE), 0);
    };
    selectRuleView(RulePreviewDialog::incoming);
    assert(ListView_GetItemCount(groups) == 1);
    wchar_t category[32]{};
    ListView_GetItemText(groups, 0, 4, category, 32);
    assert(std::wstring_view{category} == L"Empty");
    selectRuleView(RulePreviewDialog::outgoing);
    assert(ListView_GetItemCount(groups) == 0);
    SendDlgItemMessageW(ruleWindow, RulePreviewDialog::categories, LB_SETCURSEL, 1, 0);
    SendMessageW(ruleWindow, WM_COMMAND, MAKEWPARAM(RulePreviewDialog::categories, LBN_SELCHANGE), 0);
    assert(ListView_GetItemCount(groups) == 2);
    ListView_GetItemText(groups, 0, 4, category, 32);
    assert(std::wstring_view{category} == L"Rings");
    ListView_GetItemText(groups, 1, 4, category, 32);
    assert(std::wstring_view{category} == L"Unsorted");
    ListView_SetItemState(groups, 1, LVIS_SELECTED, LVIS_SELECTED);
    assert(IsWindowEnabled(relatedButton));
    SendMessageW(relatedButton, BM_CLICK, 0, 0);
    assert(SendDlgItemMessageW(ruleWindow, RulePreviewDialog::categories, LB_GETCURSEL, 0, 0) == 2);
    assert(SendDlgItemMessageW(ruleWindow, RulePreviewDialog::view, CB_GETCURSEL, 0, 0) == RulePreviewDialog::incoming);
    assert(ListView_GetNextItem(groups, -1, LVNI_SELECTED) == 0);
    NMITEMACTIVATE activate{};
    activate.hdr = {groups, RulePreviewDialog::groups, NM_DBLCLK};
    activate.iItem = 0;
    SendMessageW(ruleWindow, WM_NOTIFY, RulePreviewDialog::groups, reinterpret_cast<LPARAM>(&activate));
    assert(SendDlgItemMessageW(ruleWindow, RulePreviewDialog::categories, LB_GETCURSEL, 0, 0) == 1);
    assert(SendDlgItemMessageW(ruleWindow, RulePreviewDialog::view, CB_GETCURSEL, 0, 0) == RulePreviewDialog::outgoing);
    assert(ListView_GetNextItem(groups, -1, LVNI_SELECTED) == 1);
    selectRuleView(RulePreviewDialog::draft);
    assert(ListView_GetItemCount(groups) == 0);
    assert(!IsWindowEnabled(relatedButton));
    DestroyWindow(ruleWindow);

    const StackGrid grid{{10, 20, 343, 259}};
    const auto first = grid.cell(0), last = grid.cell(StackGrid::capacity - 1);
    assert(first.left == 10 && first.top == 20 && last.right == 343 && last.bottom == 259);
    assert(first.right == grid.cell(1).left && first.bottom == grid.cell(StackGrid::columns).top);
    assert(StackGrid::pages(0) == 1 && StackGrid::pages(30) == 1 && StackGrid::pages(31) == 2);
    static_assert(writableSharedTab({0, 68, 2, 105, 0, false}));
    static_assert(writableSharedTab({0, 68, 2, 105, 1, false}));
    static_assert(!writableSharedTab({0, 68, 2, 105, 1, true}));
    static_assert(!writableSharedTab({0, 68, 2, 105, 2, false}));
    static_assert(writableSharedTab({0, 68, 1, 99, 0, false}));
    static_assert(!writableSharedTab({0, 68, 1, 99, 0, true}));
    static_assert(!writableSharedTab({0, 68, 1, 99, 1, false}));
    static_assert(!writableSharedTab({0, 68, 2, 99, 0, false}));
    static_assert(writableSharedTab({0, 68, 1, 99, 0, false}, {2, true}));
    static_assert(!writableSharedTab({0, 68, 1, 99, 0, false}, {3, false}));
    static_assert(!writableSharedTab({0, 68, 2, 105, 1, false}, {2, false}));
    static_assert(writableSharedTab({0, 68, 2, 105, 1, false}, {3, false}));
    ItemPress press{{25, 30}, 42};
    assert(!press.moved({25, 30}, 0, 0) && !press.moved({28, 33}, 4, 4));
    assert(press.moved({21, 30}, 4, 4) && press.moved({25, 30}, 4, 4));

    struct SelectionTile {
        std::wstring_view code;
        unsigned grid;
        bool depositable;
        bool marked = false;
    };
    std::array selection{SelectionTile{L"rin", 0, true}, SelectionTile{L"box", 0, true},
        SelectionTile{L"ear", 0, false}, SelectionTile{L"r01", 1, true, true},
        SelectionTile{L"gcv", 2, true}};
    assert(markStoredItems(selection, 0) == 1);
    assert(selection[0].marked && !selection[1].marked && !selection[2].marked);
    assert(selection[3].marked && !selection[4].marked);
    assert(markStoredItems(selection, {}) == 1 && selection[4].marked);
    assert(markStoredItems(selection, {}) == 0);

    struct ArchiveRow { std::size_t id; };
    std::array<ArchiveRow, 104> archiveRows{};
    std::array<std::size_t, 102> results{};
    for (std::size_t i = 0; i < archiveRows.size(); ++i) archiveRows[i].id = i + 1;
    for (std::size_t i = 0; i < results.size(); ++i) results[i] = results.size() - i;
    std::set<std::size_t> marks{1, 104};
    using Mark = ArchiveMarkAction;
    assert(setArchiveResultMarks(marks, archiveRows, std::span{results}.first(100), Mark::select).added == 100);
    assert(marks.size() == 102 && !marks.contains(2) && !marks.contains(3));
    assert(setArchiveResultMarks(marks, archiveRows, results, Mark::select).added == 2);
    assert(marks.size() == 104 && marks.contains(2) && marks.contains(3));
    assert(setArchiveResultMarks(marks, archiveRows, results, Mark::select).added == 0);
    assert(setArchiveResultMarks(marks, archiveRows, results, Mark::clear).removed == 102);
    assert(setArchiveResultMarks(marks, archiveRows, results, Mark::clear).removed == 0);
    assert((marks == std::set<std::size_t>{1, 104}));
    marks.insert(2);
    marks.insert(103);
    const auto inverted = setArchiveResultMarks(marks, archiveRows, results, Mark::invert);
    assert(inverted.added == 100 && inverted.removed == 2 && marks.size() == 102);
    assert(marks.contains(1) && marks.contains(104) && !marks.contains(2) && !marks.contains(103));
    const auto restored = setArchiveResultMarks(marks, archiveRows, results, Mark::invert);
    assert(restored.added == 2 && restored.removed == 100 && (marks == std::set<std::size_t>{1, 2, 103, 104}));

    const auto root = fs::temp_directory_path() /
        ("BetterMule-move-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) return 1;
    constexpr auto exportName = L"BetterMule-withdrawal";
    assert(suggestExportFolder(root, exportName) == root / exportName);
    const auto occupiedFolder = root / exportName;
    const auto occupiedFile = root / L"BetterMule-withdrawal-2";
    fs::create_directory(occupiedFolder);
    std::ofstream(occupiedFile) << "existing";
    const auto suggested = suggestExportFolder(root, exportName);
    assert(suggested == root / L"BetterMule-withdrawal-3" && !fs::exists(suggested));
    assert(fs::is_directory(occupiedFolder) && fs::file_size(occupiedFile) == 8);
    fs::remove(occupiedFile);
    fs::remove(occupiedFolder);
    const auto reportPath = root / L"Партия.txt";
    writeTextReport(reportPath, [](const auto& append) { append(L"\ufeffRing · Fire resistance 30%\r\n"); });
    const auto reportBytes = readSave(reportPath);
    assert(std::string(reportBytes.begin(), reportBytes.end()) == "\xef\xbb\xbfRing \xc2\xb7 Fire resistance 30%\r\n");
    bool duplicateRejected = false;
    try { writeTextReport(reportPath, [](const auto&) {}); }
    catch (const std::runtime_error&) { duplicateRejected = true; }
    assert(duplicateRejected && readSave(reportPath) == reportBytes);
    const auto failedReport = root / "failed.txt";
    bool partialRejected = false;
    try {
        writeTextReport(failedReport, [](const auto& append) {
            append(L"Partial report");
            throw std::runtime_error("Simulated report failure");
        });
    } catch (const std::runtime_error&) {
        partialRejected = true;
    }
    assert(partialRejected && !fs::exists(failedReport));
    fs::remove(reportPath);
    const auto rulesPath = root / L"Правила.txt";
    writeTextReport(rulesPath, [](const auto& append) {
        append(L"\ufeff# Keep the comment\nРуны | code=r01 item_version=99\n\nOther | *");
    });
    const auto importedDraft = readRuleDraft(rulesPath);
    assert(importedDraft == L"# Keep the comment\r\nРуны | code=r01 item_version=99\r\n\r\nOther | *");
    for (const std::string_view invalid : {"Bad | item_version=100", "# \xff"}) {
        std::ofstream(rulesPath, std::ios::binary) << invalid;
        bool rejected = false;
        try { readRuleDraft(rulesPath); }
        catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
    std::ofstream(rulesPath, std::ios::binary).close();
    assert(readRuleDraft(rulesPath).empty());
    fs::remove(rulesPath);
    const auto archivePath = root / "rules.sqlite3";
    const std::string oldRuleText = "# Comment\n\nРуны | code=r01 item_version=99\n";
    assert(setArchiveRules(archivePath, oldRuleText) == 1);
    assert(readArchiveRuleText(archivePath) == oldRuleText);
    const std::string newRuleText = "# Updated comment\n\nРуны | code=r01 item_version=99\n";
    assert(setArchiveRules(archivePath, newRuleText, nullptr, oldRuleText) == 1);
    bool staleRejected = false;
    try { setArchiveRules(archivePath, "Other | *", nullptr, oldRuleText); }
    catch (const std::runtime_error&) { staleRejected = true; }
    assert(staleRejected && readArchiveRuleText(archivePath) == newRuleText);
    fs::remove(archivePath);
    const auto input = root / "source.d2s";
    std::ofstream(input, std::ios::binary) << "original";
    DirectMove plan;
    plan.files.push_back({input, readSave(input), {1, 2, 3}});
    plan.preview.columns = 10;
    plan.preview.rows = 4;
    plan.preview.occupied[0] = 1;
    plan.preview.incoming.push_back({"rin", 1, 0, 1, 1});
    const std::wstring report = L"Ring · Column 2, row 1";
    const std::array keys{std::wstring(L"rin:1")};
    StorageArtwork artwork;
    MoveDialog state{artwork, plan, report, root / "export", keys};
    const auto dialog = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(300), nullptr,
                                            MoveDialog::procedure, reinterpret_cast<LPARAM>(&state));
    assert(dialog && !IsWindowVisible(dialog));
    assert(readText(GetDlgItem(dialog, 302)) == report);
    assert(readPath(GetDlgItem(dialog, 303)) == state.output);
    assert(readText(GetDlgItem(dialog, 304)) == L"Choose parent...");
    assert(GetDlgItem(dialog, IDOK) && GetDlgItem(dialog, IDCANCEL));
    DRAWITEMSTRUCT draw{};
    draw.hwndItem = GetDlgItem(dialog, 301);
    assert(draw.hwndItem);
    draw.rcItem = {0, 0, 324, 324};
    draw.hDC = CreateCompatibleDC(nullptr);
    const auto image = CreateBitmap(324, 324, 1, 32, nullptr);
    const auto previous = SelectObject(draw.hDC, image);
    SendMessageW(dialog, WM_DRAWITEM, 301, reinterpret_cast<LPARAM>(&draw));
    assert(GetPixel(draw.hDC, 4, 4) == RGB(97, 108, 121));
    assert(GetPixel(draw.hDC, 36, 4) == RGB(52, 103, 166));
    assert(GetPixel(draw.hDC, 68, 4) == RGB(43, 53, 65));
    plan.preview = {};
    plan.preview.stacks.push_back({"r22", 2, 2});
    SendMessageW(dialog, WM_DRAWITEM, 301, reinterpret_cast<LPARAM>(&draw));
    assert(GetPixel(draw.hDC, 4, 4) == RGB(37, 55, 75));
    SelectObject(draw.hDC, previous);
    DeleteObject(image);
    DeleteDC(draw.hDC);
    DestroyWindow(dialog);
    assert(!fs::exists(state.output));

    std::ofstream(input, std::ios::binary) << "changed";
    bool rejected = false;
    try { plan.publish(state.output); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected && !fs::exists(state.output));
    fs::remove(input);
    fs::remove(root);
    std::cout << "Move dialog, grid, stacks and changed input checks passed\n";
}
