# SPDX-License-Identifier: GPL-3.0-or-later

"""Exercise item boundaries without personal saves or game assets."""

import argparse
from pathlib import Path
import struct
import subprocess
import tempfile


def bits_to_bytes(bits):
    return bytes(
        sum(int(bit) << index for index, bit in enumerate(bits[start:start + 8]))
        for start in range(0, len(bits), 8)
    )


def little_bits(value, width):
    return "".join(str((value >> index) & 1) for index in range(width))


def compact_rune(version, *, page=5, x=2, y=4, stack=23):
    fields = ((1 << 21, 32), (3, 3), (0, 3), (0, 4), (x, 4), (y, 4), (page, 3))
    bits = "".join(little_bits(value, width) for value, width in fields)
    bits += "11100" "11111011" "1111100" "10"  # r01 with space padding
    bits += "0"  # No realm data.
    if version >= 104:
        bits += "0" if stack is None else "1" + little_bits(stack, 8)
    return bits_to_bytes(bits)


def stash_tab(kind, version, body, *, withdraw_only=False):
    header = struct.pack("<IIIIHHB", 0xAA55AA55, 2, version, 0, 64 + len(body), 0, kind)
    header = header.ljust(24, b"\x00") + struct.pack("<I", withdraw_only)
    return header.ljust(64, b"\x00") + body


def item_list(*records):
    return b"JM" + struct.pack("<H", len(records)) + b"".join(records)


def character(version, records=None):
    stats_offset, skills_offset = (765, 42) if version == 99 else (833, 26)
    data = bytearray(stats_offset)
    data[skills_offset] = 2
    if version >= 104:
        data[248] = 3  # Reign of the Warlock
    data += b"gf" + bits_to_bytes("1" * 9) + b"if\x00\x00"
    data += item_list(*(records if records is not None else (compact_rune(version),)))
    data += b"JM\x00\x00"
    struct.pack_into("<III", data, 0, 0xAA55AA55, version, len(data))
    checksum = 0
    for byte in data:
        checksum = ((checksum << 1) + (checksum >> 31) + byte) & 0xFFFFFFFF
    struct.pack_into("<I", data, 12, checksum)
    return data


def inspect(executable, path, data, *options):
    path.write_bytes(data)
    completed = subprocess.run(
        [executable, *options, path], capture_output=True, text=True, timeout=10,
    )
    assert path.read_bytes() == data, "Inspector modified the input"
    return completed


def transfer(executable, direction, hero, stash, tab, item, output):
    originals = [path.read_bytes() for path in (hero, stash)]
    result = subprocess.run(
        [executable, "--transfer", direction, hero, stash, str(tab), str(item), output],
        capture_output=True, text=True, timeout=10,
    )
    assert [path.read_bytes() for path in (hero, stash)] == originals
    return result


def check_transfers(executable, root, siblings):
    hero = root / "герой.d2s"
    stash = root / "ModernSharedStashSoftCoreV2.d2i"
    canonical_rune = compact_rune(105, page=1, x=0, y=0, stack=None)
    normal = stash_tab(0, 105, item_list())
    hero_original = character(105, [canonical_rune])
    stash_original = siblings[0] + normal + siblings[1]
    hero.write_bytes(hero_original)
    stash.write_bytes(stash_original)

    forward = root / "forward"
    result = transfer(executable, "to-stash", hero, stash, 2, 1, forward)
    assert result.returncode == 0, result.stderr
    written_hero = forward / "saves" / hero.name
    written_stash = forward / "saves" / stash.name
    assert written_hero.read_bytes() == character(105, [])
    received = stash_tab(0, 105, item_list(compact_rune(105, x=0, y=0, stack=None)))
    assert written_stash.read_bytes() == siblings[0] + received + siblings[1]

    result = transfer(executable, "to-stash", hero, stash, 2, 1, forward)
    assert result.returncode == 1 and "already exists" in result.stderr
    assert written_stash.read_bytes() == siblings[0] + received + siblings[1]

    reverse = root / "reverse"
    result = transfer(executable, "to-character", written_hero, written_stash, 2, 1, reverse)
    assert result.returncode == 0, result.stderr
    assert (reverse / "saves" / hero.name).read_bytes() == hero_original
    assert (reverse / "saves" / stash.name).read_bytes() == stash_original

    stash.write_bytes(received)
    remaining = compact_rune(105, page=1, x=3, y=0, stack=None)
    hero.write_bytes(character(105, [remaining, canonical_rune]))
    occupied = root / "occupied"
    result = transfer(executable, "to-stash", hero, stash, 1, 2, occupied)
    assert result.returncode == 0, result.stderr
    expected_items = item_list(
        compact_rune(105, x=0, y=0, stack=None),
        compact_rune(105, x=1, y=0, stack=None),
    )
    assert (occupied / "saves" / hero.name).read_bytes() == character(105, [remaining])
    assert (occupied / "saves" / stash.name).read_bytes() == stash_tab(0, 105, expected_items)

    hero.write_bytes(hero_original)
    stash.write_bytes(stash_original)
    refused = root / "refused"
    result = transfer(executable, "to-stash", hero, stash, 1, 1, refused)
    assert result.returncode == 1 and "normal tab" in result.stderr
    assert not refused.exists()

    wrong_stash = root / "SharedStashSoftCoreV2.d2i"
    wrong_stash.write_bytes(normal)
    result = transfer(executable, "to-stash", hero, wrong_stash, 1, 1, refused)
    assert result.returncode == 1 and "mode and era" in result.stderr
    assert not refused.exists()

    stash.write_bytes(stash_tab(0, 105, item_list(), withdraw_only=True))
    result = transfer(executable, "to-stash", hero, stash, 1, 1, refused)
    assert result.returncode == 1 and "writable normal tab" in result.stderr
    assert not refused.exists()

    stash.write_bytes(received)
    inventory = [
        compact_rune(105, page=1, x=x, y=y, stack=None)
        for y in range(4) for x in range(10)
    ]
    hero.write_bytes(character(105, inventory))
    result = transfer(executable, "to-character", hero, stash, 1, 1, refused)
    assert result.returncode == 1 and "Destination grid is full" in result.stderr
    assert not refused.exists()

    hero.write_bytes(character(105, [canonical_rune, canonical_rune]))
    result = transfer(executable, "to-character", hero, stash, 1, 1, refused)
    assert result.returncode == 1 and "Overlapping items" in result.stderr
    assert not refused.exists()

    hero.write_bytes(character(105, [canonical_rune, b"\x00" * 4]))
    result = transfer(executable, "to-stash", hero, stash, 1, 1, refused)
    assert result.returncode == 1 and "item list is incomplete" in result.stderr
    assert not refused.exists()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    executable = parser.parse_args().executable.resolve()
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        for version in (99, 104, 105):
            output = inspect(executable, root / "hero.d2s", character(version), "--items")
            assert output.returncode == 0, output.stderr
            assert "declared=1 decoded=1" in output.stdout
            assert "code=r01 mode=0 page_id=5 x=2 y=4" in output.stdout
            assert ("stack=23" in output.stdout) == (version >= 104)

        stash = root / "тайник.d2i"
        rune = compact_rune(105)
        advanced = stash_tab(1, 105, b"JM\x01\x00" + rune)
        chronicle = stash_tab(2, 105, b"\xc0\xed\xea\xc0" + b"\x00" * 16)
        output = inspect(executable, stash, advanced + chronicle, "--items")
        assert output.returncode == 0, output.stderr
        assert "declared=1 decoded=1" in output.stdout
        assert "stack=23" in output.stdout and "type=chronicle" in output.stdout

        extended = stash_tab(1, 105, b"JM\x02\x00" + rune + b"\x00" * 4)
        output = inspect(executable, stash, extended, "--items")
        assert output.returncode == 0, output.stderr
        assert "declared=2 decoded=1 stopped=extended_item" in output.stdout

        truncated = stash_tab(1, 105, b"JM\x01\x00" + rune[:-1])
        output = inspect(executable, stash, truncated + chronicle, "--items")
        assert output.returncode == 1, output.stdout
        assert "Stash tab 1: Truncated bit field" in output.stderr
        output = inspect(executable, stash, truncated + chronicle)
        assert output.returncode == 0, output.stderr
        assert "decoded=" not in output.stdout

        check_transfers(executable, root, (advanced, chronicle))

    print("Item inspection and transfer checks passed")


if __name__ == "__main__":
    main()
