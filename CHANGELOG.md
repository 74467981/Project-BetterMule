# Changelog

## 0.1.0-beta.2

- Fixed stale button and panel images left behind when resizing the main archive window.

## 0.1.0-beta.1

- Published the first public Windows x64 beta with the user guide and a SHA-256 checksum.

- Verified that D2R 3.0.91735 opens and converts exported v99 Expansion saves to v105 while preserving the checked items.

- Verified the v105 archive withdrawal to personal and shared storage through an offline **Save and Exit** in D2R 3.0.91735.

- Added a Russian user guide to the repository and the portable Windows ZIP.

- Try placing larger items first when the original placement leaves part of a withdrawal batch without room.

- Added **Use last export** to continue a partial withdrawal and suggest a new folder beside the previous export.

- Select the ordinary shared stash tab that fits the most items when the whole withdrawal batch cannot fit on one tab.

- Preview and withdraw the items that fit on the selected ordinary shared stash tab when no ordinary tab fits the full batch. Other items stay marked for the next export.

- Preview the first ordinary shared stash tab that fits the full withdrawal batch when the selected ordinary tab has insufficient space.

- Select an ordinary shared stash tab when continuing from the last export and the remaining matching items need ordinary storage.

- Added the last withdrawal export to the destination menu for the next batch.

- Let mixed withdrawal selections use only matching runes and gems for Warlock stack tabs.

- Show the profile, item format and number of matching marks beside open withdrawal destinations.

- Show item format totals in the withdrawal batch review and clear marks by profile and format.

- Added a v99 and v105 format filter for archive browsing and category counts.

- Added a Hide empty switch for archive categories in the current game profile.

- Added inversion of selection marks across all filtered archive results.

- Added an editable starter set of sorting rules for common loot types.

- Added an unsaved edits prompt when leaving the sorting rules editor or closing BetterMule.

- Added an Enable / disable control for individual sorting rules, with the disabled state preserved in rule text.

- Saved sorting rule text in the archive, preserving comments, blank lines and formatting when the editor reopens.

- Added UTF-8 import and export of sorting rule drafts from the desktop editor.

- Added Move up and Move down controls in the desktop sorting rule editor.

- Added profile and item-format sorting conditions with desktop selectors. Older archives upgrade on the next write and existing rules retain their original scope.

- Enabled sorting by exact item code, quality and level without game tables, including rule previews and mixed-version archives.

- Kept local D2R sprites and storage backgrounds available when item properties are read from exported tables.

- Saved archive table choices for v99 and v105 between launches, with recovery through automatic detection if a chosen location becomes unavailable.

- Added v99 archive tooltips, names and property filters alongside v105, with separate game data choices per version.

- Enabled v99 Expansion deposits and withdrawals in the Windows app, including placement previews, open storage destinations and mixed-version selections.

- Added CLI deposits, sorting and withdrawals for v99 Expansion items. Archives can store v99 and v105 items together and reject withdrawals to a different format. Existing archive records retain v105 compatibility.

- Added direct batch moves for v99 Expansion saves to the desktop storage windows, including multi-select and placement preview.

- Added direct batch moves for v99 Expansion saves to the command-line inspector. The preview and export check that both endpoints use the same item version.

- Verified a direct two-item batch from a v105 character to the shared stash and back in D2R 3.0.91735. Added an automated round-trip check for equipment with different socket contents.

- Verified a mixed archive withdrawal into Warlock rune and gem stacks in D2R 3.0.91735, including adding to an existing stack, creating new stacks and checking the quantities after the game saved.

- Added an automated release check for a 10,240-item GoMule collection, covering sorting, repeated imports and withdrawals to a character, a normal shared tab and Warlock stacks.

- Open a related category directly from an incoming or outgoing row in the sorting preview. The corresponding row stays selected in the opposite view.

- Added incoming and outgoing views to sorting rule previews, showing the other category for each group of items that would move.

- Sorting rule previews now show current and draft totals, the number of items changing category, and how many items would enter or leave each category.

- Added an interactive sorting rule preview with per-category counts by base item and quality.

- Added an export folder picker and **Open last export** to the gold bank, for both new transfers and recovery.

- Added **Choose parent...** to direct-move previews. After export, both storage windows identify the copies they are showing.

- Added **Choose parent…** to storage windows. A successful deposit labels the loaded save as an exported copy.

- Added a parent-folder picker for withdrawals and item history exports. Suggests a fresh subfolder without creating it until export.

- Added **Open last export** to **Item history** for recovered deposits and withdrawals. Opens the new copy on the recorded shared tab where applicable. Exported windows show the export folder name.

- Added **Open last export** to the withdrawal panel. Inspect the exported save in a separate storage window, with the receiving shared tab selected when opening the copy.

- Added **Choose save…** to archive withdrawals. Pick an open character or shared stash, or browse for a save. An open writable stash tab becomes the default destination.

- Added selection counts to archive browsing so marks hidden by the current filters are visible before withdrawal.

- Added all-results selection and clearing to the **Select page** menu. Both actions work across pages and preserve marks outside the current results.

- Added **Clear profile…** to remove all marks for one game profile in **Review batch**, including on other pages.

- Added profile totals to **Review batch** and a **Profile** column to the archive list.

- Mixed-profile withdrawals can use the matching part of a batch while keeping the remaining items marked for another character or stash.

- Added a profile check to the withdrawal panel for characters and shared stashes. Mixed selections show a count by profile and can be narrowed to the destination profile before placement.

- Added a profile filter to archive browsing. Category counts, page selection and search reports reflect the chosen game mode. Item tooltips and reports show the stored profile.

- Added a profile selector to **Collection…**. View combined progress or filter unique and set ownership, exact archive copies and text reports by Expansion or Warlock in Softcore or Hardcore.

- Added numeric comparison to **Review batch** so a selection can compare different item types. The comparison updates as items are removed and keeps the remaining selection available.

- Added numeric property comparison for copies opened from the collection catalog. Copies without the selected property remain visible below the measured values.

- Added **Show copies** to the collection window. Jump from a catalog entry to its exact archive copies, then return to the previous filters or batch review.

- Added a collection window with catalog progress, owned and missing filters, search by name or set, and archive IDs for owned copies. Export the full text report from the same window.

- Extended the collection summary with owned and missing catalog counts, missing uniques, and missing pieces per set. Catalog flags exclude entries from progress while preserving the original named item IDs.

- Added a whole-archive collection summary with unique and set copy counts, archive IDs, and a list of records whose named identity could not be resolved. Set pieces are grouped by set.

- Added text reports to save windows. Export the current character view or shared stash tab with item details, locations and stack quantities where applicable.

- Added UTF-8 text reports for archive search results and withdrawal batches. Reports include all pages in the current scope and decoded item properties where available.

- Added **Review batch** to inspect and trim a withdrawal selection across pages and filters. Returning to results restores the previous filters and page.

- Added **Select page** and **Clear page** to the archive grid and list. The controls apply to the current filtered page and preserve selections elsewhere in the collection.

- Fixed bulk selection staying disabled after opening a populated normal shared stash tab.

- Added bulk selection on writable v105 storage grids. Select the inventory, personal stash, cube contents, all character containers or the current shared tab. The menu shows available counts and skips the Cube itself.

- Remember manually selected stock D2R installations across launches in portable settings beside the executable. Preferences are version-specific and automatic discovery resumes if a saved installation is unavailable or incompatible.

- Added a folder picker beside **D2R location** in storage, import, withdrawal, and sorting rules. A pasted `D2R.exe` path and an exported root containing `data/global/excel` also work. A successfully opened game installation is available to other windows for the matching save version during the session.

- Added a Windows x64 portable packaging script. It builds the desktop app and inspector with static libraries, checks their DLL imports, and creates a ZIP with documentation, notices and the exact source revision.

- Added **Check files** and `--archive-preview-gomule` to validate GoMule stashes before import. The report identifies ready items, earlier imports, empty files, and per-file errors. The test suite now covers importing and sorting one collection before exporting items to both a hero and a Warlock stack tab.

- Added drag and drop between visible storage grids. Drag a marked item to move the selection, or drag an unmarked item to move it alone. The target grid is highlighted and the move opens the placement preview.
- Replaced the stacked items list with paged icons, counts and item tooltips. The **All** button fills in the quantity of the selected rune or gem stack.

- Added **Move to...** and `--move-batch` for direct v105 transfers between characters, between a character and shared storage, and across tabs of a single shared stash. Supports partial rune and gem stacks, a graphical placement preview and copy-only export with a final input check. Direct moves leave the archive untouched.

- Added batch withdrawals from the archive to Warlock rune and gem stacks in the desktop app and CLI. Preview shows current, incoming and final quantities. An incompatible item, ambiguous destination stack or total above 99 blocks the entire batch before any archive items are withdrawn.

- Added pinned property conditions and named searches in the desktop archive. All conditions must match. Searches travel with archive backups, and conflicting edits are detected before replacement or deletion.

- Added live archive filtering by a numeric property with optional inclusive bounds. Grid cards and the list show matching values in descending order. Resetting filters preserves the withdrawal selection. The CLI supports the same comparison with `--archive-list --property`.
- Added total, occupied and empty socket counts to property search and socket occupancy to item popups. The archive reuses visible sprites and keeps searchable properties in memory between filter changes.

- Added fields for building sorting rules and a read-only preview of category counts before applying a draft.

- Added a read-only withdrawal preview for character inventory, personal stash, Horadric Cube, and writable shared tabs. The desktop grid and CLI report use the same placement rules as withdrawal.

- Added unique and set item names, required levels from their definitions, and set names to item previews. The archive can search those names in existing collections. Added shared-tier unique and set sprites from the installed D2R archives.

- Added a graphical archive browser with D2R item sprites, quality colors, name search, and a quality filter. Grid and list views share selection and sorting categories.
- Replaced system item tooltips with a shared, buffered popup that displays quality, item information, and properties without fade animations.

- Added separate storage windows with filename titles, a window switcher, cascade, and side-by-side arrangement when space permits.
- Added hover tooltips for storage tiles and equipment, right-click details for grid items, and a clear-selection button. Item clicks repaint only the affected grid area with buffering.
- Preserved per-item graphic indices in v99 and v105 and used them to display the five D2R ring variants.

- Enabled local D2R HD artwork by default in Storage preview, with game backgrounds for the inventory, cube, personal stash, and shared stash and base-item sprites for gear, runes, and other items. Custom PNG folders remain available.

- Added direct opening of offline character and shared stash files from the Windows app. BetterMule detects local D2R installations and reads the matching v99 or v105 tables directly from CASC for storage previews, GoMule import, sorting rules, and withdrawals.

- Added verified, standalone SQLite archive backups through the Windows app and CLI. Each backup includes the collection, sorting rules, gold balances, and recoverable transfers.

- Added deposit recovery to Item history. It can re-export the saved result of character, shared tab, and stack deposits alongside the existing withdrawal recovery.

- Added read-only mercenary gear and per-corpse item lists for v99 and v105 characters in the desktop app and CLI.

- Added read-only equipment slots, both weapon sets, and a belt grid for offline v99 and v105 characters. Item details now include defense, durability, and separate set and runeword stats.

- Extended the gold bank to offline v105 character wallets and personal stashes. Transfers respect save-side ceilings and preserve all other stats and items.

- Added the archive gold bank with exact decimal balances for all four offline era and mode profiles. Gold deposits and withdrawals use local shared stash copies and record recoverable exports.

- Added the Horadric Cube preview and v105 archive transfers in both directions. The app checks cube ownership and available cells before writing a withdrawal.
- Added local PNG artwork for inventory, cube, personal and shared stash grids and base item sprites. Artwork stays outside the application bundle.

- Added partial and full rune and gem stack deposits from writable v105 advanced tabs. The desktop preview and CLI archive each unit separately and preserve other entries and tabs.

- Added batch deposits from writable normal v105 shared stash tabs through the Storage preview and CLI. Exported copies keep the original filename and preserve the other tabs byte for byte.

- Added withdrawal history to the Windows app. It lists recorded destinations and item counts and can export any recorded copy into a new folder, including after a restart or an earlier export failure.

- Added a Windows sorting-rule editor that loads existing rules and immediately updates archive categories when applied. The editor uses the command-line rule syntax and detects rule changes made elsewhere while it is open.

- Added batch withdrawal in the Windows desktop app. Archive selections persist across categories, searches, and pages. Items can be placed in a v105 character's inventory or personal stash, or in a writable normal shared stash tab. The app exports a new save copy and can retry a failed export.

- Added a read-only C++ inspector for the Diablo II: Resurrected character and shared stash headers.
- Added item-list counts and read-only decoding for supported compact items, including advanced stash stack fields.
- Added format checks for partial and truncated lists and documented the Windows graphical interface for the first release.
- Added an experimental v105 compact-item transfer between the character inventory and normal shared stash tabs. The command publishes a new save pair and preserves the input files.
- Verified the prototype's forward output against D2SSharp and verified a byte-for-byte reverse transfer on a Warlock test pair.
- Verified both transfer directions in D2R 3.0.91735 using an isolated offline save profile.
- Added read-only v105 equipment inspection with externally supplied D2R tables, including item properties, durability, socketed items, set bonuses, and runeword stats.
- Checked two complete v105 character item lists against D2SSharp and added regression tests for mixed and truncated lists.
- Added equipment transfers on v105 copies with the matching game tables. Placement uses each item's width and height, and the original item and socket records are carried together.
- Added transfers between personal and shared stashes and checks for fragmented destination space.
- Verified a socketed runeword transfer in both directions against D2SSharp and in an isolated offline session of D2R 3.0.91735.
- Added transactional SQLite deposits from character inventories and personal stashes, archive listing, and repeatable export of the edited character copy.
- Tested duplicate retries, concurrent deposits, and rollback after a forced failure in the middle of a batch.
- Added batch withdrawals from the SQLite archive into v105 inventories and personal stashes, including recoverable export and migration of existing archives.
- Verified rollback for insufficient space and simulated database failure, preserved socketed records, and two-item export parity with D2SSharp.
- Added batch archive withdrawals to writable normal shared stash tabs, preserving other tabs and using the existing recovery and re-export flow.
- Verified shared stash profile isolation, migration from existing archives, and export parity with D2SSharp. D2R 3.0.91735 displayed both withdrawn items on the selected shared page in an isolated offline session.
- Added read-only import of a GoMule v105 stash or a folder of stashes with per-file results, era and mode validation, and safe retries by source path.
- Verified that BetterMule imports socketed equipment from the official GoMule R5.10 writer and that GoMule reads the item in the exported character's personal stash.
- Added virtual archive categories with ordered rules for item types, base codes, quality, and item levels. Added category counts and filtered item lists.
- Verified rule precedence, archive upgrades, rollback on a failed rule update, and category counts for 36,000 synthetic items imported from 30 stashes.
- Added a native Windows desktop preview with read-only archive browsing, virtual category counts, paginated results, and live search by item code or archive ID.
- Checked opening, category changes, pagination, search, and refresh in the Windows desktop preview with a 3,600-item test archive.
- Added a GoMule import screen with profile selection, background import, per-file results, and automatic archive refresh. The desktop and command-line tools share the same import service.
- Added a read-only character storage preview with inventory and personal stash grids, item footprints, and item details.
- Checked a four-cell socketed item on a synthetic save and 34 stored items on a public v105 reference save in the Windows preview.
- Extended Storage preview to shared stash files with a tab selector, normal tab grids, advanced stack counts, and withdraw-only labels.
- Checked normal, empty, stacked, and Chronicle tab views on a public v105 shared stash and switched back to a character in the same window.
- Added complete v99 item decoding with version-matched tables, v99 shared-stash previews, and same-version transfers for format-1 v99 normal pages.
- Added rune, gem, and materials filters in the advanced stash preview and CLI extraction of one rune or gem from a v105 stack.
- Matched both exported files byte for byte with D2SSharp for a v99 jewel transfer and a v105 Um rune taken from a stack.
- Added multi-item deposits from the v105 character grids. The archive uses its existing sorting rules and the preview opens a separately exported save copy.
- Checked a two-item desktop deposit across the inventory and personal stash, category assignment, preserved socket records, and byte-identical recovery export.
- Added the initial format compatibility table, roadmap, and build instructions.
- Licensed BetterMule under GPL-3.0-or-later.
