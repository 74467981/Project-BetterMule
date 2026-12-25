# BetterMule

BetterMule is a standalone offline item manager in development for Diablo II: Resurrected on Windows. The goal is to replace GoMule for day-to-day collection management, with automatic sorting and a graphical workflow for importing, browsing, and moving items.

[Download BetterMule 0.1.0 Beta 1 for Windows x64](https://github.com/74467981/Project-BetterMule/releases/tag/v0.1.0-beta.1) · [Руководство пользователя на русском](USER_GUIDE.ru.md)

## Current milestone

The C++ command-line inspector checks character saves and lists shared stash tabs. With `--items`, it reads the declared item count and supported compact records such as runes, gems, and potions. With matching game tables it also reads v99 and v105 equipment, affix stat values, and socket contents. It stops that list at the first unhandled record and reports how many entries it decoded. Inspection opens saves read-only.

The experimental transfer command moves a single supported item between a v99 or v105 offline character's inventory or personal stash and a writable normal tab of a matching shared stash. It can also take one rune or gem from a v105 stack. It publishes the resulting save pair in a new directory and preserves the item's encoded properties and socket contents.

The equipment check moved a 1×4 runeword staff with two socketed runes between the personal and shared stashes in a mixed save with 56 top-level items. Both directions matched D2SSharp byte for byte. D2R build 3.0.91735 opened each exported pair and showed the same runeword, properties, and runes after the return.

The internal SQLite archive accepts batches from character saves and writable shared stash tabs. It can withdraw batches to a character's inventory, cube, personal stash, ordinary shared tabs, or Warlock rune and gem stacks. It stores complete item records and edited save snapshots. A withdrawal of two socketed items into a v105 shared stash matched D2SSharp byte for byte. D2R build 3.0.91735 displayed both items on the selected shared page in an isolated offline session.

Each collection is stored in one SQLite archive. Sorting rules organize its items into virtual categories that grow as items are added. One rule can collect runes, gems, or an entire family of equipment across the collection. Rule updates apply to existing items and future imports and deposits. Game-format copies are created on demand when you withdraw items for a character or shared stash.

The automated release check imports 10,240 items from 32 synthetic GoMule stashes, applies sorting rules, and reopens the saves exported to a character, the fifth shared page, and the Warlock rune and gem stacks. It checks the remaining category totals, repeated imports, and the original files. The check runs through the command-line inspector without starting D2R.

The Windows desktop preview opens an existing BetterMule archive or imports a GoMule collection into an existing or new archive. Browse the grid by category and quality, search by name, code or ID, and compare items by a numeric property.

| Input | Verification | Item transfer |
| --- | --- | --- |
| Character `.d2s` v99 and v105 | Complete item lists with matching tables | Experimental same-version transfers to and from writable normal tabs. Equipment requires tables. |
| Shared stash `.d2i` format 1, item version 99 | Three ordinary stash pages with compact and extended records | Experimental for writable normal tabs with a v99 Expansion character. |
| Shared stash `.d2i` format 2, item version 105 | Ordinary pages and Reign of the Warlock stacks | Experimental for writable normal tabs. The archive supports rune and gem stack deposits and withdrawals with matching tables. |
| GoMule `.d2x` v105 | Official GoMule R5.10 writer and round-trip tests | Read-only import into the internal archive. Matching tables required. |

## Portable Windows preview

Extract the entire Windows x64 ZIP to a folder where you can write files and open `BetterMule.exe`. The package targets 64-bit Windows 10 and 11. It includes the Russian user guide, command-line inspector, changelog, license, third-party notices and the source revision in `BUILD.txt`. D2R game tables and artwork are read from your local installation or supplied folders.

On first use, open a copy of an offline character or stash. Leave **D2R location** blank to try automatic detection. If the game is elsewhere, click **Browse** beside **D2R location**, select the folder containing `D2R.exe`, and choose **Load preview**.

To build a portable ZIP, set up the compiler, static libraries and pinned CascLib described below. Run the packaging script from a committed source tree.

```powershell
.\scripts\Build-Portable.ps1
```

The script builds both executables, checks their imported DLLs, then prints the SHA-256 of the ZIP in `build/portable`. The filename includes the Git revision. The preview ZIP contains no game files or sample saves.

## Build and run

Build from the repository root in PowerShell with a C++20-compatible MinGW-w64 compiler and the SQLite development library. For a shared-library build, keep the SQLite DLL on PATH or next to the executable.

```powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++20 -Wall -Wextra -Wpedantic -municode src/inspect.cpp src/items.cpp src/game_tables.cpp src/save_format.cpp src/transfer.cpp src/archive.cpp -lsqlite3 -o build/bettermule-inspect.exe
.\build\bettermule-inspect.exe 'C:\path\to\offline-copy.d2s'
.\build\bettermule-inspect.exe --items 'C:\path\to\shared-stash-copy.d2i'
```

For extended v99 or v105 item inspection, supply a folder containing that save version's D2R data tables `armor.txt`, `weapons.txt`, `misc.txt`, `itemtypes.txt`, and `itemstatcost.txt` from an exported `data/global/excel` directory. The project does not distribute game tables.

```powershell
.\build\bettermule-inspect.exe --items 'C:\path\to\offline-copy.d2s' --tables 'C:\path\to\exported\data\global\excel'
```

In the stat output, group 0 is the main stat list, groups 1 through 5 are set bonuses, and group 6 is the runeword. Nested item rows are socket contents. The development check matched 126 item records, including sockets, and 225 serialized stat values against D2SSharp.

Run the format checks with Python 3:

```powershell
python tests/check_item_inspector.py build/bettermule-inspect.exe
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isrc tests/check_filters.cpp src/items.cpp src/game_tables.cpp src/save_format.cpp src/transfer.cpp src/archive.cpp -lsqlite3 -o build/check-filters.exe
.\build\check-filters.exe
```

## Windows desktop preview

Run `BetterMule.exe` and choose **Open file** to open an offline character (`.d2s`), a shared stash (`.d2i`), or a BetterMule archive. You can also drop the file onto the main window or pass its path as the executable's argument.

Each save opened from the main window has its own movable, resizable window with the save filename in its title. Use **Storage windows** to open another save, restore a minimized window, or arrange the open windows. **Tile side by side** is available when the monitor can fit the windows at their minimum sizes. **Cascade storage windows** works in a smaller space. Use **Browse** in a storage window to replace the save in that window.

Leave **D2R location** blank for automatic detection. BetterMule reads its tables from the installed game archives using CascLib. Click **Browse** to choose an installation folder, or paste the full path to `D2R.exe`. Use a Reign of the Warlock installation for v105 or a pre-Warlock installation for v99. For modded saves, choose the matching exported tables folder or the exported root containing `data/global/excel`.

BetterMule remembers a manually chosen stock installation once its tables load successfully. It keeps separate `D2R-v99.location` and `D2R-v105.location` files beside the executable and tries the corresponding saved path before scanning on the next launch. If the game has moved or been updated to an incompatible version, BetterMule resumes automatic detection. With a read-only application folder, the selection lasts for the current session. BetterMule reads the game installation and previewed saves without changing them.

To build the desktop app from source, use MinGW-w64 with static SQLite and zlib, and CMake. Fetch the pinned CascLib source and apply the read-only access patch once.

```powershell
New-Item -ItemType Directory -Force build | Out-Null
git clone https://github.com/ladislav-zezula/CascLib.git build/CascLib
git -C build/CascLib checkout --detach bb758eab13ca4decf8327551ba4021c67008b9c4
git -C build/CascLib apply ../../patches/casclib-read-only.patch
cmake -S build/CascLib -B build/casc-native -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release -DCASC_UNICODE=ON -DCASC_BUILD_SHARED_LIB=OFF -DCASC_BUILD_STATIC_LIB=ON '-DCMAKE_POLICY_VERSION_MINIMUM=3.5' -DZLIB_USE_STATIC_LIBS=ON
cmake --build build/casc-native --parallel
windres -I src src/desktop.rc -O coff -o build/desktop-res.o
g++ -std=c++20 -Wall -Wextra -Wpedantic -municode -mwindows -static -DUNICODE -D_UNICODE -DCASCLIB_NO_AUTO_LINK_LIBRARY -isystem build/CascLib/src src/desktop.cpp src/desktop_game_data.cpp src/character_view.cpp src/item_view.cpp src/storage_artwork.cpp src/items.cpp src/game_tables.cpp src/save_format.cpp src/transfer.cpp src/archive.cpp build/desktop-res.o build/casc-native/libcasc.a -lz -lwininet -lws2_32 -lsqlite3 -lcomctl32 -lcomdlg32 -lgdi32 -lshell32 -lwindowscodecs -lole32 -lmsimg32 -o build/BetterMule.exe
.\build\BetterMule.exe
```

Paste an archive path into **Archive file** and choose **Open file**. The archive opens as a grid with game sprites and quality colors. Choose **All profiles** or narrow the archive to a specific game profile. Category counts reflect the chosen profile. Combine it with a category, quality or search by base name, unique or set item name, set name, item code, or exact archive ID. Hover over a card for its properties and profile. Click a card to add or remove it from the withdrawal selection. Each item occupies its own card, and selections follow you between pages and filters, including profile changes. **List view** switches to the table and keeps the filters and selection. Use **Previous** and **Next** to browse. Press **Ctrl+F** to focus search or **F5** to refresh after a command-line change. Saved filters can be used with any profile.

Use **Select page** to mark the current page of filtered results in either view. Once every item on that page is selected, **Clear page** clears those marks. Selections from other pages and filters stay in the batch. **Review batch** shows every selected item together, with totals by profile and item format across all pages. The **Profile** column in list view shows the mode for each item. Click a card or uncheck a row to remove its mark. Use **Clear group…** to clear marks for one profile and format. A profile containing both versions also offers **All formats**. **Back to results** restores the filters and browsing position.

Use **Any format** to narrow the collection to v99 or v105. Category counts reflect the selected profile and format. The format choice combines with saved filters and is cleared by **Reset filters**.

Use **Hide empty** to show only categories with items in the selected profile and format. **All items** and the current category stay visible. A saved filter can still open an empty category. The switch applies during the current session.

Open the arrow next to **Select page** to select all results, clear their marks, or invert the marks across all pages. Inverting selects each unmarked result and clears each marked result. Use it to mark a few exceptions, then select the remaining items. These actions use the current filters and keep marks on items outside the results. The sidebar counts marks inside the current results and shows when other marked items are outside the filters.

Use **Item report…** to save a UTF-8 text report of all filtered results, including other pages. In **Review batch**, it exports the entire withdrawal batch instead. Each entry includes the item name, code, quality, level, category, archive ID, profile and decoded properties where available. Choose a new filename to keep earlier reports.

Use **Collection…** to browse the unique and set catalog. Choose **All profiles** for combined progress or choose an Expansion or Warlock profile in Softcore or Hardcore. Search by item name, set or base code, and filter by ownership or item type. Selecting an owned entry shows its archive IDs in the selected profile. Choose **Show copies** or double-click the entry to inspect those copies. **Back to results** restores the previous browse or batch view and keeps your withdrawal selection. **Export text report** saves the full collection summary for the selected profile, including all missing items, independent of the search, ownership and type filters. All profiles use the same catalog from the loaded tables, which skips disabled, non-spawnable and Chronicle-excluded entries where those flags exist. Progress can vary with the table version and unidentified records.

In **Review batch** or the copies view, choose **Compare by** to sort items by a numeric property in either grid or list view. A dash marks an item without that property. Those items remain available at the bottom. Choose **Archive order** to clear the comparison.

The archive uses the same drawn item popup as the inventory and stash, with color for the item quality and separate sections for identity and properties. The popup appears after a short hover and closes without a fade. When local game data is unavailable, the archive still displays stored codes, qualities, and levels and allows item selection.

The archive loads matching game data separately for v99 Expansion and v105. Use **Item data…** to choose either version's installation or matching exported tables. BetterMule remembers these choices in `Archive-data-v99.location` and `Archive-data-v105.location` beside the executable. Keep those files with the executable when updating to a new portable folder. If a selected folder moves or becomes unreadable, BetterMule tries the default sources for that version, including automatic detection. **Reset archive data choices** restores the default sources for both versions. In a read-only application folder, changes apply for the current session. A mixed archive uses the appropriate tables for each item's name, tooltip, and property filters. The popup identifies the item's version. BetterMule can load sprites from a detected local D2R installation while using exported tables for item properties.

### Compare items by property

To find rings with at least 25% fire resistance, type `rin` in **Search items**, open **Any property**, choose **Fire resistance (%)**, and enter `25` in **Min**. You can also use a category such as **Rings** if you have one. Leave either bound blank for an open range. Both bounds include the number you enter.

The grid shows the highest matching values first. When all matches are nonnegative and at least one is positive, the bar under each card compares its value with the highest value in the filtered results. **List view** shows the same order in the **Value** column. **Reset filters** clears the search, category, quality and property filters. Items marked for withdrawal stay selected, even when hidden by a filter.

The property picker uses the local game tables and lists properties found in the archive, including item level, defense, quantity, and total, occupied and empty sockets. Each main or runeword stat is checked individually. For repeated stats, the highest value inside the range wins. The filter excludes conditional set bonuses and the stats of socketed items. It does not calculate equipped character totals. If a record cannot be decoded, the desktop keeps its basic details and reports the number of affected items.

### Combine and save filters

1. Choose **Faster cast rate (%)**, enter `10` in **Min** and click **+ Pin**.
2. Choose **Fire resistance (%)** and enter `25` in **Min**. Each result must meet both conditions. Cards show fire resistance, highest first.
3. Use **+ Pin** again to add more requirements. Open **Pinned** to review them and click a condition to remove it. With the property picker cleared, the last pinned condition determines the order.
4. Enter a name in **Filter name** and click **Save**. Choose a saved name and click **Load** to run the search again. The last condition opens in the editable fields. Earlier conditions remain pinned.

The desktop stores the category, search text, quality and numeric conditions in the current archive. The withdrawal selection stays separate. **Reset filters** clears the current search and retains saved filters. Saving over a name or using **Delete** asks for confirmation. If another window changed the saved filter, press **F5** to refresh before retrying. Archive backups include saved filters.

### Import, sort and withdraw

Choose **Import GoMule**. Enter the destination archive and a `.d2x` file or folder, then choose the collection's Expansion or Warlock and Softcore or Hardcore profile. **Check files** shows which stashes are ready, already imported, empty or failing validation before you commit the import. **Import items** reads and validates the files again and reports the outcome for each one. **Back to archive** shows the updated collection.

Open **Sorting rules**, enter a category and any conditions, then choose **Add rule**. The rule goes to the bottom of the editable draft. For example, enter `Runes` as the category and `rune` as the type code. Blank conditions match any value. Put specific rules first, since the first match sets the category.

Choose **Add starter rules** to add categories for runes, gems, jewelry, charms, sets, uniques, weapons, armor and potions. The editor places them before the first active `*` rule so an existing catch-all leaves room for the new categories. The starter rules use item types and require matching game tables. Preview the categories and apply the draft when ready.

Place the cursor on a rule or select its line, then use **Move up** or **Move down** to change its priority. Comments and blank lines stay in place in the draft. Use **Preview categories** to check the new order, then **Apply rules** to save it to the archive.

Use **Enable / disable** on a rule to pause it or restore it in the same position. Disabled rules start with `# disabled: ` and are skipped in previews and sorting. You can move them like active rules. Their state is preserved in the archive and exported files.

Use **Export…** to save the current draft as a new UTF-8 `.txt` file. **Import…** loads a rule file into the editor and replaces the current draft. You can undo that replacement with **Ctrl+Z**. The rule order, comments and blank lines are preserved in the file. Imported rules take effect only after **Apply rules**. The same file format works with the command-line inspector.

Applying rules also saves their text in the archive, so comments and blank lines return when you reopen the editor. Older archives display their existing rules in the default format until rules are saved again.

Choose **Preview categories** to compare the draft with the active rules. An arrow shows the current and draft totals when a category changes size. The footer counts how many items would change category. Select a category, then choose **Incoming by source** or **Outgoing by destination** under **Show** to see where each group of items comes from or goes. **Draft contents** shows all items that would be in the selected category. Categories that would lose all their items stay visible in the preview. Close the preview to return to the draft. Use **Apply rules** to save the draft for the current collection and future imports and deposits. Apply an empty draft to clear the rules. If the draft has changed, **Back to archive** and closing BetterMule offer **Apply rules**, **Discard edits** and **Keep editing**. If applying fails, the editor stays open with the draft and the error. The CLI command `--archive-preview-rules` shows the category totals. [Command-line rules format](#sort-the-archive)

In either movement view, double-click a row or select it and choose **Open related category**. The preview opens the source or destination in the opposite view and selects the same group of items there.

To withdraw items, check rows in the archive and click **Withdraw selected**. The selection follows you across categories, searches, and pages. Enter the destination save and a new export folder. Select **Inventory**, **Personal stash**, or **Horadric Cube** for a v99 Expansion or v105 character save. For cube withdrawals, the character must already have the cube in the inventory or personal stash. To use a shared stash, select **Shared stash**, click **Read shared tabs**, and pick a writable tab. Keep the shared stash's original filename so BetterMule can identify its era and mode. Use game tables matching the destination's version.

Use **Choose save…** to select a loaded character or shared stash from the open storage windows, or browse for a save. The menu shows how many marked items match each open save's profile and format, with the most matches first. Use **Preview placement** to check space and tab restrictions. An open storage window supplies its game data location. If the stash is already open on a writable tab, that tab is preselected.

Choose **Preview placement** to check the whole batch before withdrawing. For ordinary tabs and character storage, the grid shows occupied cells in gray and incoming items in blue. The accompanying list names each item and gives its position. The preview reads the archive and save without changing them.

When placing items in archive order leaves some without room, BetterMule also tries placing larger items first. This can leave the small gaps available for runes and other one-cell items.

If the selected ordinary shared stash tab has insufficient space, **Preview placement** checks the other writable ordinary tabs of the same format in tab order. When one fits the batch, BetterMule selects that tab and shows the placement. **Withdraw items** uses the tab currently selected in the panel.

If no ordinary tab fits the whole batch, the preview selects the writable ordinary tab of the same format that fits the most items. It keeps the current tab when it ties for the most space for this batch. **Withdraw N that fit** exports the items shown and leaves the rest marked in the archive.

If the batch contains items from other profiles or save versions, the withdrawal panel shows how many match and lists the other groups. Choose **Use matching items** to preview and withdraw only the compatible items for this destination. The other items stay marked. After the export, enter the next destination and a new export folder, or return to the archive to review the remaining marks.

For a Warlock shared stash, choose **Tab N · Rune and gem stacks** to return loose runes and gems together. In a mixed selection, **Use matching items** keeps equipment and other excluded items marked for another destination. **Preview placement** shows current, incoming and final counts. Missing stacks are created automatically. BetterMule rejects a withdrawal if a stack would exceed [99 units](https://www.theamazonbasin.com/wiki/index.php/Reign_of_the_Warlock). This requires v105 tables with `AdvancedStashStackable`.

A mixed withdrawal matched D2SSharp byte for byte. In an isolated offline session, D2R 3.0.91735 displayed four Um runes after adding two to an existing stack, one El rune and two Chipped Amethysts in newly created stacks. BetterMule read the same quantities from the file D2R wrote on **Save and Exit**.

The withdrawal places the confirmed items in the destination and exports the edited save in the new folder's `saves` directory. Those items must fit and match the destination's era and mode. If the destination changed after preview, reload it and preview again. If export fails after the archive records the withdrawal, choose a new folder and click **Retry export**.

In the withdrawal panel or **Item history**, use **Choose parent…** to pick an existing folder. BetterMule fills in a new subfolder name, adding a number if needed. You can edit the path before exporting. The subfolder is created when the copy is saved.

After a successful withdrawal, **Open last export** opens the new copy in a BetterMule storage window. A newly opened shared stash copy starts on the tab that received the items. The window title shows **Exported copy** and the export folder name to distinguish copies of the same save.

If items are still marked, click **Use last export** to use the new copy for the next withdrawal. If the export folder field is empty, BetterMule suggests a new folder beside the previous export. You can edit the path before withdrawing. The copy is also available under **Choose save… → Last export**. When the selected tab is a rune and gem stack tab and the remaining items that match this save all need ordinary storage, BetterMule selects the first writable ordinary tab of the same format, if available. You can change the tab and preview placement before exporting.

Open **Item history** and choose **Withdrawals** or **Deposits** to recover a save copy. Each list shows its own batch numbers, filenames, destinations or sources, and item counts. Select a row, enter a new export folder, then click **Export save copy**. This publishes the recorded copy with no changes to the archive. **Open last export** opens it in BetterMule and selects the recorded shared tab when applicable. Deposits from characters, normal shared tabs, and rune or gem stacks all have recoverable copies. GoMule imports preserve their sources and produce no edited save. The command-line equivalents are `--archive-export-withdrawal` and `--archive-export`.

### Back up an archive

Open the archive and choose **Back up archive**. Enter a new backup folder and click **Create backup**. BetterMule captures the committed SQLite state, including items, rules, gold balances, and recorded save copies, and checks the result before publishing a standalone `.sqlite3` file. Open that file as an archive to browse or recover the backed-up collection. Backups are created on demand. [SQLite Online Backup API](https://www.sqlite.org/backup.html)

```powershell
.\build\bettermule-inspect.exe --archive-backup 'test\BetterMule.sqlite3' 'test\collection-backup'
```

### Gold bank

Open an archive and choose **Gold bank**. Enter the path to a local character save or a shared stash with its original filename and click **Read save**. Select the wallet, personal stash, or a supported shared tab, enter a gold amount and a new export folder, then choose **Deposit to bank** or **Withdraw from bank**.

The archive keeps exact decimal balances for Expansion Softcore, Expansion Hardcore, Warlock Softcore, and Warlock Hardcore. The bank has no game-defined storage limit. Each transfer records the balance change and an edited save copy in one transaction. If an export fails, select its entry under **Recorded transfers** and use **Export saved copy** with a new folder. Use the exported copy for later operations. BetterMule treats byte-identical input as the same snapshot.

Use **Choose parent…** to suggest a fresh folder for a gold transfer or recovery. **Open last export** opens the resulting copy and selects the corresponding shared tab when applicable.

Character transfers support offline v105 saves. BetterMule uses a conservative wallet ceiling of 10,000 gold per character level and a personal stash ceiling of 2.5 million. Shared stash transfers support ordinary writable tabs in v99 and the first ordinary tab in v105. The app uses a 2.5 million withdrawal ceiling per v99 tab and a conservative 2.5 million combined ceiling for v105 until its higher in-game cap has been verified. These ceilings apply to writing game saves.

```powershell
.\build\bettermule-inspect.exe --archive-gold-balance 'test\BetterMule.sqlite3' ModernSharedStashSoftCoreV2.d2i
.\build\bettermule-inspect.exe --archive-gold-transfer 'test\BetterMule.sqlite3' 'test\ModernSharedStashSoftCoreV2.d2i' 1 deposit 100000
.\build\bettermule-inspect.exe --archive-export-gold 'test\BetterMule.sqlite3' 1 'test\after-gold-transfer'
.\build\bettermule-inspect.exe --archive-gold-transfer 'test\BetterMule.sqlite3' 'test\Hero.d2s' wallet withdraw 50000
```

Open an offline v99 or v105 `.d2s` or `.d2i` file. A character shows the inventory, personal stash, and 3×4 Horadric Cube grid. The tab selector follows the file, including the five normal Warlock pages when present. The advanced section shows counts and can be filtered by **Runes**, **Gems**, or **Materials and consumables**. These filters correspond to views of the stored advanced section. Withdraw-only tabs are labeled. The Chronicle tab is identified in the selector, with collection details planned separately.

For a character save, switch **Character view** to **Equipment and belt**. Choose **Set I** or **Set II** to see either weapon pair. Hover over an equipped item or occupied belt cell to inspect it. The belt preview shows all sixteen possible positions, with quick-access slots on the bottom row. This view is read-only.

Choose **Mercenary** to inspect hireling equipment or **Corpses** to inspect the items recorded on each body. Use the **Body** selector when the save contains multiple bodies. Both views support v99 and v105 and only read the save. You can also list these sections with `--character-gear <character.d2s> --tables <directory>`.

Hover over a stored item to see its base name, quality, level, defense, durability, socket contents, and decoded stat values when present. Right-click a grid item to keep those details in the scrolling pane while you look at other items. Storage items occupy their actual footprint.

Use **Export report…** in a storage window to save a text report of the current view. Character storage lists inventory, personal stash and cube contents. Equipment and belt uses the active weapon set selector, and corpse reports use the selected body. Shared stash reports cover the current tab. On stacked tabs, the report includes quantities and all pages of the current category.

On a v99 Expansion or v105 character, or a writable ordinary shared stash tab, left-click eligible items to toggle their selection for sorting. **Clear selection** clears the marked items in the current window. Keep the shared stash's original filename. Enter the archive path and a new export folder, then choose **Deposit**. BetterMule applies the archive's rules to the batch and opens the edited save copy from the new folder. Use that copy to continue depositing from other tabs. If publishing the copy fails, use **Retry export** with another folder. You can also recover a committed batch later with `--archive-export`.

Use **Choose parent…** in a storage window to fill in a fresh export path under an existing folder. After a successful deposit, the window shows **Exported copy** and the export folder name in its title.

Use **Select…** to add eligible items from the inventory, personal stash, cube contents, all three character containers or the current shared tab. The menu shows how many items each choice will add. Bulk selection skips the Cube itself, and you can click individual items to adjust the marked batch before depositing or moving it.

The stacked items tab displays a grid with item art and counts. Hover over a cell for the item name and details. Filter by runes, gems, or materials and consumables. Use the arrow buttons or scroll over the grid to change pages. To deposit from a writable v105 tab, select a rune or gem, enter a **Quantity** or click **All**, then click **Deposit from stack**. Each unit becomes an individual archive item. The exported copy keeps any remaining units and removes the entry if the entire stack was deposited.

### Local game artwork

Leave **Artwork folder** blank to use the installed game's HD art automatically with game or exported tables. The inventory, Horadric Cube, and both stash grids use their in-game backgrounds. BetterMule uses the saved graphic index to select ring variants. Unique and set items show their English game names and named sprites where the game uses the same asset across base tiers. Upgraded items with tier-specific artwork use the sprite of their current base item. Artwork is read into memory from local CASC archives. BetterMule displays the standard grid or colored tiles for missing or unsupported art. [SpA1 format reference](https://github.com/dzik87/d2r-sprites/blob/main/d2r-sprites.py)

To use custom or Classic artwork, enter an **Artwork folder** in **Storage preview** and click **Apply artwork**. Crop each background PNG to the grid rectangle and name it `inventory.png`, `stash.png`, or `cube.png`. Use `shared-stash.png` for a separate shared stash background. Shared stash uses `stash.png` if its own image is missing.

Put transparent item PNGs in the `items` folder. For a numbered ring variant, use `items/rin1.png` through `items/rin5.png`. BetterMule falls back to the base code, such as `items/r01.png`, and then the base inventory image name from the game tables, such as `items/invr01.png`. Clear the path and apply again to restore automatic D2R art.

## Move items between storage windows

1. Open two different offline characters or one character and its matching shared stash. Use v99 Expansion on both sides or v105 on both sides. For a transfer between tabs of the same stash, open it once. Keep the original shared stash filename and use the same game tables in both windows.
2. Select items in the source grid, or select one rune or gem stack and specify **Quantity**. Clear any selection in the receiving window.
3. Drag an item onto a visible storage grid in another window, or click **Move to...** to choose a destination. Drag a marked item to move the entire selection. Drag an unmarked item to move just that item, or one unit from an unmarked stack. Press **Esc** during a drag to cancel. Use **Move to...** when moving between tabs of the same stash. Cube placement requires an existing cube. A Warlock stack tab accepts loose runes and gems together.
4. Review the destination. For a drag, the drop point picks the container and BetterMule chooses available cells. Blue cells show incoming items, gray cells are occupied, and the report lists each placement. For stacks, the preview shows the existing count, addition and final total.
5. Use **Choose parent...** to suggest a fresh export path, or enter a new folder under an existing directory. Choose **Export copies**. Both windows reload their edited files from the same `saves` folder and show the export folder name in their titles. A move between tabs produces one file. **Cancel** leaves the selection and originals intact.

Use the exported files together for subsequent moves. Mixing the old source with the new destination can duplicate items. Direct moves bypass SQLite and its history. The entire batch must fit, both saves must match in era and hardcore mode, and both inputs must still match the preview at export time. Transfers between separate shared stash files are unsupported.

The CLI also supports direct batches between offline v99 Expansion characters and ordinary v99 stash tabs. Both endpoints must use the same item format, era and mode, and the tables must match that version. The CLI accepts one-based item indexes and tab numbers. Use `character` as the source location for a hero, and `inventory`, `personal-stash` or `cube` as a hero destination. Quantity is 1 for a selection of loose items. This v105 example previews moving two units from stack 12 on tab 10 to tab 2 of the same test stash, then exports the result.

```powershell
$stash = 'test\ModernSharedStashSoftCoreV2.d2i'
.\build\bettermule-inspect.exe --move-batch $stash 10 12 2 $stash 2 --preview --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --move-batch $stash 10 12 2 $stash 2 'test\moved' --tables 'C:\path\to\excel'
```

Each CLI invocation reads the files anew. Moving two runes out and back on the public D2SSharp v105 fixture reproduced the original file byte for byte.

An isolated D2R 3.0.91735 test moved a runeword polearm and a socketed staff from a v105 character's personal stash to the second shared page. The game saved them on that page. BetterMule then used the game's saved pair to return both items to the personal stash. After the second in-game save, the shared page was empty and the two items retained their decoded properties and all five socket contents.

D2R 1.5.73090 loaded a v99 batch containing runeword armor and an Um rune on the third shared page. The game saved both items there. BetterMule read the saved pair, returned both items to the character's personal stash and preserved the two items that were already on the shared page.

After building the desktop resources and CascLib, run the Windows preview test with a hidden dialog and an in-memory bitmap.

```powershell
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -Isrc -static -DUNICODE -D_UNICODE -DCASCLIB_NO_AUTO_LINK_LIBRARY -isystem build/CascLib/src tests/check_move_preview.cpp src/desktop_game_data.cpp src/item_view.cpp src/storage_artwork.cpp src/items.cpp src/game_tables.cpp src/save_format.cpp src/transfer.cpp src/archive.cpp build/desktop-res.o build/casc-native/libcasc.a -lz -lwininet -lws2_32 -lsqlite3 -lcomctl32 -lcomdlg32 -lgdi32 -lshell32 -lwindowscodecs -lole32 -lmsimg32 -o build/check-move-preview.exe
.\build\check-move-preview.exe
```

### In-game release checks

Beta 1 was checked in D2R 3.0.91735 with an isolated v105 profile. BetterMule deposited two socketed items into its archive, then exported one to the character's personal stash and the other to shared page 5. After **Save and Exit**, BetterMule read both items at the expected positions with the same decoded properties and socket contents.

D2R 3.0.91735 also opened a v99 Expansion character and shared stash exported by BetterMule and rewrote both as v105. The exported armor and rune kept their positions and properties, and both files retained their item counts. A fresh round trip on the older D2R 1.5.73090 build remains pending.

Use an offline test profile with its own save directory. A minimal unpacked mod can isolate the profile without changing game data. For example, put a `modinfo.json` containing `{"name":"bmqa","savepath":"bmqa"}` in `mods/bmqa/bmqa.mpq` under the game installation and launch with `-mod bmqa -txt`. Put only test copies in the game's Saved Games folder under `mods/bmqa`, preserving the shared stash filename. Before pressing **Play**, verify the offline list shows only the intended test character. [D2R mod setup guide](https://eezstreet.github.io/d2rdoc/guides/getting-started.html)

## Experimental single-item transfer

Use offline test copies and keep the shared stash's original filename. Use `--items` to find the one-based tab and source item indexes. BetterMule chooses the first space that fits the entire item. The input pair stays intact and both new saves appear under `<new-directory>/saves`.

```powershell
.\build\bettermule-inspect.exe --transfer to-stash 'test\Hero.d2s' 'test\ModernSharedStashSoftCoreV2.d2i' 1 1 'test\forward'
.\build\bettermule-inspect.exe --transfer to-character 'test\forward\saves\Hero.d2s' 'test\forward\saves\ModernSharedStashSoftCoreV2.d2i' 1 1 'test\reverse'
```

For equipment or a mixed item list, pass `--tables <directory>` to both inspection and transfer. `to-stash` accepts a stored item from the character inventory or personal stash. `to-character` places it in the inventory and `to-personal-stash` places it in the personal stash. For a populated shared tab, inspect the new stash to locate the appended record before reversing the transfer.

Both item lists must decode completely. Use a character and stash with the same item format and retain the original stash filename for era and mode validation. The command keeps other tabs intact and rejects fragmented space too small for the selected item. Direct updates to the game save directory are pending.

On a v105 advanced tab, use `to-character` or `to-personal-stash` with `--tables` and the tab and item indexes reported by `--items`. Each transfer takes one rune or gem and decrements its stack. Taking the last item removes the stack entry. Deposit into advanced tabs and transfers of stacked materials are planned separately.

## Internal archive

Select one-based indexes from `--items` and pass them as a comma-separated list. The CLI accepts stored items from the inventory, personal stash, cube or ordinary shared stash of v99 Expansion and v105 offline saves. Supply matching `--tables` for equipment or a mixed item list. A single archive can hold both item formats. An older archive upgrades on its next successful write, with existing items treated as v105.

Withdrawals must match the item's format as well as its era and hardcore mode. Use `--archive-list <archive> --item-version 99` to list v99 items, including when searching properties with matching v99 tables.

```powershell
.\build\bettermule-inspect.exe --archive-deposit 'test\BetterMule.sqlite3' 'test\Hero.d2s' '1,4' --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-list 'test\BetterMule.sqlite3'
.\build\bettermule-inspect.exe --archive-export 'test\BetterMule.sqlite3' 1 'test\after-deposit'
```

For a shared stash deposit, pass the one-based tab number and item indexes. Export the reported batch with the same `--archive-export` command.

```powershell
.\build\bettermule-inspect.exe --archive-deposit-shared 'test\BetterMule.sqlite3' 'test\ModernSharedStashSoftCoreV2.d2i' 3 '1,4' --tables 'C:\path\to\excel'
```

For a stacked rune or gem, pass the one-based tab and item numbers followed by a quantity.

```powershell
.\build\bettermule-inspect.exe --archive-deposit-stack 'test\BetterMule.sqlite3' 'test\ModernSharedStashSoftCoreV2.d2i' 6 2 5 --tables 'C:\path\to\excel'
```

Use the item IDs from `--archive-list` for withdrawals. The destination can be `inventory`, `personal-stash`, `cube`, or a one-based writable shared stash tab number. Keep the shared stash's original filename so BetterMule can identify its era and hardcore mode. The items must match the destination's era and mode, and the full batch must fit before any items are marked withdrawn.

```powershell
.\build\bettermule-inspect.exe --archive-withdraw 'test\BetterMule.sqlite3' 'test\after-deposit\saves\Hero.d2s' personal-stash '1,2' --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-export-withdrawal 'test\BetterMule.sqlite3' 1 'test\after-withdrawal'
```

For a shared stash, replace the example tab number (10) and item IDs with your own. A stack preview prints one line per code, such as `stack=r22 before=2 added=2 after=4`. Use the batch number printed by the withdrawal for export.

```powershell
.\build\bettermule-inspect.exe --archive-preview-withdrawal-shared 'test\BetterMule.sqlite3' 'test\ModernSharedStashSoftCoreV2.d2i' 10 '1,2' --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-withdraw-shared 'test\BetterMule.sqlite3' 'test\ModernSharedStashSoftCoreV2.d2i' 10 '1,2' --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-export-withdrawal 'test\BetterMule.sqlite3' 2 'test\after-shared-withdrawal'
```

The export commands use the batch numbers printed by their respective deposit and withdrawal commands. SQLite commits each batch and its edited save copy together. Shared stash export preserves the original filename and the contents of the other tabs. Repeating the same operation on a byte-identical input returns the existing batch. Use the exported copy for later operations. If a copy exactly matches a previously used input, this prototype treats it as that input until the game saves a new snapshot. Each export writes to a new directory.

Existing archive databases upgrade during their next successful write. Other special tabs and direct updates to the game save directory remain unsupported.

### Search archive properties from the command line

Use a stat name from `itemstatcost.txt`, such as `item_fastercastrate`, `fireresist` or `maxhp`, or one of `item_level`, `defense`, `quantity`, `sockets`, `occupied_sockets` and `empty_sockets`. Optional `--min` and `--max` accept signed whole numbers in the same units as the desktop popup. For example, use `10` for 10% faster cast rate. Results are ordered by value descending and archive ID ascending for ties. Property searches open the archive read-only. The CLI reports a decoding failure with the affected item ID.

```powershell
.\build\bettermule-inspect.exe --archive-list 'test\BetterMule.sqlite3' --category 'Rings' --property fireresist --min 25 --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-list 'test\BetterMule.sqlite3' --property empty_sockets --min 4 --max 4 --tables 'C:\path\to\excel'
```

### Import a GoMule collection

Pass one `.d2x` file or a directory of stashes. A directory import reads its immediate files and leaves subfolders such as backups alone. Use a fixed copy of the collection so GoMule and BetterMule can track the items independently. Supply the matching D2R tables and choose `warlock-sc`, `warlock-hc`, `expansion-sc`, or `expansion-hc` for the whole run. BetterMule checks the era in each file and honors GoMule's `sc_` and `hc_` filename prefixes.

```powershell
.\build\bettermule-inspect.exe --archive-preview-gomule 'test\BetterMule.sqlite3' 'test\GoMule collection' warlock-sc --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-import-gomule 'test\BetterMule.sqlite3' 'test\GoMule collection' warlock-sc --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-list 'test\BetterMule.sqlite3'
```

The preview validates the records and checks earlier imports without creating an archive or writing items. It reports `ready_items` and returns a nonzero exit code when any file fails. The import commits each stash as a batch after all its records pass validation. A folder run continues past individual failures and reports them. Repeating an unchanged file at the same path returns its existing batch. Distinct paths are independent even when the files are byte-identical, so include only the intended collection files. A previously imported file that has changed in place is rejected to avoid reimporting its contents.

The importer supports version 105 GoMule stashes with individual items, including socketed equipment. Earlier formats and stacked records require further work. Use the existing withdrawal commands to place imported items into new save copies. The round-trip check imported a socketed runeword generated by the official GoMule writer and opened the exported character in GoMule. [GoMule source revision used for the check](https://sourceforge.net/p/gomule/git/ci/217e935f570d89de47b53c81863816ccccf89fda/).

### Sort the archive

Save these example rules as a UTF-8 file and adjust the categories to suit your collection. The first matching rule sets the item's category. Put narrower rules above broader ones.

```text
Chipped gems | type=gem0
Gems | type=gem
Runes | type=rune
Javelins | type=jave
Spears | type=spea
High-level uniques | quality=unique min_level=85
Set items | quality=set
```

```powershell
.\build\bettermule-inspect.exe --archive-set-rules 'test\BetterMule.sqlite3' 'test\rules.txt' --tables 'C:\path\to\excel'
.\build\bettermule-inspect.exe --archive-categories 'test\BetterMule.sqlite3'
.\build\bettermule-inspect.exe --archive-list 'test\BetterMule.sqlite3' --category 'Runes'
```

Each condition on a line must match. Use `type` for a type code from `itemtypes.txt` and `code` for an exact base item code such as `r01`. A type includes its subtypes, so `spea` also matches javelins unless an earlier rule catches them. Use `quality` with `low`, `normal`, `superior`, `magic`, `set`, `rare`, `unique`, `crafted`, or `tempered`. The `min_level` and `max_level` conditions are inclusive bounds on the stored item level.

Use `profile=expansion-sc`, `expansion-hc`, `warlock-sc` or `warlock-hc` to match a game profile. Use `item_version=99` or `item_version=105` to match the item's format. For example, `Legacy runes | code=r01 profile=expansion-sc item_version=99` matches only El runes from v99 Expansion Softcore saves. The desktop rule editor includes **Profile** and **Item format** selectors. Existing rules apply to all profiles and item formats unless these conditions are added.

The first successful write upgrades older archives to schema v10. Opening an upgraded archive requires a BetterMule build that supports v10.

Rules that use only exact item codes, quality, item level, profile, format or `*` can be previewed and applied without game tables. In the desktop rule editor leave **D2R location** blank, or omit `--tables` in the CLI. Rules using `type` need tables to expand subtypes. For a v99-only collection the desktop uses its v99 archive tables by default.

Blank lines and lines beginning with `#` are ignored. Unmatched items appear in `Unsorted`. Use `Other | *` as the last rule to give those items a custom category. Loading a new file replaces all rules in that archive. Loading an empty file clears them. Categories use the existing item IDs for withdrawals, and their counts exclude items already withdrawn.

## Roadmap

### First public beta

Beta 1 includes the portable Windows ZIP, SHA-256 and compatibility notes. The user guide ships in the ZIP. Release checks covered GoMule import, sorting, withdrawal, history recovery and in-game compatibility as described above. [Beta 1 release](https://github.com/74467981/Project-BetterMule/releases/tag/v0.1.0-beta.1)

1. Verify native save formats and test item transfers on copies in D2R.
2. Build the internal archive and recoverable transfers to and from offline saves.
3. Add folder-wide GoMule import and rule-based sorting in the internal archive.
4. Bring the offline workflow into the desktop app. Add character inventory, equipment, cube, personal and shared stash grids, including Warlock tabs. Support multi-select, batch deposit into sorting, preview of item placement, recoverable withdrawals, and visible undo or recovery options.
5. Extend automatic local D2R artwork with a Classic profile, unique and set item variants, and detailed item tooltips. Keep game artwork outside the source repository and releases.
6. Track the remaining GoMule workflows through release testing. GoMule includes project-based collections, an all-item view, a clipboard and gold bank, backup history, and Flavie reporting. GoMule lists DropCalc as a separate companion tool. [GoMule project overview](https://gomule.sourceforge.io/) · [D2R fork feature list](https://github.com/pairofdocs/gomule-d2r/tree/main/gomule#readme).

| Workflow | BetterMule status |
|---|---|
| Character and stash management | Direct v99 and v105 batch moves between characters, between a character and shared storage, and between tabs of one stash. v105 also supports rune and gem stacks. Equipment, belt, corpse and mercenary views are read-only. |
| Collection and projects | Rule-sorted internal archive, v105 GoMule import and saved desktop searches with multiple numeric conditions. Project profiles remain. |
| Save history | Copy-only exports, item history for deposits and withdrawals, and on-demand archive backups. Automatic backup retention remains. |
| Gold and reports | Gold bank with separate profile balances and recoverable exports. Text reports for save views and archive results, plus unique and set collection progress by profile from the loaded game tables. |

See [CHANGELOG.md](CHANGELOG.md) for milestones. The format work uses [D2SSharp](https://github.com/ResurrectedTrader/D2SSharp) as a reference. BetterMule was developed with AI assistance.

## License

BetterMule source code is available under [GNU GPL version 3 or later](LICENSE).

Dependency attributions are listed in [Third-party notices](THIRD_PARTY_NOTICES.md).
