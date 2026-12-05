# BetterMule

BetterMule is an offline item manager in development for Diablo II: Resurrected on Windows. The first release will have a graphical desktop interface for finding items, importing GoMule collections, sorting loot with rules you control, and returning items to a character or the shared stash.

## Current milestone

The C++ command-line inspector checks character save headers, file sizes, and checksums. It lists shared stash tabs and, with `--items`, reads the declared item count and supported compact records such as runes, gems, and potions. It stops that list at the first unhandled record and reports how many entries it decoded. It opens files read-only. Full item decoding, native save writing, and in-game validation are pending.

| Input | Checked with local D2R samples | Item transfer |
| --- | --- | --- |
| Character `.d2s` v99 and v105 | Header, checksum, character item-list counts, and supported compact prefixes | Pending |
| Shared stash `.d2i` format 2, item version 105 | Tab boundaries, item-list counts, and 55 compact entries from one advanced tab | Pending |
| GoMule archive `.d2x` | Pending | Pending |

## Build and run

Build from the repository root in PowerShell with a C++20-compatible MinGW-w64 compiler:

```powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++20 -Wall -Wextra -Wpedantic -municode src/inspect.cpp src/items.cpp -o build/bettermule-inspect.exe
.\build\bettermule-inspect.exe 'C:\path\to\offline-copy.d2s'
.\build\bettermule-inspect.exe --items 'C:\path\to\shared-stash-copy.d2i'
```

Run the format checks with Python 3:

```powershell
python tests/check_item_inspector.py build/bettermule-inspect.exe
```

## Roadmap

1. Verify native save formats and test item transfers on copies in D2R.
2. Build the internal archive and recoverable transfers to and from offline saves.
3. Add sorting rules and folder-wide GoMule import.
4. Release the Windows graphical interface with character and shared stash views, the archive, search, filters, and item images from the local game installation.

See [CHANGELOG.md](CHANGELOG.md) for milestones. The format work uses [D2SSharp](https://github.com/ResurrectedTrader/D2SSharp) as a reference. BetterMule was developed with AI assistance.

## License

BetterMule source code is available under [GNU GPL version 3 or later](LICENSE).
