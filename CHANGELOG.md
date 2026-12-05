# Changelog

## Unreleased

- Added a read-only C++ inspector for the Diablo II: Resurrected character and shared stash headers.
- Added item-list counts and read-only decoding for supported compact items, including advanced stash stack fields.
- Added format checks for partial and truncated lists and documented the Windows graphical interface for the first release.
- Added an experimental v105 compact-item transfer between the character inventory and normal shared stash tabs. The command publishes a new save pair and preserves the input files.
- Verified the prototype's forward output against D2SSharp and verified a byte-for-byte reverse transfer on a Warlock test pair.
- Verified both transfer directions in D2R 3.0.91735 using an isolated offline save profile.
- Added read-only v105 equipment inspection with externally supplied D2R tables, including item properties, durability, socketed items, set bonuses, and runeword stats.
- Checked two complete v105 character item lists against D2SSharp and added regression tests for mixed and truncated lists.
- Added the initial format compatibility table, roadmap, and build instructions.
- Licensed BetterMule under GPL-3.0-or-later.
