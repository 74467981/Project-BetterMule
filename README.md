# BetterMule

BetterMule is an offline item manager in development for Diablo II: Resurrected on Windows. The first release will have a graphical desktop interface for finding items, importing GoMule collections, sorting loot with rules you control, and returning items to a character or the shared stash.

## Current milestone

The C++ command-line inspector checks character saves and lists shared stash tabs. With `--items`, it reads the declared item count and supported compact records such as runes, gems, and potions. With matching game tables it also reads v105 equipment, affix stat values, and socket contents. It stops that list at the first unhandled record and reports how many entries it decoded. Inspection opens saves read-only.

The experimental transfer command moves a single supported item between a v105 offline character's inventory and a writable normal tab of the matching shared stash. It publishes the resulting save pair in a new directory. A Warlock test pair made from local copies produced the same bytes as D2SSharp, including neighboring stash tabs. Diablo II: Resurrected build 3.0.91735 loaded the exported pair and showed the potion in the shared stash, then loaded the reverse transfer from its own rewritten saves and showed the potion in the character inventory.

| Input | Checked with local D2R samples | Item transfer |
| --- | --- | --- |
| Character `.d2s` v99 and v105 | Header and checksum, compact prefixes, and two complete v105 item lists with matching tables | Experimental for v105 compact-only item lists |
| Shared stash `.d2i` format 2, item version 105 | Tab boundaries, item-list counts, and 55 compact entries from one advanced tab | Experimental for normal tabs with compact-only item lists |
| GoMule archive `.d2x` | Pending | Pending |

## Build and run

Build from the repository root in PowerShell with a C++20-compatible MinGW-w64 compiler:

```powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++20 -Wall -Wextra -Wpedantic -municode src/inspect.cpp src/items.cpp src/game_tables.cpp src/save_format.cpp src/transfer.cpp -o build/bettermule-inspect.exe
.\build\bettermule-inspect.exe 'C:\path\to\offline-copy.d2s'
.\build\bettermule-inspect.exe --items 'C:\path\to\shared-stash-copy.d2i'
```

For extended v105 item inspection, supply a folder containing the matching D2R data tables `armor.txt`, `weapons.txt`, `misc.txt`, `itemtypes.txt`, and `itemstatcost.txt` from an exported `data/global/excel` directory. The project does not distribute game tables.

```powershell
.\build\bettermule-inspect.exe --items 'C:\path\to\offline-copy.d2s' --tables 'C:\path\to\exported\data\global\excel'
```

In the stat output, group 0 is the main stat list, groups 1 through 5 are set bonuses, and group 6 is the runeword. Nested item rows are socket contents. The development check matched 126 item records, including sockets, and 225 serialized stat values against D2SSharp. Transfer still uses the compact-only reader.

Run the format checks with Python 3:

```powershell
python tests/check_item_inspector.py build/bettermule-inspect.exe
```

## Experimental transfer

Use offline test copies and keep the shared stash's original filename. Use `--items` to find the one-based tab and source item indexes. The first free destination cell is chosen automatically. The input pair stays intact and both new saves appear under `<new-directory>/saves`.

```powershell
.\build\bettermule-inspect.exe --transfer to-stash 'test\Hero.d2s' 'test\ModernSharedStashSoftCoreV2.d2i' 1 1 'test\forward'
.\build\bettermule-inspect.exe --transfer to-character 'test\forward\saves\Hero.d2s' 'test\forward\saves\ModernSharedStashSoftCoreV2.d2i' 1 1 'test\reverse'
```

In this example tab 1 is empty before the first transfer. For a populated tab, inspect the new stash again to locate the appended record before reversing the transfer. Both item lists must decode completely. The prototype covers single compact items and preserves the other tabs as raw bytes. Extended items, stacks, personal stash transfers, and direct updates to the game save directory are pending.

## Roadmap

1. Verify native save formats and test item transfers on copies in D2R.
2. Build the internal archive and recoverable transfers to and from offline saves.
3. Add sorting rules and folder-wide GoMule import.
4. Release the Windows graphical interface with character and shared stash views, the archive, search, filters, and item images from the local game installation.

See [CHANGELOG.md](CHANGELOG.md) for milestones. The format work uses [D2SSharp](https://github.com/ResurrectedTrader/D2SSharp) as a reference. BetterMule was developed with AI assistance.

## License

BetterMule source code is available under [GNU GPL version 3 or later](LICENSE).
