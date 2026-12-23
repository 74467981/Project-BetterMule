# SPDX-License-Identifier: GPL-3.0-or-later

"""Exercise item boundaries without personal saves or game assets."""

import argparse
from contextlib import closing
from pathlib import Path
import sqlite3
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


def compact_item(version, code_bits, *, mode=0, page=5, x=2, y=4, stack=23):
    fields = ((1 << 21, 32), (3, 3), (mode, 3), (0, 4), (x, 4), (y, 4), (page, 3))
    bits = "".join(little_bits(value, width) for value, width in fields)
    bits += code_bits + "10"  # space padding
    bits += "0"  # No realm data.
    if version >= 104:
        bits += "0" if stack is None else "1" + little_bits(stack, 8)
    return bits_to_bytes(bits)


def compact_rune(version, **position):
    return compact_item(version, "11100" "11111011" "1111100", **position)


def compact_gem(version, **position):
    return compact_item(version, "11010" "01000" "1101110", **position)  # gcv


def compact_cube(**position):
    return compact_item(105, "0101" "1111111" "00111", **position)  # box


def stash_tab(kind, version, body, *, withdraw_only=False, format=2, gold=0):
    header = struct.pack("<IIIIHHB", 0xAA55AA55, format, version, gold, 64 + len(body), 0, kind)
    header = header.ljust(24, b"\x00") + struct.pack("<I", withdraw_only)
    return header.ljust(64, b"\x00") + body


def item_list(*records):
    return b"JM" + struct.pack("<H", len(records)) + b"".join(records)


def character(version, records=None, *, era=3, hardcore=False, stats=(), other_items=b"JM\x00\x00"):
    stats_offset, skills_offset = (765, 42) if version == 99 else (833, 26)
    data = bytearray(stats_offset)
    data[skills_offset] = 2
    if version >= 104:
        data[248] = era
        data[20] = 4 if hardcore else 0
    elif version == 99:
        data[36] = 0x20 | (4 if hardcore else 0)
    stat_widths = (10, 10, 10, 10, 10, 8, 21, 21, 21, 21, 21, 21, 7, 32, 25, 25)
    bits = "".join(little_bits(stat, 9) + little_bits(value, stat_widths[stat]) for stat, value in stats)
    data += b"gf" + bits_to_bytes(bits + "1" * 9) + b"if\x00\x00"
    data += item_list(*(records if records is not None else (compact_rune(version),)))
    data += other_items
    struct.pack_into("<III", data, 0, 0xAA55AA55, version, len(data))
    checksum = 0
    for byte in data:
        checksum = ((checksum << 1) + (checksum >> 31) + byte) & 0xFFFFFFFF
    struct.pack_into("<I", data, 12, checksum)
    return data


def inspect(executable, path, data, *options, tables=None):
    path.write_bytes(data)
    command = [executable, *options, path]
    if tables is not None:
        command.extend(["--tables", tables])
    completed = subprocess.run(
        command, capture_output=True, text=True, timeout=10,
    )
    assert path.read_bytes() == data, "Inspector modified the input"
    return completed


def drop_sorting_schema(database):
    database.executescript(
        "DROP VIEW sorted_archive; DROP TABLE sorting_rule_text; DROP TABLE sorting_item_types; DROP TABLE sorting_rules;"
        "DROP TABLE gold_transfers; DROP TABLE gold_balances;"
        "ALTER TABLE deposits DROP COLUMN item_version;"
    )

def restore_old_sorting_schema(database):
    database.executescript("""
        DROP VIEW sorted_archive;
        DROP TABLE sorting_rule_text;
        ALTER TABLE sorting_rules DROP COLUMN era;
        ALTER TABLE sorting_rules DROP COLUMN hardcore;
        ALTER TABLE sorting_rules DROP COLUMN item_version;
        CREATE VIEW sorted_archive AS
            SELECT id, deposit_id, source_index, code, quality, level,
                   coalesce((
                       SELECT rule.category FROM sorting_rules AS rule
                       WHERE (rule.code = '' OR rule.code = items.code)
                         AND (rule.quality = 0 OR rule.quality = items.quality)
                         AND items.level BETWEEN rule.min_level AND rule.max_level
                         AND (rule.item_type = '' OR EXISTS (
                             SELECT 1 FROM sorting_item_types AS type
                             WHERE type.item_type = rule.item_type AND type.code = items.code
                         ))
                       ORDER BY rule.priority LIMIT 1
                   ), 'Unsorted') AS category
            FROM items
            WHERE NOT EXISTS (SELECT 1 FROM withdrawn_items WHERE item_id = items.id);
    """)


def write_test_tables(path):
    path.mkdir()
    test_stats = {
        7: ("MaxHP", 8, 0, 0),
        31: ("defense", 8, 0, 10),
        39: ("resistance", 6, 0, 10),
        54: ("cold_min", 8, 0, 0),
        55: ("cold_max", 8, 0, 0),
        56: ("cold_length", 8, 0, 0),
        72: ("durability", 6, 0, 0),
        73: ("max_durability", 6, 0, 0),
        107: ("skill_bonus", 4, 7, 0),
        194: ("sockets", 3, 0, 0),
    }
    stats = ["Stat\tSave Bits\tSave Param Bits\tSave Add\tValShift"]
    for index in range(195):
        name, width, params, bias = test_stats.get(index, (f"stat{index}", 0, 0, 0))
        shift = 8 if index == 7 else 0
        stats.append(f"{name}\t{width}\t{params}\t{bias}\t{shift}")
    (path / "itemstatcost.txt").write_text("\n".join(stats), encoding="utf-8-sig")
    (path / "itemtypes.txt").write_text(
        "Code\tEquiv1\tEquiv2\narmo\t\t\nhelm\tarmo\t\nhead\t\t\nrune\t\t\ngem\t\t\nques\t\t\nring\t\t\n",
        encoding="utf-8",
    )
    fields = "name\tname\tcode\ttype\tquest\tquestdiffcheck\tinvwidth\tinvheight\n"
    (path / "armor.txt").write_text(
        fields.rstrip("\n") + "\ttype2\n" + "test\t\tcap\thelm\t\t\t2\t2\thead\n",
        encoding="utf-8",
    )
    (path / "weapons.txt").write_text(fields, encoding="utf-8")
    (path / "misc.txt").write_text(
        fields.rstrip("\n") + "\tAdvancedStashStackable\n" +
        "test\t\tr01\trune\t\t\t1\t1\t1\ntest\t\tgcv\tgem\t\t\t1\t1\t1\n" +
        "Horadric Cube\t\tbox\tques\t1\t\t2\t2\t0\nRing\t\trin\tring\t\t\t1\t1\t0\n",
        encoding="utf-8",
    )


def extended_armor(*, page=5, x=0, y=0, mode=0, slot=0, version=105, sockets=1, filled=1):
    fields = ((1 << 11, 32), (3, 3), (mode, 3), (slot, 4), (x, 4), (y, 4), (page, 3))
    bits = "".join(little_bits(value, width) for value, width in fields)
    bits += "01000" "11110" "11001" "10"  # cap
    fields = (
        (filled, 3), (0, 32), (24, 7), (5, 4),  # a socketed set item
        (1, 1), (2, 3), (0, 1), (7, 12), (0, 1),  # graphics, set ID, realm flag
        (35, 8), (24, 6), (22, 6),
    )
    fields += ((1, 1), (7, 9)) if version >= 105 else ()
    fields += (
        (sockets, 3), (4, 5),
        (54, 9), (3, 8), (7, 8), (20, 8),  # paired cold damage and duration
        (107, 9), (32, 7), (2, 4), (511, 9),
        (39, 9), (7, 6), (511, 9),  # set bonus
    )
    fields += ((0, 1),) if version >= 105 else ()
    bits += "".join(little_bits(value, width) for value, width in fields)
    return bits_to_bytes(bits)


def extended_ring(variant, x, *, version=105):
    fields = ((0, 32), (3, 3), (0, 3), (0, 4), (x, 4), (0, 4), (1, 3))
    bits = "".join(little_bits(value, width) for value, width in fields)
    bits += "11100" "1111110" "001101" "10"  # rin
    fields = ((0, 3), (0, 32), (30, 7), (4, 4), (variant is not None, 1))
    if variant is not None:
        fields += ((variant, 3),)
    fields += ((0, 1), (0, 22), (0, 1))  # auto affix flag, magic affixes, realm flag
    fields += ((0, 1), (511, 9), (0, 1)) if version == 105 else ((511, 9),)
    bits += "".join(little_bits(value, width) for value, width in fields)
    return bits_to_bytes(bits)


def check_extended_items(executable, root):
    tables = root / "tables"
    write_test_tables(tables)
    child = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    rune = compact_rune(105, stack=None)
    body = item_list(extended_armor() + child, rune)
    stash = root / "mixed.d2i"
    data = stash_tab(0, 105, body)

    basic = inspect(executable, stash, data, "--items")
    assert basic.returncode == 0 and "declared=2 decoded=0 stopped=extended_item" in basic.stdout

    result = inspect(executable, stash, data, "--items", tables=tables)
    assert result.returncode == 0, result.stderr
    assert "declared=2 decoded=2" in result.stdout
    assert "quality=5 level=24 sockets_filled=1 quantity=7 defense=25 durability=22/24" in result.stdout
    assert "named_item_id=7" in result.stdout
    assert "    item code=r01 mode=6" in result.stdout
    assert "  item code=r01 mode=0" in result.stdout
    assert "stat id=55 name=cold_max layer=0 value=7 group=0" in result.stdout
    assert "stat id=56 name=cold_length layer=0 value=20 group=0" in result.stdout
    assert "stat id=107 name=skill_bonus layer=32 value=2 group=0" in result.stdout
    assert "stat id=39 name=resistance layer=0 value=-3 group=3" in result.stdout

    for version in (99, 105):
        rings = [extended_ring(variant, x, version=version) for x, variant in enumerate((0, 4, None))]
        result = inspect(executable, root / "rings.d2s", character(version, rings), "--items", tables=tables)
        assert result.returncode == 0, result.stderr
        decoded = [line for line in result.stdout.splitlines() if "item code=rin" in line]
        assert len(decoded) == 3, result.stdout
        assert decoded[0].endswith("graphic_variant=0") and decoded[1].endswith("graphic_variant=4")
        assert "graphic_variant=" not in decoded[2]

    truncated = stash_tab(0, 105, item_list(extended_armor()[:-1]))
    result = inspect(executable, stash, truncated, "--items", tables=tables)
    assert result.returncode == 1 and "Truncated bit field" in result.stderr


def transfer(executable, direction, hero, stash, tab, item, output, *, tables=None):
    originals = [path.read_bytes() for path in (hero, stash)]
    command = [executable, "--transfer", direction, hero, stash, str(tab), str(item), output]
    if tables is not None:
        command.extend(["--tables", tables])
    result = subprocess.run(
        command, capture_output=True, text=True, timeout=10,
    )
    assert [path.read_bytes() for path in (hero, stash)] == originals
    return result


def check_equipment_transfer(executable, root):
    tables = root / "tables"
    hero = root / "equipment.d2s"
    stash = root / "ModernSharedStashSoftCoreV2.d2i"
    child = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    armor = extended_armor() + child
    blocker = compact_rune(105, x=1, y=1, stack=None)
    hero_input = character(105, [armor])
    stash_input = stash_tab(0, 105, item_list(blocker))
    hero.write_bytes(hero_input)
    stash.write_bytes(stash_input)

    forward = root / "equipment-forward"
    result = transfer(executable, "to-stash", hero, stash, 1, 1, forward, tables=tables)
    assert result.returncode == 0, result.stderr
    hero_after = forward / "saves" / hero.name
    stash_after = forward / "saves" / stash.name
    assert hero_after.read_bytes() == character(105, [])
    relocated = extended_armor(x=2, y=0) + child
    assert stash_after.read_bytes() == stash_tab(0, 105, item_list(blocker, relocated))

    reverse = root / "equipment-reverse"
    result = transfer(executable, "to-personal-stash", hero_after, stash_after, 1, 2, reverse,
                      tables=tables)
    assert result.returncode == 0, result.stderr
    assert (reverse / "saves" / hero.name).read_bytes() == hero_input
    assert (reverse / "saves" / stash.name).read_bytes() == stash_input

    full_rows = [compact_rune(105, page=1, x=x, y=y, stack=None)
                 for y in range(4) for x in range(10) if (x + y) % 2 == 0]
    hero.write_bytes(character(105, full_rows))
    refused = root / "equipment-refused"
    result = transfer(executable, "to-character", hero, stash_after, 1, 2, refused, tables=tables)
    assert result.returncode == 1 and "no contiguous space" in result.stderr
    assert not refused.exists()

    hero.write_bytes(character(105, []))
    result = transfer(executable, "to-character", hero, stash_after, 1, 2, refused, tables=tables)
    assert result.returncode == 0, result.stderr
    assert (refused / "saves" / hero.name).read_bytes() == character(
        105, [extended_armor(page=1) + child],
    )


def check_archive(executable, root):
    database = root / "архив.sqlite3"
    hero = root / "герой-архив.d2s"
    tables = root / "tables"
    socket = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    armor = extended_armor() + socket
    kept = compact_rune(105, page=1, x=2, y=0, stack=None)
    selected_rune = compact_rune(105, page=1, x=3, y=0, stack=None)
    source = character(105, [armor, kept, selected_rune])
    hero.write_bytes(source)

    def run(*arguments):
        result = subprocess.run(
            [executable, *arguments], capture_output=True, text=True, timeout=10,
        )
        assert hero.read_bytes() == source
        return result

    def deposit(indexes, file=hero, archive=database):
        return run("--archive-deposit", archive, file, indexes, "--tables", tables)

    bad = deposit("1,1")
    assert bad.returncode == 1 and not database.exists()
    good = deposit("3,1")
    assert good.returncode == 0, good.stderr
    assert "batch=1 deposited=2 already_stored=false" in good.stdout
    repeated = deposit("1,3")
    assert repeated.returncode == 0, repeated.stderr
    assert "batch=1 deposited=2 already_stored=true" in repeated.stdout
    assert deposit("2").returncode == 1

    listing = run("--archive-list", database)
    assert listing.returncode == 0, listing.stderr
    assert "archive items=2" in listing.stdout
    assert "id=1 batch=1 source_index=1 code=cap" in listing.stdout
    assert "id=2 batch=1 source_index=3 code=r01" in listing.stdout

    invalid_output = root / "missing-batch"
    assert run("--archive-export", database, "999", invalid_output).returncode == 1
    assert not invalid_output.exists()

    for label in ("archive-export", "archive-retry"):
        output = root / label
        exported = run("--archive-export", database, "1", output)
        assert exported.returncode == 0, exported.stderr
        assert (output / "saves" / hero.name).read_bytes() == character(105, [kept])

    edited = root / "archive-export" / "saves" / hero.name
    with closing(sqlite3.connect(database)) as db, db:
        rows = db.execute("SELECT record FROM items ORDER BY id").fetchall()
        assert rows == [(armor,), (selected_rune,)]
        assert db.execute("PRAGMA integrity_check").fetchone() == ("ok",)
        db.execute("""CREATE TRIGGER fail_archive_test BEFORE INSERT ON items
                      WHEN NEW.source_index = 2 BEGIN
                      SELECT RAISE(ABORT, 'forced failure'); END""")

    other = root / "another-hero.d2s"
    other.write_bytes(character(105, [kept, selected_rune]))
    failed = deposit("1,2", other)
    assert failed.returncode == 1 and "forced failure" in failed.stderr
    with closing(sqlite3.connect(database)) as db, db:
        assert db.execute("SELECT count(*) FROM deposits").fetchone() == (1,)
        assert db.execute("SELECT count(*) FROM items").fetchone() == (2,)
        db.execute("DROP TRIGGER fail_archive_test")

    accepted = deposit("1", edited)
    assert accepted.returncode == 0 and "batch=2 deposited=1" in accepted.stdout

    concurrent = root / "concurrent.sqlite3"
    command = [executable, "--archive-deposit", concurrent, hero, "1,3", "--tables", tables]
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as a:
        with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as b:
            results = [process.communicate(timeout=10) for process in (a, b)]
            assert a.returncode == b.returncode == 0, results
    assert sum("already_stored=true" in stdout for stdout, _ in results) == 1
    assert hero.read_bytes() == source
    with closing(sqlite3.connect(concurrent)) as db:
        assert db.execute("SELECT count(*) FROM items").fetchone() == (2,)


def check_archive_withdrawal(executable, root):
    database = root / "withdrawal.sqlite3"
    patient = root / "recipient.d2s"
    tables = root / "tables"
    socket = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    armor = extended_armor() + socket
    kept = compact_rune(105, page=1, x=2, y=0, stack=None)
    rune = compact_rune(105, page=1, x=3, y=0, stack=None)
    original = character(105, [armor, kept, rune])
    patient.write_bytes(original)

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    def withdraw(path, ids, destination="inventory"):
        before = path.read_bytes()
        completed = run("--archive-withdraw", database, path, destination, ids, "--tables", tables)
        assert path.read_bytes() == before
        return completed

    setup = run("--archive-deposit", database, patient, "1,3", "--tables", tables)
    assert setup.returncode == 0, setup.stderr
    with closing(sqlite3.connect(database)) as db, db:
        drop_sorting_schema(db)
        db.executescript("DROP TABLE withdrawn_items; DROP TABLE withdrawals; DROP INDEX gomule_source; "
                         "ALTER TABLE deposits DROP COLUMN gomule; PRAGMA user_version=1;")
    assert "archive items=2" in run("--archive-list", database).stdout
    assert withdraw(patient, "1,2").returncode == 1

    blocked = root / "blocked.d2s"
    fillers = [compact_rune(105, page=1, x=x, y=y, stack=None)
               for y in range(4) for x in range(10) if x >= 2 or y >= 2]
    blocked.write_bytes(character(105, fillers))
    result = withdraw(blocked, "1,2")
    assert result.returncode == 1 and "no contiguous space" in result.stderr
    assert "archive items=2" in run("--archive-list", database).stdout

    wrong_mode = root / "hardcore.d2s"
    wrong_mode.write_bytes(character(105, [], hardcore=True))
    assert "must match era and hardcore" in withdraw(wrong_mode, "1").stderr
    with closing(sqlite3.connect(database)) as db:
        assert db.execute("PRAGMA user_version").fetchone() == (1,)

    output = root / "after-new-deposit"
    assert run("--archive-export", database, "1", output).returncode == 0
    edited = output / "saves" / patient.name
    before_preview = (database.read_bytes(), edited.read_bytes())
    preview = run("--archive-preview-withdrawal", database, edited, "inventory", "2,1", "--tables", tables)
    assert preview.returncode == 0, preview.stderr
    assert "grid=10x4 incoming=2" in preview.stdout
    assert "item=cap x=0 y=0 size=2x2" in preview.stdout
    assert "item=r01 x=3 y=0 size=1x1" in preview.stdout
    blocked_preview = run("--archive-preview-withdrawal", database, blocked, "inventory", "1,2", "--tables", tables)
    assert blocked_preview.returncode == 1 and "no contiguous space" in blocked_preview.stderr
    assert before_preview == (database.read_bytes(), edited.read_bytes())
    received = withdraw(edited, "2,1")
    assert received.returncode == 0 and "withdrawn=2 already_withdrawn=false" in received.stdout
    assert "already_withdrawn=true" in withdraw(edited, "1,2").stdout
    assert withdraw(edited, "1,2", "personal-stash").returncode == 1
    assert withdraw(blocked, "1").returncode == 1
    assert "archive items=0" in run("--archive-list", database).stdout
    assert patient.read_bytes() == original

    for label in ("withdrawal-copy", "withdrawal-retry"):
        destination = root / label
        exported = run("--archive-export-withdrawal", database, "1", destination)
        assert exported.returncode == 0, exported.stderr
        expected = character(105, [kept, extended_armor(page=1) + socket, rune])
        assert (destination / "saves" / patient.name).read_bytes() == expected

    with closing(sqlite3.connect(database)) as db:
        assert db.execute("PRAGMA user_version").fetchone() == (10,)
        assert db.execute("SELECT count(*) FROM items").fetchone() == (2,)
        assert db.execute("SELECT count(*) FROM withdrawn_items").fetchone() == (2,)
        assert db.execute("PRAGMA integrity_check").fetchone() == ("ok",)

    rollback = root / "withdrawal-rollback.sqlite3"
    assert run("--archive-deposit", rollback, patient, "1,3", "--tables", tables).returncode == 0
    with closing(sqlite3.connect(rollback)) as db, db:
        db.execute("""CREATE TRIGGER fail_withdrawal_test BEFORE INSERT ON withdrawn_items
                      WHEN NEW.item_id = 2 BEGIN
                      SELECT RAISE(ABORT, 'forced withdrawal failure'); END""")
    failed = run("--archive-withdraw", rollback, edited, "inventory", "1,2", "--tables", tables)
    assert failed.returncode == 1 and "forced withdrawal failure" in failed.stderr
    assert "archive items=2" in run("--archive-list", rollback).stdout
    with closing(sqlite3.connect(rollback)) as db:
        assert db.execute("SELECT count(*) FROM withdrawals").fetchone() == (0,)
        assert db.execute("SELECT count(*) FROM withdrawn_items").fetchone() == (0,)


def check_fragmented_stash_withdrawal(executable, root):
    folder = root / "fragmented-stash"
    folder.mkdir()
    database = folder / "archive.sqlite3"
    hero = folder / "Donor.d2s"
    stash = folder / "ModernSharedStashSoftCoreV2.d2i"
    rune = compact_rune(105, page=5, x=3, y=0, stack=None)
    cap = extended_armor(sockets=0, filled=0)
    hero.write_bytes(character(105, [rune, cap]))
    occupied = [
        compact_rune(105, x=x, y=y, stack=None)
        for y in range(10) for x in range(10)
        if (x >= 2 or y >= 2) and (x, y) != (9, 9)
    ]
    original = stash_tab(0, 105, item_list(*occupied))
    stash.write_bytes(original)

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    options = ("--tables", root / "tables")
    deposited = run("--archive-deposit", database, hero, "1,2", *options)
    assert deposited.returncode == 0, deposited.stderr
    before = database.read_bytes()
    args = (database, stash, "1", "1,2", *options)
    preview = run("--archive-preview-withdrawal-shared", *args)
    assert preview.returncode == 0, preview.stderr
    assert "item=r01 x=9 y=9 size=1x1" in preview.stdout
    assert "item=cap x=0 y=0 size=2x2" in preview.stdout
    assert database.read_bytes() == before and stash.read_bytes() == original

    withdrawn = run("--archive-withdraw-shared", *args)
    assert withdrawn.returncode == 0, withdrawn.stderr
    output = folder / "export"
    exported = run("--archive-export-withdrawal", database, "1", output)
    assert exported.returncode == 0, exported.stderr
    expected = item_list(*occupied, compact_rune(105, x=9, y=9, stack=None), cap)
    assert (output / "saves" / stash.name).read_bytes() == stash_tab(0, 105, expected)
    assert stash.read_bytes() == original


def check_shared_archive_withdrawal(executable, root):
    database = root / "shared-archive.sqlite3"
    hero = root / "stash-donor.d2s"
    tables = root / "tables"
    socket = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    armor = extended_armor() + socket
    small = compact_rune(105, page=1, x=3, y=0, stack=None)
    hero.write_bytes(character(105, [armor, small, small]))

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    def withdraw(path, tab, ids):
        before = path.read_bytes()
        completed = run("--archive-withdraw-shared", database, path, tab, ids, "--tables", tables)
        assert path.read_bytes() == before
        return completed

    deposit = run("--archive-deposit", database, hero, "1,2,3", "--tables", tables)
    assert deposit.returncode == 0, deposit.stderr
    edited = root / "shared-archive-deposit"
    assert run("--archive-export", database, "1", edited).returncode == 0
    withdrawn = run("--archive-withdraw", database, edited / "saves" / hero.name,
                    "inventory", "3", "--tables", tables)
    assert withdrawn.returncode == 0, withdrawn.stderr
    with closing(sqlite3.connect(database)) as db, db:
        drop_sorting_schema(db)
        db.executescript("ALTER TABLE withdrawals DROP COLUMN shared; DROP INDEX gomule_source; "
                         "ALTER TABLE deposits DROP COLUMN gomule; PRAGMA user_version=2;")

    sibling = stash_tab(1, 105, item_list(compact_rune(105)))
    chronicle = stash_tab(2, 105, b"\xc0\xed\xea\xc0" + b"\x00" * 16)
    normal = stash_tab(0, 105, item_list(compact_rune(105, x=1, y=1, stack=None)))
    stash_input = sibling + normal + chronicle
    canonical = "ModernSharedStashSoftCoreV2.d2i"
    stash = root / canonical
    stash.write_bytes(stash_input)

    before_preview = database.read_bytes()
    preview = run("--archive-preview-withdrawal-shared", database, stash, "2", "2,1", "--tables", tables)
    assert preview.returncode == 0, preview.stderr
    assert "grid=10x10 incoming=2" in preview.stdout
    assert "item=cap x=2 y=0 size=2x2" in preview.stdout
    assert "item=r01 x=0 y=0 size=1x1" in preview.stdout
    bad_tab = run("--archive-preview-withdrawal-shared", database, stash, "1", "1,2", "--tables", tables)
    assert bad_tab.returncode == 1 and "writable normal tab" in bad_tab.stderr
    assert database.read_bytes() == before_preview and stash.read_bytes() == stash_input

    assert "writable normal tab" in withdraw(stash, "1", "1,2").stderr
    assert "writable normal tab" in withdraw(stash, "3", "1,2").stderr
    assert "out of range" in withdraw(stash, "4", "1,2").stderr
    wrong = root / "ModernSharedStashHardCoreV2.d2i"
    wrong.write_bytes(stash_input)
    assert "match era and hardcore" in withdraw(wrong, "2", "1,2").stderr
    renamed = root / "renamed.d2i"
    renamed.write_bytes(stash_input)
    assert "original shared stash filename" in withdraw(renamed, "2", "1,2").stderr

    crowded = root / "crowded"
    crowded.mkdir()
    full = crowded / canonical
    fillers = [compact_rune(105, x=x, y=y, stack=None)
               for y in range(10) for x in range(10) if x >= 2 or y >= 2]
    full.write_bytes(stash_tab(0, 105, item_list(*fillers)))
    assert "no contiguous space" in withdraw(full, "1", "1,2").stderr
    with closing(sqlite3.connect(database)) as db:
        assert db.execute("PRAGMA user_version").fetchone() == (2,)

    result = withdraw(stash, "2", "2,1")
    assert result.returncode == 0 and "batch=2 withdrawn=2 already_withdrawn=false" in result.stdout
    assert "batch=2 withdrawn=2 already_withdrawn=true" in withdraw(stash, "2", "1,2").stdout
    assert withdraw(stash, "1", "1,2").returncode == 1
    assert "archive items=0" in run("--archive-list", database).stdout

    body = item_list(compact_rune(105, x=1, y=1, stack=None),
                     extended_armor(x=2, y=0) + socket,
                     compact_rune(105, x=0, y=0, stack=None))
    expected = sibling + stash_tab(0, 105, body) + chronicle
    for label in ("shared-result", "shared-retry"):
        output = root / label
        result = run("--archive-export-withdrawal", database, "2", output)
        assert result.returncode == 0, result.stderr
        assert (output / "saves" / canonical).read_bytes() == expected

    previous = root / "previous-character-withdrawal"
    assert run("--archive-export-withdrawal", database, "1", previous).returncode == 0
    assert (previous / "saves" / hero.name).read_bytes() == character(
        105, [compact_rune(105, page=1, x=0, y=0, stack=None)],
    )

    hard_hero = root / "hardcore-donor.d2s"
    hard_hero.write_bytes(character(105, [small], hardcore=True))
    assert run("--archive-deposit", database, hard_hero, "1", "--tables", tables).returncode == 0
    result = withdraw(wrong, "2", "4")
    assert result.returncode == 0, result.stderr  # The hard and soft stash inputs match byte for byte.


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


def check_stash_versions_and_stacks(executable, root):
    tables = root / "tables"
    legacy = root / "LegacyQA.d2s"
    old_stash = root / "SharedStashSoftCoreV2.d2i"
    child = compact_rune(99, mode=6, page=0, x=0, y=0)
    armor = extended_armor(page=1, version=99) + child
    old_hero_bytes = character(99, (armor,))
    neighbor = stash_tab(0, 99, item_list(compact_rune(99)), format=1)
    old_stash_bytes = stash_tab(0, 99, item_list(), format=1) + neighbor
    legacy.write_bytes(old_hero_bytes)
    old_stash.write_bytes(old_stash_bytes)
    forward = root / "legacy-forward"
    moved = transfer(executable, "to-stash", legacy, old_stash, 1, 1, forward, tables=tables)
    assert moved.returncode == 0, moved.stderr
    forward_hero = forward / "saves" / legacy.name
    forward_stash = forward / "saves" / old_stash.name
    assert forward_hero.read_bytes() == character(99, ())
    stored = extended_armor(version=99) + child
    assert forward_stash.read_bytes() == stash_tab(0, 99, item_list(stored), format=1) + neighbor
    reverse = root / "legacy-reverse"
    moved = transfer(executable, "to-character", forward_hero, forward_stash, 1, 1, reverse, tables=tables)
    assert moved.returncode == 0, moved.stderr
    assert (reverse / "saves" / legacy.name).read_bytes() == old_hero_bytes
    assert (reverse / "saves" / old_stash.name).read_bytes() == old_stash_bytes
    assert legacy.read_bytes() == old_hero_bytes and old_stash.read_bytes() == old_stash_bytes

    hero = root / "StackQA.d2s"
    stash = root / "ModernSharedStashSoftCoreV2.d2i"
    hero.write_bytes(character(105, ()))
    normal = stash_tab(0, 105, item_list())
    stack = compact_rune(105, mode=4, x=11, y=0, stack=2)
    other = compact_gem(105, stack=17)
    original = normal + stash_tab(1, 105, item_list(stack, other)) + normal
    stash.write_bytes(original)
    output = root / "take-one"
    denied = transfer(executable, "to-character", hero, stash, 2, 1, root / "need-tables")
    assert denied.returncode == 1 and "matching game tables" in denied.stderr
    moved = transfer(executable, "to-character", hero, stash, 2, 1, output, tables=tables)
    assert moved.returncode == 0, moved.stderr
    placed = compact_rune(105, page=1, x=0, y=0, stack=None)
    next_hero = output / "saves" / hero.name
    next_stash = output / "saves" / stash.name
    assert next_hero.read_bytes() == character(105, (placed,))
    one_left = compact_rune(105, mode=4, x=11, y=0, stack=1)
    assert next_stash.read_bytes() == normal + stash_tab(1, 105, item_list(one_left, other)) + normal
    last = root / "take-last"
    moved = transfer(executable, "to-personal-stash", next_hero, next_stash, 2, 1, last, tables=tables)
    assert moved.returncode == 0, moved.stderr
    personal = compact_rune(105, page=5, x=0, y=0, stack=None)
    assert (last / "saves" / hero.name).read_bytes() == character(105, (placed, personal))
    assert (last / "saves" / stash.name).read_bytes() == normal + stash_tab(1, 105, item_list(other)) + normal
    gem_output = root / "take-gem"
    moved = transfer(executable, "to-character", hero, stash, 2, 2, gem_output, tables=tables)
    assert moved.returncode == 0, moved.stderr
    gem = compact_gem(105, page=1, x=0, y=0, stack=None)
    assert (gem_output / "saves" / hero.name).read_bytes() == character(105, (gem,))
    assert (gem_output / "saves" / stash.name).read_bytes() == (
        normal + stash_tab(1, 105, item_list(stack, compact_gem(105, stack=16))) + normal
    )
    assert hero.read_bytes() == character(105, ()) and stash.read_bytes() == original


def gomule_stash(*records, version=105, era=3, count=None):
    header = struct.pack("<3sHHHI", b"D2X", len(records) if count is None else count, version, era, 0)
    data = header + b"".join(records)
    checksum = 0
    for byte in data:
        checksum = ((checksum << 1) + (checksum >> 31) + byte) & 0xFFFFFFFF
    return data[:9] + struct.pack("<I", checksum) + data[13:]


def check_gomule_import(executable, root):
    tables = root / "tables"
    source = root / "GoMule"
    source.mkdir()
    database = root / "gomule.sqlite3"
    rune = compact_rune(105, stack=None)
    child = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    armor = extended_armor(mode=1, slot=1, page=0) + child
    mixed = source / "mixed.d2x"
    other = source / "sC_runes.D2X"
    duplicate = source / "runes-copy.d2x"
    broken = source / "broken.d2x"
    malformed = gomule_stash(rune, count=2)
    original = {
        mixed: gomule_stash(armor, rune),
        other: gomule_stash(rune),
        duplicate: gomule_stash(rune),
        broken: malformed,
        source / "empty.d2x": gomule_stash(),
        source / "ignored.bak": b"ignored",
    }
    for path, data in original.items():
        path.write_bytes(data)
    backups = source / "backups"
    backups.mkdir()
    (backups / "ignored.d2x").write_bytes(b"ignored")
    hero = root / "GoMuleQA.d2s"
    hero.write_bytes(character(105, (), era=3))

    def run(*args):
        return subprocess.run([executable, *args], capture_output=True, text=True, timeout=10)

    def import_from(path, profile="warlock-sc"):
        return run("--archive-import-gomule", database, path, profile, "--tables", tables)

    def preview_from(path):
        return run("--archive-preview-gomule", database, path, "warlock-sc", "--tables", tables)

    preview = preview_from(source)
    assert preview.returncode == 1 and "broken.d2x:" in preview.stderr, preview
    assert "files=5 ready_items=4 repeated_files=0 empty_files=1 failed_files=1" in preview.stdout
    assert not database.exists()
    assert all(path.read_bytes() == data for path, data in original.items())
    assert import_from(broken).returncode == 1
    assert not database.exists()
    assert import_from(mixed, "unknown").returncode == 1
    mixed_only = import_from(mixed)
    assert mixed_only.returncode == 0, mixed_only.stderr
    with closing(sqlite3.connect(database)) as db:
        assert db.execute("SELECT filename, era, hardcore, gomule FROM deposits").fetchone() == (
            "mixed.d2x", 3, 0, 1
        )
        assert db.execute("SELECT record FROM items ORDER BY id").fetchall() == [(armor,), (rune,)]

    result = import_from(source)
    assert result.returncode == 1 and "broken.d2x:" in result.stderr, result
    assert "files=5 imported_items=2 repeated_files=1 empty_files=1 failed_files=1" in result.stdout
    saved_archive = database.read_bytes()
    preview = preview_from(source)
    assert preview.returncode == 1
    assert "files=5 ready_items=0 repeated_files=3 empty_files=1 failed_files=1" in preview.stdout
    assert database.read_bytes() == saved_archive
    assert "different profile" in import_from(mixed, "warlock-hc").stderr
    assert "filename prefix" in import_from(other, "warlock-hc").stderr
    assert "stash era" in import_from(mixed, "expansion-sc").stderr
    assert all(path.read_bytes() == data for path, data in original.items())
    for changed in (gomule_stash(armor), gomule_stash()):
        mixed.write_bytes(changed)
        assert "changed after import" in import_from(mixed).stderr
        assert "changed after import" in preview_from(mixed).stderr
    mixed.write_bytes(original[mixed])
    assert "no edited save" in run("--archive-export", database, "1", root / "invalid-export").stderr
    assert not (root / "invalid-export").exists()

    for data, error in (
        (gomule_stash(rune)[:-1] + bytes([rune[-1] ^ 1]), "checksum mismatch"),
        (gomule_stash(rune, version=99), "version 105"),
        (gomule_stash(rune, rune, count=1), "Unexpected bytes"),
        (gomule_stash(rune, compact_rune(105)), "position or stack"),
    ):
        broken.write_bytes(data)
        refused = import_from(broken)
        assert refused.returncode == 1 and error in refused.stderr, refused
        assert broken.read_bytes() == data
    assert "archive items=4" in run("--archive-list", database).stdout

    with closing(sqlite3.connect(database)) as db:
        db.execute("""CREATE TRIGGER stop_import BEFORE INSERT ON items
                      WHEN NEW.source_index = 2 BEGIN SELECT RAISE(ABORT, 'test rollback'); END""")
        db.commit()
    broken.write_bytes(gomule_stash(rune, armor))
    assert "test rollback" in import_from(broken).stderr
    assert "archive items=4" in run("--archive-list", database).stdout
    with closing(sqlite3.connect(database)) as db:
        assert db.execute("SELECT count(*) FROM deposits").fetchone() == (3,)

    rules = source / "sort-rules.txt"
    rules.write_text("Runes | type=rune\n", encoding="utf-8")
    sorted_items = run("--archive-set-rules", database, rules, "--tables", tables)
    assert sorted_items.returncode == 0, sorted_items.stderr
    assert "archive items=3" in run("--archive-list", database, "--category", "Runes").stdout

    withdraw = run("--archive-withdraw", database, hero, "inventory", "1,2", "--tables", tables)
    assert withdraw.returncode == 0, withdraw.stderr
    output = root / "gomule-withdrawal"
    exported = run("--archive-export-withdrawal", database, "1", output)
    assert exported.returncode == 0, exported.stderr
    inspection = run("--items", output / "saves" / hero.name, "--tables", tables)
    assert inspection.returncode == 0, inspection.stderr
    assert "declared=2 decoded=2" in inspection.stdout and "sockets_filled=1" in inspection.stdout
    assert "code=cap mode=0" in inspection.stdout
    assert "code=r01 mode=6" in inspection.stdout
    assert "already_imported=true" in import_from(mixed).stdout
    assert "archive items=2" in run("--archive-list", database).stdout
    assert hero.read_bytes() == character(105, (), era=3)

    target = source / "ModernSharedStashSoftCoreV2.d2i"
    normal = stash_tab(0, 105, item_list())
    target.write_bytes(normal + stash_tab(1, 105, item_list(compact_rune(105, stack=7))))
    args = (database, target, "2", "3,4", "--tables", tables)
    plan = run("--archive-preview-withdrawal-shared", *args)
    assert plan.returncode == 0 and "stack=r01 before=7 added=2 after=9" in plan.stdout, plan
    assert run("--archive-withdraw-shared", *args).returncode == 0
    out = root / "gomule-stack-withdrawal"
    assert run("--archive-export-withdrawal", database, "2", out).returncode == 0
    assert (out / "saves" / target.name).read_bytes() == normal + stash_tab(1, 105, item_list(compact_rune(105, stack=9)))
    assert target.read_bytes() == normal + stash_tab(1, 105, item_list(compact_rune(105, stack=7)))
    assert "archive items=0" in run("--archive-list", database).stdout

    previous = root / "gomule-upgrade.sqlite3"
    previous_hero = root / "GoMuleUpgradeQA.d2s"
    previous_hero.write_bytes(character(105, (rune,)))
    assert run("--archive-deposit", previous, previous_hero, "1").returncode == 0
    with closing(sqlite3.connect(previous)) as db:
        drop_sorting_schema(db)
        db.executescript("DROP INDEX gomule_source; ALTER TABLE deposits DROP COLUMN gomule; "
                         "PRAGMA user_version=3;")
    assert "archive items=1" in run("--archive-list", previous).stdout
    before_upgrade = previous.read_bytes()
    preview = run("--archive-preview-gomule", previous, mixed, "warlock-sc", "--tables", tables)
    assert preview.returncode == 0 and "ready_items=2" in preview.stdout, preview
    assert previous.read_bytes() == before_upgrade
    upgraded = run("--archive-import-gomule", previous, mixed, "warlock-sc", "--tables", tables)
    assert upgraded.returncode == 0, upgraded.stderr
    assert "archive items=3" in run("--archive-list", previous).stdout
    saved = run("--archive-export", previous, "1", root / "gomule-upgrade-export")
    assert saved.returncode == 0, saved.stderr


def check_archive_sorting(executable, root):
    database = root / "sorted.sqlite3"
    tables = root / "tables"
    hero = root / "SortingQA.d2s"
    rune = compact_rune(105, stack=None)
    child = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    armor = extended_armor() + child
    hero_save = character(105, (armor, rune))
    hero.write_bytes(hero_save)
    rules = root / "rules.txt"

    def run(*args):
        return subprocess.run([executable, *args], capture_output=True, encoding="utf-8", timeout=10)

    def install(text):
        rules.write_bytes(text.encode("utf-8-sig"))
        return run("--archive-set-rules", database, rules, "--tables", tables)

    def categories():
        result = run("--archive-categories", database)
        assert result.returncode == 0, result.stderr
        return result.stdout.splitlines()

    deposit = run("--archive-deposit", database, hero, "1,2", "--tables", tables)
    assert deposit.returncode == 0, deposit.stderr
    with closing(sqlite3.connect(database)) as db:
        drop_sorting_schema(db)
        db.execute("PRAGMA user_version=4")
        original_rows = db.execute("SELECT id, record FROM items ORDER BY id").fetchall()
    assert categories() == ['category="Unsorted" items=2']
    legacy = run("--archive-list", database, "--category", "Unsorted", "--property", "defense", "--tables", tables)
    assert legacy.returncode == 0 and 'property=defense value=25' in legacy.stdout, legacy
    assert "archive items=0" in run("--archive-list", database, "--category", "Runes").stdout

    first_rules = ("# First match wins\r\n\r\n"
                   "Наборы | type=head quality=set min_level=24 max_level=24\r\n"
                   "Other armor | type=armo\r\n"
                   "Unused | code=r01 max_level=0\r\n"
                   "Runes | type=rune quality=normal\r\n"
                   "Loose runes | code=r01\r\n")
    rules.write_bytes(first_rules.encode("utf-8-sig"))
    archive_before = database.read_bytes()
    draft = run("--archive-preview-rules", database, rules, "--tables", tables)
    assert draft.returncode == 0, draft.stderr
    assert database.read_bytes() == archive_before
    applied = install(first_rules)
    assert applied.returncode == 0 and "rules=5" in applied.stdout, applied
    assert draft.stdout.splitlines() == categories()
    listing = run("--archive-list", database, "--category", "Наборы")
    assert listing.returncode == 0 and "archive items=1" in listing.stdout, listing
    assert 'code=cap quality=5 level=24 category="Наборы"' in listing.stdout
    assert 'category="Runes" items=1' in categories()
    assert 'category="Other armor" items=0' in categories()
    assert 'category="Unused" items=0' in categories()
    assert 'category="Loose runes" items=0' in categories()
    assert categories()[-1] == 'category="Unsorted" items=0'
    assert "archive items=0" in run("--archive-list", database, "--category", "' OR 1=1 --").stdout

    stash = root / "new-runes.d2x"
    stash_contents = gomule_stash(rune, rune)
    stash.write_bytes(stash_contents)
    imported = run("--archive-import-gomule", database, stash, "warlock-sc", "--tables", tables)
    assert imported.returncode == 0, imported.stderr
    assert 'category="Runes" items=3' in categories()

    previous_counts = categories()
    for invalid in (
        "Other | type=typo\n",
        "Other | code=xxxx\n",
        "Other | quality=legendary\n",
        "Other | min_level=25 max_level=24\n",
        "Other | max_level=128\n",
        "Other | code=r01 code=cap\n",
        "Other | type=rune rubbish\n",
        "Other |\n",
        "Unsorted | *\n",
    ):
        denied = install(first_rules + invalid)
        assert denied.returncode == 1, denied
        assert categories() == previous_counts

    with closing(sqlite3.connect(database)) as db:
        db.executescript("""CREATE TRIGGER stop_rules BEFORE INSERT ON sorting_rules
                         WHEN NEW.category = 'Stop'
                         BEGIN SELECT RAISE(ABORT, 'test rule rollback'); END;""")
    denied = install("Runes again | type=rune\nStop | type=armo\n")
    assert denied.returncode == 1 and "test rule rollback" in denied.stderr
    assert categories() == previous_counts

    changed = install("Armor | type=armo\nSpare | code=r01 quality=normal\nOther | *\n")
    assert changed.returncode == 0, changed.stderr
    assert categories() == ['category="Armor" items=1', 'category="Other" items=0',
                            'category="Spare" items=3', 'category="Unsorted" items=0']
    with closing(sqlite3.connect(database)) as db:
        assert db.execute("SELECT id, record FROM items WHERE deposit_id=1 ORDER BY id").fetchall() == original_rows
        assert db.execute("PRAGMA user_version").fetchone() == (10,)

    empty_save = root / "SortingWithdrawQA.d2s"
    empty_save.write_bytes(character(105, ()))
    withdrawn = run("--archive-withdraw", database, empty_save, "inventory", "2", "--tables", tables)
    assert withdrawn.returncode == 0, withdrawn.stderr
    assert 'category="Spare" items=2' in categories()
    remaining = run("--archive-list", database, "--category", "Spare", "--property", "item_level", "--tables", tables)
    assert remaining.returncode == 0 and "archive items=2" in remaining.stdout and "id=2 " not in remaining.stdout
    assert install("# Remove custom rules\n").returncode == 0
    assert categories() == ['category="Unsorted" items=3']
    assert hero.read_bytes() == hero_save and stash.read_bytes() == stash_contents


def check_archive_properties(executable, root):
    database = root / "properties.sqlite3"
    tables = root / "tables"
    stash = root / "properties.d2x"
    rune = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)

    def runeword(base, bonus):
        fields = (((1 << 11) | (1 << 26), 32), (3, 3), (0, 3), (0, 4), (0, 4), (0, 4), (5, 3))
        bits = "".join(little_bits(value, width) for value, width in fields)
        bits += "01000" "11110" "11001" "10"  # cap
        fields = (
            (2, 3), (0, 32), (30, 7), (2, 4), (0, 1), (0, 1), (1, 16), (0, 1),
            (40, 8), (0, 6), (0, 1), (2, 3),  # defense, indestructible, no quantity, two sockets
            (39, 9), (base + 10, 6), (511, 9),
            (39, 9), (bonus + 10, 6), (7, 9), (18, 8), (511, 9), (0, 1),
        )
        return bits_to_bytes(bits + "".join(little_bits(value, width) for value, width in fields)) + rune * 2

    def run(*args):
        return subprocess.run([executable, *args], capture_output=True, encoding="utf-8", timeout=10)

    stash.write_bytes(gomule_stash(extended_armor(sockets=2) + rune, runeword(-5, 7), runeword(10, 3),
                                   runeword(4, 10), extended_ring(0, 0), extended_armor(sockets=2, filled=0)))
    imported = run("--archive-import-gomule", database, stash, "warlock-sc", "--tables", tables)
    assert imported.returncode == 0, imported.stderr
    rules = root / "properties.txt"
    rules.write_text("Sets | quality=set\nRings | type=ring\n", encoding="utf-8")
    applied = run("--archive-set-rules", database, rules, "--tables", tables)
    assert applied.returncode == 0, applied.stderr
    original = database.read_bytes()

    def check(key, expected, *args):
        result = run("--archive-list", database, "--property", key, *args, "--tables", tables)
        assert result.returncode == 0, result.stderr
        header, *rows = result.stdout.splitlines()
        assert header == f"archive items={len(expected)}" and len(rows) == len(expected), result.stdout
        for line, (item_id, value) in zip(rows, expected):
            assert line.startswith(f"id={item_id} ") and line.endswith(f" property={key.lower()} value={value}"), line

    # Match each roll independently, including runewords but excluding conditional set effects.
    check("resistance", [(3, 10), (4, 10), (2, 7)])
    check("resistance", [(2, 7), (4, 4), (3, 3)], "--min", "+3", "--max", "7")
    check("resistance", [(2, -5)], "--max", "-1")
    check("resistance", [], "--min", "11")
    check("MAXHP", [(2, 18), (3, 18), (4, 18)], "--min", "18", "--max", "18")
    check("defense", [(1, 25), (6, 25)], "--category", "Sets")
    check("quantity", [(1, 7), (6, 7)])
    check("sockets", [(1, 2), (2, 2), (3, 2), (4, 2), (6, 2)])
    check("occupied_sockets", [(1, 1), (6, 0)], "--max", "1")
    check("empty_sockets", [(6, 2), (1, 1)], "--min", "1")
    check("empty_sockets", [(2, 0), (3, 0), (4, 0)], "--max", "0")
    check("item_level", [(5, 30)], "--category", "Rings")
    check("item_level", [], "--max", "1")  # Socketed runes are not standalone matches.

    query = ("--property", "defense", "--tables", tables)
    for args in (("--property", "defense"), ("--min", "2"), (*query, "--min", "9", "--max", "1"),
                 (*query, "--min", "3x"), (*query, "--max", str(2**63)), (*query, "--property", "maxhp")):
        rejected = run("--archive-list", database, *args)
        assert rejected.returncode == 1, rejected
    assert database.read_bytes() == original

    with closing(sqlite3.connect(database)) as db, db:
        db.execute("UPDATE items SET record = X'00' WHERE id = 4")
    corrupt = run("--archive-list", database, *query)
    assert corrupt.returncode == 1 and "Archive item 4" in corrupt.stderr and not corrupt.stdout, corrupt


def check_shared_archive_deposit(executable, root):
    database = root / "shared-deposit.sqlite3"
    stash = root / "ModernSharedStashHardCoreV2.d2i"
    tables = root / "tables"
    selected = compact_rune(105, page=5, x=3, y=0, stack=None)
    kept = compact_rune(105, page=5, x=2, y=0, stack=None)
    socket = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    armor = extended_armor() + socket
    advanced = stash_tab(1, 105, item_list(compact_rune(105, stack=12)))
    readonly = stash_tab(0, 105, item_list(selected), withdraw_only=True)
    original = advanced + stash_tab(0, 105, item_list(armor, kept, selected)) + readonly
    stash.write_bytes(original)

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    def deposit(tab, indices):
        return run("--archive-deposit-shared", database, stash, tab, indices, "--tables", tables)

    for tab, indices in [("0", "1"), ("1", "1"), ("2", "1,1"), ("2", "4"), ("3", "1")]:
        denied = deposit(tab, indices)
        assert denied.returncode == 1, denied
    assert not database.exists()

    source = deposit("2", "3,1")
    assert source.returncode == 0 and "batch=1 deposited=2" in source.stdout, source
    assert "already_stored=true" in deposit("2", "1,3").stdout
    conflicting = deposit("2", "2")
    assert conflicting.returncode == 1 and "already deposited" in conflicting.stderr, conflicting
    with closing(sqlite3.connect(database)) as db:
        assert db.execute("SELECT era, hardcore FROM deposits").fetchall() == [(3, 1)]
        assert db.execute("SELECT source_index, record FROM items ORDER BY id").fetchall() == [
            (1, armor), (3, selected)
        ]

    output = root / "shared-deposit-export"
    exported = run("--archive-export", database, "1", output)
    assert exported.returncode == 0, exported.stderr
    copy = output / "saves" / stash.name
    assert copy.read_bytes() == advanced + stash_tab(0, 105, item_list(kept)) + readonly
    assert stash.read_bytes() == original
    second = run("--archive-deposit-shared", database, copy, "2", "1", "--tables", tables)
    assert second.returncode == 0 and "batch=2 deposited=1" in second.stdout, second


def check_stacked_archive_deposit(executable, root):
    database = root / "stacked-deposit.sqlite3"
    stash = root / "ModernSharedStashSoftCoreV2.d2i"
    tables = root / "tables"
    rune = compact_rune(105, mode=4, x=11, y=0, stack=7)
    gem = compact_gem(105, stack=4)
    normal = stash_tab(0, 105, item_list())
    readonly = stash_tab(1, 105, item_list(gem), withdraw_only=True)
    original = normal + stash_tab(1, 105, item_list(rune, gem)) + readonly
    stash.write_bytes(original)

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    def deposit(path, tab, item, quantity):
        return run("--archive-deposit-stack", database, path, tab, item, quantity, "--tables", tables)

    for tab, item, quantity in [("1", "1", "1"), ("3", "1", "1"), ("2", "3", "1"),
                                ("2", "1", "0"), ("2", "2", "5")]:
        assert deposit(stash, tab, item, quantity).returncode == 1
    assert not database.exists()

    partial = deposit(stash, "2", "1", "3")
    assert partial.returncode == 0 and "batch=1 deposited=3" in partial.stdout, partial
    repeat = deposit(stash, "2", "1", "3")
    assert repeat.returncode == 0 and "already_stored=true" in repeat.stdout, repeat
    assert deposit(stash, "2", "1", "4").returncode == 1
    output = root / "stack-partial"
    exported = run("--archive-export", database, "1", output)
    assert exported.returncode == 0, exported.stderr
    copy = output / "saves" / stash.name
    remainder = compact_rune(105, mode=4, x=11, y=0, stack=4)
    assert copy.read_bytes() == normal + stash_tab(1, 105, item_list(remainder, gem)) + readonly

    full = deposit(copy, "2", "2", "4")
    assert full.returncode == 0 and "batch=2 deposited=4" in full.stdout, full
    second_output = root / "stack-full"
    exported = run("--archive-export", database, "2", second_output)
    assert exported.returncode == 0, exported.stderr
    assert (second_output / "saves" / stash.name).read_bytes() == (
        normal + stash_tab(1, 105, item_list(remainder)) + readonly
    )
    with closing(sqlite3.connect(database)) as db:
        records = db.execute("SELECT record FROM items ORDER BY id").fetchall()
        assert records == [(compact_rune(105, x=0, y=0, stack=None),)] * 3 + [
            (compact_gem(105, x=0, y=0, stack=None),)
        ] * 4
    receiver = root / "StackReceiver.d2s"
    receiver.write_bytes(character(105, ()))
    withdrawn = run("--archive-withdraw", database, receiver, "inventory", "1,2,4,5", "--tables", tables)
    assert withdrawn.returncode == 0 and "withdrawn=4" in withdrawn.stdout, withdrawn
    assert stash.read_bytes() == original

    # Return the remaining three units. One stack exists, the gem stack was emptied.
    target = second_output / "saves" / stash.name
    before = database.read_bytes(), target.read_bytes()
    options = ("--tables", tables)
    ids = "3,6,7"
    preview = run("--archive-preview-withdrawal-shared", database, target, "2", ids, *options)
    assert preview.returncode == 0, preview.stderr
    assert preview.stdout.splitlines() == ["stack=gcv before=0 added=2 after=2",
                                           "stack=r01 before=4 added=1 after=5"]
    assert before == (database.read_bytes(), target.read_bytes())
    assert run("--archive-withdraw-shared", database, target, "2", ids).returncode == 1
    assert run("--archive-withdraw-shared", database, target, "3", ids, *options).returncode == 1

    def withdraw(*records, preview_only=False):
        test = root / "stack-limit" / stash.name
        test.parent.mkdir(exist_ok=True)
        test.write_bytes(normal + stash_tab(1, 105, item_list(*records)))
        command = "--archive-preview-withdrawal-shared" if preview_only else "--archive-withdraw-shared"
        return run(command, database, test, "2", ids, *options)

    full = withdraw(compact_gem(105, stack=97), compact_rune(105, stack=98), preview_only=True)
    assert full.returncode == 0 and full.stdout.count("after=99") == 2, full
    incompatible = bytearray(rune)
    incompatible[0] ^= 0x10
    for invalid in [(incompatible,), (compact_rune(105, stack=99),), (compact_gem(105, stack=98),),
                    (rune, rune), (compact_rune(105, stack=0),), (compact_gem(105, stack=None),)]:
        rejected = withdraw(*invalid)
        assert rejected.returncode == 1, rejected
        assert database.read_bytes() == before[0]
    request = ("--archive-withdraw-shared", database, target, "2", ids, *options)
    returned = run(*request)
    assert returned.returncode == 0 and "batch=2 withdrawn=3" in returned.stdout, returned
    assert "already_withdrawn=true" in run(*request).stdout
    assert "archive items=0" in run("--archive-list", database).stdout
    output = root / "returned-stacks"
    assert run("--archive-export-withdrawal", database, "2", output).returncode == 0
    new_gem = bytearray(compact_gem(105, x=0, y=0, stack=2))
    new_gem[2] |= 0x80  # JustSaved on newly serialized stacks
    expected = item_list(compact_rune(105, mode=4, x=11, y=0, stack=5), new_gem)
    assert (output / "saves" / stash.name).read_bytes() == normal + stash_tab(1, 105, expected) + readonly
    assert target.read_bytes() == before[1] and stash.read_bytes() == original


def check_direct_moves(executable, root):
    hero, recipient = root / "Mover.d2s", root / "Recipient.d2s"
    stash = root / "ModernSharedStashSoftCoreV2.d2i"
    slots = [compact_rune(105, page=1, x=x, y=0, stack=None) for x in range(2)]
    hero.write_bytes(character(105, slots))
    recipient.write_bytes(character(105, []))
    empty = stash_tab(0, 105, item_list())
    stacks = stash_tab(1, 105, item_list(compact_rune(105, stack=97)))
    stash.write_bytes(empty + stacks)
    original = [path.read_bytes() for path in (hero, recipient, stash)]

    def move(source, tab, items, count, target, dest, output):
        return subprocess.run([executable, "--move-batch", source, tab, items, count, target, dest, output,
                               "--tables", root / "tables"], capture_output=True, text=True, timeout=10)

    preview = move(hero, "character", "2,1", "1", stash, "2", "--preview")
    assert preview.returncode == 0 and "before=97 after=99" in preview.stdout, preview
    pair = root / "direct-pair"
    moved = move(hero, "character", "2,1", "1", stash, "2", pair)
    assert moved.returncode == 0, moved.stderr
    assert (pair / "saves" / hero.name).read_bytes() == character(105, [])
    assert (pair / "saves" / stash.name).read_bytes() == empty + stash_tab(1, 105, item_list(compact_rune(105, stack=99)))
    assert move(hero, "character", "1", "1", stash, "2", pair).returncode == 1

    between = root / "direct-tabs"
    moved = move(stash, "2", "1", "2", stash, "1", between)
    assert moved.returncode == 0, moved.stderr
    loose = [compact_rune(105, x=x, y=0, stack=None) for x in range(2)]
    copy = between / "saves" / stash.name
    assert copy.read_bytes() == stash_tab(0, 105, item_list(*loose)) + stash_tab(1, 105, item_list(compact_rune(105, stack=95)))
    restored = root / "direct-restored"
    assert move(copy, "1", "1,2", "1", copy, "2", restored).returncode == 0
    assert (restored / "saves" / stash.name).read_bytes() == original[2]
    for source, tab in [(hero, "character"), (stash, "2")]:
        output = root / ("direct-" + tab)
        moved = move(source, tab, "1", "1", recipient, "inventory", output)
        assert moved.returncode == 0, moved.stderr
        assert (output / "saves" / recipient.name).read_bytes() == character(105, slots[:1])
    assert original == [path.read_bytes() for path in (hero, recipient, stash)]
    blocked = root / "direct-blocked"
    for target, dest in [(hero, "inventory"), (recipient, "cube"), (stash, "3")]:
        assert move(hero, "character", "1", "1", target, dest, blocked).returncode == 1
    assert move(stash, "2", "1", "98", recipient, "inventory", blocked).returncode == 1
    recipient.write_bytes(character(105, [], hardcore=True))
    assert move(hero, "character", "1", "1", recipient, "inventory", blocked).returncode == 1
    assert not blocked.exists()

    # A two-item batch must keep each parent record paired with its own socket contents.
    rune = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    gem = compact_gem(105, mode=6, page=0, x=0, y=0, stack=None)
    gear = (extended_armor(sockets=1) + rune, extended_armor(x=2, sockets=2) + gem)
    hero_data = character(105, gear)
    hero.write_bytes(hero_data)
    geared_stash = root / "direct-equipment"
    moved = move(hero, "character", "1,2", "1", stash, "1", geared_stash)
    assert moved.returncode == 0, moved.stderr
    outgoing_hero = geared_stash / "saves" / hero.name
    outgoing_stash = geared_stash / "saves" / stash.name
    assert outgoing_hero.read_bytes() == character(105, [])
    assert outgoing_stash.read_bytes() == stash_tab(0, 105, item_list(*gear)) + stacks
    returned = root / "direct-equipment-return"
    moved = move(outgoing_stash, "1", "1,2", "1", outgoing_hero, "personal-stash", returned)
    assert moved.returncode == 0, moved.stderr
    assert (returned / "saves" / hero.name).read_bytes() == hero_data
    assert (returned / "saves" / stash.name).read_bytes() == original[2]
    assert hero.read_bytes() == hero_data and stash.read_bytes() == original[2]

    old_hero = root / "LegacyBatch.d2s"
    old_dir = root / "direct-legacy"
    old_dir.mkdir()
    old_stash = old_dir / "SharedStashSoftCoreV2.d2i"
    old_rune = compact_rune(99, mode=6, page=0, x=0, y=0)
    old_gear = (extended_armor(version=99) + old_rune, compact_gem(99, x=2, y=0))
    old_hero_data = character(99, old_gear)
    old_empty = stash_tab(0, 99, item_list(), format=1)
    old_neighbor = stash_tab(0, 99, item_list(compact_rune(99)), format=1)
    old_hero.write_bytes(old_hero_data)
    old_stash.write_bytes(old_empty + old_neighbor)
    preview = move(old_hero, "character", "1,2", "1", old_stash, "1", "--preview")
    assert preview.returncode == 0 and preview.stdout.splitlines() == ["cap x=0 y=0", "gcv x=2 y=0"], preview
    old_out = old_dir / "forward"
    moved = move(old_hero, "character", "1,2", "1", old_stash, "1", old_out)
    assert moved.returncode == 0, moved.stderr
    assert (old_out / "saves" / old_hero.name).read_bytes() == character(99, ())
    assert (old_out / "saves" / old_stash.name).read_bytes() == (
        stash_tab(0, 99, item_list(*old_gear), format=1) + old_neighbor
    )
    old_return = old_dir / "return"
    moved = move(old_out / "saves" / old_stash.name, "1", "1,2", "1",
                 old_out / "saves" / old_hero.name, "personal-stash", old_return)
    assert moved.returncode == 0, moved.stderr
    assert (old_return / "saves" / old_hero.name).read_bytes() == old_hero_data
    assert (old_return / "saves" / old_stash.name).read_bytes() == old_empty + old_neighbor
    assert old_hero.read_bytes() == old_hero_data and old_stash.read_bytes() == old_empty + old_neighbor
    recipient.write_bytes(character(105, (), era=2))
    mixed = move(old_stash, "2", "1", "1", recipient, "inventory", blocked)
    assert mixed.returncode == 1 and "matching v99 or v105 item formats" in mixed.stderr, mixed
    assert not blocked.exists()


def check_cube_archive(executable, root):
    tables = root / "tables"
    archive = root / "cube.sqlite3"
    hero = root / "CubeKeeper.d2s"
    box = compact_cube(page=1, x=0, y=0, stack=None)
    cube_rune = compact_rune(105, page=4, x=2, y=3, stack=None)
    original = character(105, [box, cube_rune])
    hero.write_bytes(original)

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    deposit = run("--archive-deposit", archive, hero, "2", "--tables", tables)
    assert deposit.returncode == 0 and "deposited=1" in deposit.stdout, deposit
    deposit_folder = root / "cube-deposit"
    exported = run("--archive-export", archive, "1", deposit_folder)
    assert exported.returncode == 0, exported.stderr
    edited = deposit_folder / "saves" / hero.name
    assert edited.read_bytes() == character(105, [box])

    missing = root / "MissingCube.d2s"
    missing.write_bytes(character(105, ()))
    refused = run("--archive-withdraw", archive, missing, "cube", "1", "--tables", tables)
    assert refused.returncode == 1 and "must have the Horadric Cube" in refused.stderr, refused
    full = root / "FullCube.d2s"
    full.write_bytes(character(105, [box] + [
        compact_rune(105, page=4, x=x, y=y, stack=None) for y in range(4) for x in range(3)
    ]))
    refused = run("--archive-withdraw", archive, full, "cube", "1", "--tables", tables)
    assert refused.returncode == 1 and "no contiguous space" in refused.stderr, refused
    preview = run("--archive-preview-withdrawal", archive, edited, "cube", "1", "--tables", tables)
    assert preview.returncode == 0 and "grid=3x4 incoming=1" in preview.stdout, preview
    assert "item=r01 x=0 y=0 size=1x1" in preview.stdout
    received = run("--archive-withdraw", archive, edited, "cube", "1", "--tables", tables)
    assert received.returncode == 0 and "withdrawn=1" in received.stdout, received
    output = root / "cube-withdrawal"
    exported = run("--archive-export-withdrawal", archive, "1", output)
    assert exported.returncode == 0, exported.stderr
    placed = compact_rune(105, page=4, x=0, y=0, stack=None)
    assert (output / "saves" / hero.name).read_bytes() == character(105, [box, placed])
    assert hero.read_bytes() == original


def check_gold_bank(executable, root):
    database = root / "gold.sqlite3"
    tables = root / "tables"
    filename = "ModernSharedStashSoftCoreV2.d2i"
    rules = root / "empty-rules.txt"
    rules.write_text("", encoding="utf-8")

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    def transfer(path, direction, amount, tab="1"):
        return run("--archive-gold-transfer", database, path, tab, direction, str(amount))

    def balance(name=filename):
        result = run("--archive-gold-balance", database, name)
        assert result.returncode == 0, result.stderr
        return result.stdout.strip()

    assert run("--archive-set-rules", database, rules, "--tables", tables).returncode == 0
    with closing(sqlite3.connect(database)) as db, db:
        restore_old_sorting_schema(db)
        db.executescript("DROP TABLE gold_transfers; DROP TABLE gold_balances; "
                         "ALTER TABLE deposits DROP COLUMN item_version; PRAGMA user_version=5;")
    assert balance() == "balance=0"
    assert transfer(root / "absent.d2i", "deposit", 10).returncode == 1

    stash = root / filename
    first_tab = stash_tab(0, 105, item_list(compact_rune(105, x=0, y=0, stack=None)), gold=2_500_000)
    for index in range(5):
        neighbor = stash_tab(0, 105, item_list(compact_rune(105, x=index, y=1, stack=None)), gold=33)
        original = first_tab + neighbor
        stash.write_bytes(original)
        result = transfer(stash, "deposit", 2_500_000)
        assert result.returncode == 0 and f"balance={(index + 1) * 2_500_000}" in result.stdout, result
        assert stash.read_bytes() == original
    assert balance() == "balance=12500000"
    assert balance("ModernSharedStashHardCoreV2.d2i") == "balance=0"
    repeat = transfer(stash, "deposit", 2_500_000)
    assert repeat.returncode == 0 and "batch=5" in repeat.stdout and "repeated=true" in repeat.stdout, repeat
    assert transfer(stash, "deposit", 1).returncode == 1
    item_branch = run("--archive-deposit-shared", database, stash, "1", "1", "--tables", tables)
    assert item_branch.returncode == 1 and "already used" in item_branch.stderr, item_branch

    output = root / "gold-deposit-output"
    exported = run("--archive-export-gold", database, "5", output)
    assert exported.returncode == 0, exported.stderr
    expected = bytearray(original)
    struct.pack_into("<I", expected, 12, 0)
    assert (output / "saves" / filename).read_bytes() == expected

    target = output / "saves" / filename
    blocked = transfer(target, "withdraw", 2_500_001)
    assert blocked.returncode == 1 and "limit" in blocked.stderr, blocked
    blocked = transfer(target, "withdraw", 1, tab="2")
    assert blocked.returncode == 1 and "supported shared gold tab" in blocked.stderr, blocked
    huge = 10 ** 30
    with closing(sqlite3.connect(database)) as db, db:
        db.execute("UPDATE gold_balances SET balance = ? WHERE era = 3 AND hardcore = 0", (str(huge),))
    result = transfer(target, "withdraw", 1_234_567)
    assert result.returncode == 0 and f"balance={huge - 1_234_567}" in result.stdout, result
    assert balance() == f"balance={huge - 1_234_567}"
    assert target.read_bytes() == expected

    legacy = root / "SharedStashHardCoreV2.d2i"
    legacy_original = stash_tab(0, 99, item_list(), format=1) + stash_tab(
        0, 99, item_list(), gold=17, format=1
    )
    legacy.write_bytes(legacy_original)
    result = transfer(legacy, "deposit", 10, tab="2")
    assert result.returncode == 0 and "batch=7 balance=10 stash_gold=7" in result.stdout, result
    assert balance(legacy.name) == "balance=10"
    assert legacy.read_bytes() == legacy_original


def check_character_gold_bank(executable, root):
    database = root / "character-gold.sqlite3"
    tables = root / "tables"
    stash = root / "ModernSharedStashSoftCoreV2.d2i"
    stash.write_bytes(stash_tab(0, 105, item_list(), gold=30_000))
    rules = root / "empty-rules.txt"
    rules.write_text("", encoding="utf-8")
    hero = root / "GoldKeeper.d2s"
    rune = compact_rune(105, page=1, x=0, y=0, stack=None)
    original = character(105, [rune], stats=((0, 32), (12, 12), (13, 42000), (15, 2_490_000)))
    hero.write_bytes(original)

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    def transfer(path, destination, direction, amount):
        return run("--archive-gold-transfer", database, path, destination, direction, str(amount))

    assert run("--archive-set-rules", database, rules, "--tables", tables).returncode == 0
    with closing(sqlite3.connect(database)) as db, db:
        restore_old_sorting_schema(db)
        db.executescript("ALTER TABLE deposits DROP COLUMN item_version; PRAGMA user_version=6;")
    assert transfer(stash, "1", "deposit", 25_000).returncode == 0
    assert transfer(hero, "wallet", "deposit", 1).returncode == 1
    assert "character gold limit" in transfer(hero, "personal-stash", "withdraw", 10_001).stderr
    assert "character gold limit" in transfer(hero, "wallet", "withdraw", 120_001).stderr
    assert "insufficient gold" in transfer(hero, "wallet", "withdraw", 25_001).stderr
    result = transfer(hero, "wallet", "withdraw", 15_000)
    assert result.returncode == 0 and "batch=2 balance=10000 character_gold=15000" in result.stdout, result
    repeat = transfer(hero, "wallet", "withdraw", 15_000)
    assert repeat.returncode == 0 and "repeated=true" in repeat.stdout, repeat
    assert transfer(hero, "personal-stash", "deposit", 100).returncode == 1
    assert run("--archive-deposit", database, hero, "1", "--tables", tables).returncode == 1

    output = root / "wallet-output"
    exported = run("--archive-export-gold", database, "2", output)
    assert exported.returncode == 0, exported.stderr
    edited = output / "saves" / hero.name
    assert edited.read_bytes() == character(
        105, [rune], stats=((0, 32), (12, 12), (13, 42000), (14, 15_000), (15, 2_490_000))
    )
    result = transfer(edited, "personal-stash", "deposit", 500_000)
    assert result.returncode == 0 and "balance=510000 character_gold=1990000" in result.stdout, result
    recovered = root / "character-gold-recovery"
    assert run("--archive-export-gold", database, "3", recovered).returncode == 0
    assert (recovered / "saves" / hero.name).read_bytes() == character(
        105, [rune], stats=((0, 32), (12, 12), (13, 42000), (14, 15_000), (15, 1_990_000))
    )
    assert hero.read_bytes() == original
    assert run("--archive-gold-balance", database, hero).stdout.strip() == "balance=510000"
    hard = root / "HardcoreGold.d2s"
    hard.write_bytes(character(105, [], hardcore=True, stats=((12, 12),)))
    assert run("--archive-gold-balance", database, hard).stdout.strip() == "balance=0"


def check_equipped_positions(executable, root):
    tables = root / "tables"
    socket = compact_rune(105, mode=6, page=0, x=0, y=0, stack=None)
    primary = extended_armor(mode=1, slot=4, page=0) + socket
    alternate = extended_armor(mode=1, slot=11, page=0) + socket
    belt = compact_rune(105, mode=2, x=13, y=0, page=0, stack=None)
    fixture = character(105, [primary, alternate, belt])
    output = inspect(executable, root / "Equipped.d2s", fixture, "--items", tables=tables)
    assert output.returncode == 0, output.stderr
    assert "index=1 body_slot=4" in output.stdout
    assert "index=2 body_slot=11" in output.stdout
    assert "index=3 belt_slot=13" in output.stdout
    assert output.stdout.count("mode=6 page_id=0") == 2


def check_other_character_items(executable, root):
    tables = root / "tables"
    for version in (99, 105):
        body = compact_gem(version, mode=2, x=9, y=0, page=0, stack=None)
        socket = compact_rune(version, mode=6, page=0, x=0, y=0, stack=None)
        hireling = extended_armor(version=version, mode=1, slot=1, page=0) + socket
        header = struct.pack("<III", 0x1234, 17, 29)
        suffix = b"JM\x02\x00" + header + item_list(body) + header + item_list() + b"jf" + item_list(hireling) + b"kf\x00"
        fixture = character(version, [], other_items=suffix)
        output = inspect(executable, root / "OtherGear.d2s", fixture, "--character-gear", tables=tables)
        assert output.returncode == 0, output.stderr
        assert "corpses=2\ncorpse=1\nitems declared=1 decoded=1" in output.stdout
        assert "belt_slot=9" in output.stdout
        assert "corpse=2\nitems declared=0 decoded=0\nmercenary\nitems declared=1 decoded=1" in output.stdout
        assert "body_slot=1" in output.stdout and "sockets_filled=1" in output.stdout
        empty = character(version, [], other_items=b"JM\0\0jfkf\0")
        output = inspect(executable, root / "NoGear.d2s", empty, "--character-gear", tables=tables)
        assert output.returncode == 0 and output.stdout.strip() == "corpses=0", output

    corrupted = character(105, [], other_items=b"JM\1\0" + header + b"JM\1\0")
    output = inspect(executable, root / "TruncatedGear.d2s", corrupted, "--character-gear", tables=tables)
    assert output.returncode == 1 and "Truncated bit field" in output.stderr, output
    output = inspect(executable, root / "TruncatedGear.d2s", corrupted, "--items", tables=tables)
    assert output.returncode == 0 and "items declared=0 decoded=0" in output.stdout, output


def check_archive_backup(executable, root):
    source = root / "BackupSource.sqlite3"
    tables = root / "tables"
    rules = root / "backup-rules.txt"
    rules.write_text("Runes | type=rune\n", encoding="utf-8")
    hero = root / "BackupHero.d2s"
    receiver = root / "BackupReceiver.d2s"
    shared = root / "ModernSharedStashSoftCoreV2.d2i"
    rune = compact_rune(105, page=1, x=0, y=0, stack=None)
    hero.write_bytes(character(105, [rune, compact_rune(105, page=1, x=1, y=0, stack=None)]))
    receiver.write_bytes(character(105, []))
    shared.write_bytes(stash_tab(0, 105, item_list(), gold=30_000))

    def run(*arguments):
        return subprocess.run([executable, *arguments], capture_output=True, text=True, timeout=10)

    def succeed(*arguments):
        completed = run(*arguments)
        assert completed.returncode == 0, completed.stderr
        return completed.stdout

    succeed("--archive-set-rules", source, rules, "--tables", tables)
    output = root / "complete-backup"
    with closing(sqlite3.connect(source)) as db:
        assert db.execute("PRAGMA journal_mode=WAL").fetchone() == ("wal",)
        db.execute("BEGIN")
        assert db.execute("SELECT count(*) FROM deposits").fetchone() == (0,)
        succeed("--archive-deposit", source, hero, "1,2", "--tables", tables)
        succeed("--archive-withdraw", source, receiver, "inventory", "2", "--tables", tables)
        succeed("--archive-gold-transfer", source, shared, "1", "deposit", "20000")
        assert source.with_suffix(".sqlite3-wal").stat().st_size > 32
        with closing(sqlite3.connect(source)) as writer:
            writer.execute("UPDATE gold_balances SET balance = '999999999'")
            succeed("--archive-backup", source, output)
            writer.rollback()

    copy = output / source.name
    assert list(output.iterdir()) == [copy]
    with closing(sqlite3.connect(copy)) as db:
        assert db.execute("PRAGMA journal_mode").fetchone() == ("delete",)
        assert db.execute("PRAGMA quick_check").fetchone() == ("ok",)
    assert 'category="Runes" items=1' in succeed("--archive-categories", copy)
    assert succeed("--archive-gold-balance", copy, shared.name).strip() == "balance=20000"
    copied_gold = root / "backup-gold-output"
    succeed("--archive-export-gold", copy, "1", copied_gold)
    assert (copied_gold / "saves" / shared.name).read_bytes() == stash_tab(0, 105, item_list(), gold=10_000)
    copied_item = root / "backup-item-output"
    succeed("--archive-export-withdrawal", copy, "1", copied_item)
    assert (copied_item / "saves" / receiver.name).read_bytes() == character(105, [rune])
    before = copy.read_bytes()
    assert run("--archive-backup", source, output).returncode == 1
    assert copy.read_bytes() == before
    unrelated = root / "Unrelated.sqlite3"
    with closing(sqlite3.connect(unrelated)) as db:
        db.execute("CREATE TABLE unrelated (id INTEGER)")
    rejected = root / "rejected-backup"
    assert run("--archive-backup", unrelated, rejected).returncode == 1
    assert not rejected.exists()


def check_legacy_archive(executable, root):
    work = root / "Legacy archive"
    work.mkdir()
    tables = root / "tables"
    archive = work / "Collection.sqlite3"
    hero = work / "Legacy.d2s"
    expansion = work / "Expansion.d2s"
    stash = work / "SharedStashSoftCoreV2.d2i"
    rune = compact_rune(99, mode=6, page=0, x=0, y=0)
    armor = extended_armor(version=99) + rune
    gem = compact_gem(99, x=0, y=0)
    key_rune = compact_rune(99, x=1, y=0)
    normal = stash_tab(0, 99, item_list(), format=1)
    hero_data = character(99, (armor,))
    stash_data = stash_tab(0, 99, item_list(gem, key_rune), format=1) + normal
    hero.write_bytes(hero_data)
    stash.write_bytes(stash_data)
    expansion.write_bytes(character(105, (compact_rune(105, stack=None),), era=2))

    def run(*options):
        return subprocess.run([executable, *options], capture_output=True, text=True, timeout=10)

    def succeed(*options):
        result = run(*options)
        assert result.returncode == 0, (options[0], result.stderr)
        return result.stdout

    data = ("--tables", tables)
    succeed("--archive-deposit", archive, expansion, "1", *data)
    with closing(sqlite3.connect(archive)) as db:
        restore_old_sorting_schema(db)
        db.executescript("ALTER TABLE deposits DROP COLUMN item_version; PRAGMA user_version=7;")
    assert "archive items=1" in succeed("--archive-list", archive, "--item-version", "105")
    assert "batch=2 deposited=1" in succeed("--archive-deposit", archive, hero, "1", *data)
    assert "batch=3 deposited=1" in succeed("--archive-deposit-shared", archive, stash, "1", "1", *data)
    with closing(sqlite3.connect(archive)) as db:
        assert db.execute("PRAGMA user_version").fetchone() == (10,)
        assert db.execute("SELECT item_version FROM deposits ORDER BY id").fetchall() == [(105,), (99,), (99,)]
    rules = work / "rules.txt"
    rules.write_text("Equipment | quality=set\nGems | type=gem\n", encoding="ascii")
    before_rules = archive.read_bytes()
    for operation in ("--archive-preview-rules", "--archive-set-rules"):
        missing_tables = run(operation, archive, rules)
        assert missing_tables.returncode == 1 and "required for type rules" in missing_tables.stderr
        assert archive.read_bytes() == before_rules
    succeed("--archive-set-rules", archive, rules, *data)
    assert 'category="Equipment" item_version=99' in succeed(
        "--archive-list", archive, "--item-version", "99", "--property", "item_level", *data
    )
    mixed = run("--archive-list", archive, "--property", "item_level", *data)
    assert mixed.returncode == 1 and "Select --item-version" in mixed.stderr
    rules.write_text("Sets | quality=set min_level=1\nRunes | code=r01\nOther | *\n", encoding="ascii")
    before_rules = archive.read_bytes()
    preview = succeed("--archive-preview-rules", archive, rules)
    assert archive.read_bytes() == before_rules
    assert 'category="Sets" items=1' in preview and 'category="Runes" items=1' in preview
    assert 'category="Other" items=1' in preview
    succeed("--archive-set-rules", archive, rules)
    assert succeed("--archive-categories", archive) == preview

    for batch in (1, 2, 3):
        succeed("--archive-export", archive, str(batch), work / f"deposit {batch}")
    cleared_hero = work / "deposit 2" / "saves" / hero.name
    cleared_stash = work / "deposit 3" / "saves" / stash.name
    cleared_modern = work / "deposit 1" / "saves" / expansion.name
    assert cleared_hero.read_bytes() == character(99, ())
    first_tab = stash_tab(0, 99, item_list(key_rune), format=1)
    assert cleared_stash.read_bytes() == first_tab + normal
    before = archive.read_bytes()
    for target, ids in [(cleared_hero, "1,2"), (cleared_modern, "2")]:
        for operation in ("--archive-preview-withdrawal", "--archive-withdraw"):
            result = run(operation, archive, target, "personal-stash", ids, *data)
            assert result.returncode == 1 and "match item format" in result.stderr, result
            assert archive.read_bytes() == before
    assert "grid=10x10 incoming=1" in succeed(
        "--archive-preview-withdrawal", archive, cleared_hero, "personal-stash", "2", *data
    )
    assert archive.read_bytes() == before
    succeed("--archive-withdraw", archive, cleared_hero, "personal-stash", "2", *data)
    succeed("--archive-withdraw-shared", archive, cleared_stash, "2", "3", *data)
    for batch in (1, 2):
        succeed("--archive-export-withdrawal", archive, str(batch), work / f"withdrawal {batch}")
    assert (work / "withdrawal 1" / "saves" / hero.name).read_bytes() == hero_data
    assert (work / "withdrawal 2" / "saves" / stash.name).read_bytes() == (
        first_tab + stash_tab(0, 99, item_list(gem), format=1)
    )
    assert "archive items=1" in succeed("--archive-list", archive)
    assert hero.read_bytes() == hero_data and stash.read_bytes() == stash_data

    scoped = work / "Scoped.sqlite3"
    hardcore = work / "Hardcore.d2s"
    hardcore.write_bytes(character(105, (compact_rune(105, stack=None),), era=2, hardcore=True))
    rules.write_text("Old rule | code=r01\n", encoding="ascii")
    succeed("--archive-set-rules", scoped, rules)
    succeed("--archive-deposit", scoped, expansion, "1", *data)
    succeed("--archive-deposit", scoped, hardcore, "1", *data)
    succeed("--archive-deposit-shared", scoped, stash, "1", "2", *data)
    with closing(sqlite3.connect(scoped)) as db:
        restore_old_sorting_schema(db)
        db.executescript("PRAGMA user_version=8;")
    before_scope = scoped.read_bytes()
    assert 'category="Old rule" items=3' in succeed("--archive-categories", scoped)
    rules.write_text(
        "Legacy | code=r01 profile=expansion-sc item_version=99\n"
        "Hardcore | profile=expansion-hc\n"
        "Modern | item_version=105\n"
        "Other | *\n", encoding="ascii"
    )
    scoped_preview = succeed("--archive-preview-rules", scoped, rules)
    assert scoped.read_bytes() == before_scope
    for category in ("Legacy", "Hardcore", "Modern"):
        assert f'category="{category}" items=1' in scoped_preview
    succeed("--archive-set-rules", scoped, rules)
    assert succeed("--archive-categories", scoped) == scoped_preview
    more = work / "More.d2s"
    more.write_bytes(character(99, (compact_rune(99),)))
    succeed("--archive-deposit", scoped, more, "1", *data)
    assert 'category="Legacy" items=2' in succeed("--archive-categories", scoped)
    with closing(sqlite3.connect(scoped)) as db:
        assert db.execute("PRAGMA user_version").fetchone() == (10,)
        source = db.execute("SELECT source FROM sorting_rule_text WHERE id = 1").fetchone()[0]
        assert source.encode("ascii") == rules.read_bytes()
        db.executescript("DROP TABLE sorting_rule_text; PRAGMA user_version=9;")
    current_scope = succeed("--archive-categories", scoped)
    rules.write_bytes(b"\xef\xbb\xbf# Preserved note\r\n\r\n" + rules.read_bytes())
    succeed("--archive-set-rules", scoped, rules)
    assert succeed("--archive-categories", scoped) == current_scope
    with closing(sqlite3.connect(scoped)) as db:
        assert db.execute("PRAGMA user_version").fetchone() == (10,)
        assert db.execute("SELECT source FROM sorting_rule_text WHERE id = 1").fetchone()[0].encode("utf-8") == rules.read_bytes()
    saved_scope = scoped.read_bytes()
    for condition in ("profile=classic", "item_version=100", "item_version=99 item_version=105"):
        rules.write_text(f"Invalid | {condition}\n", encoding="ascii")
        for operation in ("--archive-preview-rules", "--archive-set-rules"):
            assert run(operation, scoped, rules).returncode == 1
            assert scoped.read_bytes() == saved_scope


def check_large_collection_workflow(executable, root):
    collection = root / "Large collection"
    collection.mkdir()
    database = root / "Large collection.sqlite3"
    tables = root / "tables"
    rune = compact_rune(105, stack=None)
    gem = compact_gem(105, stack=None)
    file_count, pairs_per_file = 32, 160
    stash_data = gomule_stash(*([rune, gem] * pairs_per_file))
    for index in range(file_count):
        (collection / f"Stash {index + 1}.d2x").write_bytes(stash_data)

    def run(*options):
        result = subprocess.run([executable, *options], capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, (options[0], result.stderr)
        return result.stdout

    import_args = (database, collection, "warlock-sc", "--tables", tables)
    per_category = file_count * pairs_per_file
    assert f"ready_items={per_category * 2}" in run("--archive-preview-gomule", *import_args)
    assert not database.exists()
    assert f"imported_items={per_category * 2}" in run("--archive-import-gomule", *import_args)

    rules = root / "Large collection rules.txt"
    rules.write_text("Runes | type=rune\nGems | type=gem\n", encoding="ascii")
    before_rules = database.read_bytes()
    assert f'category="Runes" items={per_category}' in run(
        "--archive-preview-rules", database, rules, "--tables", tables
    )
    assert database.read_bytes() == before_rules
    run("--archive-set-rules", database, rules, "--tables", tables)
    with closing(sqlite3.connect(database)) as db:
        selected = {
            category: [str(row[0]) for row in db.execute(
                "SELECT id FROM sorted_archive WHERE category = ? ORDER BY id LIMIT 6", (category,)
            )]
            for category in ("Runes", "Gems")
        }

    hero = root / "BulkQA.d2s"
    hero_data = character(105, ())
    hero.write_bytes(hero_data)
    normal = stash_tab(0, 105, item_list())
    stacks = stash_tab(1, 105, item_list(compact_rune(105, stack=7), compact_gem(105, stack=4)))
    shared = root / "bulk recipient" / "ModernSharedStashSoftCoreV2.d2i"
    shared.parent.mkdir()
    shared_data = normal * 5 + stacks
    shared.write_bytes(shared_data)
    normal_export = shared
    for batch, operation, target, destination, selection in (
        (1, "", hero, "inventory", slice(0, 2)),
        (2, "-shared", shared, "5", slice(2, 4)),
        (3, "-shared", shared, "6", slice(4, 6)),
    ):
        if batch == 3:
            target = normal_export
        ids = ",".join(selected["Runes"][selection] + selected["Gems"][selection])
        before_preview = database.read_bytes()
        before_target = target.read_bytes()
        preview = run(f"--archive-preview-withdrawal{operation}", database, target, destination, ids, "--tables", tables)
        assert database.read_bytes() == before_preview and target.read_bytes() == before_target
        assert f"batch={batch} withdrawn=4" in run(
            f"--archive-withdraw{operation}", database, target, destination, ids, "--tables", tables
        )
        out = root / f"Large collection export {batch}"
        run("--archive-export-withdrawal", database, str(batch), out)
        exported = out / "saves" / target.name
        inspected = run("--items", exported, "--tables", tables)
        if batch == 3:
            assert preview.splitlines() == ["stack=gcv before=4 added=2 after=6",
                                            "stack=r01 before=7 added=2 after=9"], preview
            assert exported.read_bytes().startswith(before_target[:-len(stacks)])
            advanced = inspected.split("stash tab=6 ", 1)[1]
            assert "declared=2 decoded=2" in advanced, advanced
            assert any("code=r01 " in line and "stack=9 " in line for line in advanced.splitlines()), advanced
            assert any("code=gcv " in line and "stack=6 " in line for line in advanced.splitlines()), advanced
        else:
            contents = inspected
            if batch == 2:
                contents = inspected.split("stash tab=5 ", 1)[1].split("stash tab=6 ", 1)[0]
                assert exported.read_bytes().startswith(normal * 4)
                assert exported.read_bytes().endswith(stacks)
                normal_export = exported
            assert "declared=4 decoded=4" in contents, contents
            assert contents.count("code=r01") == contents.count("code=gcv") == 2, contents
        assert target.read_bytes() == before_target

    totals = run("--archive-categories", database)
    for category in selected:
        assert f'category="{category}" items={per_category - 6}' in totals, totals
    assert f"repeated_files={file_count}" in run("--archive-import-gomule", *import_args)
    assert run("--archive-categories", database) == totals
    assert hero.read_bytes() == hero_data and shared.read_bytes() == shared_data
    assert all(file.read_bytes() == stash_data for file in collection.iterdir())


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
        check_extended_items(executable, root)
        check_stash_versions_and_stacks(executable, root)
        check_equipment_transfer(executable, root)
        check_equipped_positions(executable, root)
        check_other_character_items(executable, root)
        check_archive(executable, root)
        check_shared_archive_deposit(executable, root)
        check_stacked_archive_deposit(executable, root)
        check_direct_moves(executable, root)
        check_cube_archive(executable, root)
        check_gold_bank(executable, root)
        check_character_gold_bank(executable, root)
        check_archive_backup(executable, root)
        check_archive_withdrawal(executable, root)
        check_shared_archive_withdrawal(executable, root)
        check_fragmented_stash_withdrawal(executable, root)
        check_gomule_import(executable, root)
        check_archive_sorting(executable, root)
        check_archive_properties(executable, root)
        check_legacy_archive(executable, root)
        check_large_collection_workflow(executable, root)

    print("Item inspection, transfer, and archive checks passed")


if __name__ == "__main__":
    main()
