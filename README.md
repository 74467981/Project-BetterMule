# BetterMule

BetterMule is an offline item manager in development for Diablo II: Resurrected on Windows. The first release is planned to import GoMule collections, sort loot using rules you control, and return selected items to a character or the shared stash.

## Current milestone

The C++ command-line inspector checks character save headers, file sizes, and checksums. It lists each shared stash tab's format, item save version, type, and size. It opens input files read-only. Its results describe file headers and tab boundaries. Full item decoding, save writing, and in-game validation are pending.

| Input | Checked with local D2R samples | Item transfer |
| --- | --- | --- |
| Character `.d2s` v99 and v105 | Header, size, checksum | Pending |
| Shared stash `.d2i` format 2, item version 105 | Tab headers and boundaries | Pending |
| GoMule archive `.d2x` | Pending | Pending |

## Build and run

Build from the repository root in PowerShell with a C++20-compatible MinGW-w64 compiler:

```powershell
New-Item -ItemType Directory -Force build | Out-Null
g++ -std=c++20 -Wall -Wextra -Wpedantic -municode src/inspect.cpp -o build/bettermule-inspect.exe
.\build\bettermule-inspect.exe 'C:\path\to\offline-copy.d2s'
.\build\bettermule-inspect.exe 'C:\path\to\shared-stash-copy.d2i'
```

## Roadmap

1. Verify native save formats and test item transfers on copies in D2R.
2. Build the internal archive and recoverable transfers to and from offline saves.
3. Add sorting rules and folder-wide GoMule import.
4. Add the desktop interface, search, filters, and item images from the local game installation.

See [CHANGELOG.md](CHANGELOG.md) for milestones. The format work uses [D2SSharp](https://github.com/ResurrectedTrader/D2SSharp) as a reference. BetterMule was developed with AI assistance.

## License

BetterMule source code is available under [GNU GPL version 3 or later](LICENSE).
