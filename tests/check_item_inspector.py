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


def compact_rune(version):
    fields = ((1 << 21, 32), (3, 3), (0, 3), (0, 4), (2, 4), (4, 4), (5, 3))
    bits = "".join(little_bits(value, width) for value, width in fields)
    bits += "11100" "11111011" "1111100" "10"  # r01 with space padding
    bits += "0"  # No realm data.
    if version >= 104:
        bits += "1" + little_bits(23, 8)
    return bits_to_bytes(bits)


def stash_tab(kind, version, body):
    header = struct.pack("<IIIIHHB", 0xAA55AA55, 2, version, 0, 64 + len(body), 0, kind)
    return header.ljust(64, b"\x00") + body


def character(version):
    stats_offset, skills_offset = (765, 42) if version == 99 else (833, 26)
    data = bytearray(stats_offset)
    data[skills_offset] = 2
    data += b"gf" + bits_to_bytes("1" * 9) + b"if\x00\x00"
    data += b"JM\x01\x00" + compact_rune(version) + b"JM\x00\x00"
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

    print("Item inspector checks passed")


if __name__ == "__main__":
    main()
