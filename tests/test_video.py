# SPDX-License-Identifier: GPL-3.0-or-later
"""The iPod Video (1.3) firmware partition: toolkit/pp502x.py and
flash.py's video_plan, on a small synthetic partition laid out like the
iPod's (images one 2 KiB sector past devOffset, a data sector at each
devOffset). No Apple bytes, no device."""

import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import flash  # noqa: E402
import tempfile  # noqa: E402

from toolkit import pp502x, pp_menus, pp_statusbar  # noqa: E402

SECTOR = 0x800
OSOS_DEV, RSRC_DEV, HIBE_DEV = 0x4800, 0x7000, 0x8000  # osos may grow to 0x2800 bytes


def entry(name, dev, length, data, vers=0xb012):
    return struct.pack("<4s4s8I", b"!ATA", name[::-1], 0, dev, length, 0x10000000, 0,
                       pp502x.checksum(data), vers, 0xffffffff)


def partition(osos, vers=0xb012):
    data = bytearray(0x10000)
    data[0x100:0x104] = b"]ih["
    struct.pack_into("<I", data, 0x104, 0x4000)
    struct.pack_into("<H", data, 0x10a, 3)
    rsrc = bytes(range(256)) * 8
    data[SECTOR + OSOS_DEV : SECTOR + OSOS_DEV + len(osos)] = osos
    data[SECTOR + RSRC_DEV : SECTOR + RSRC_DEV + len(rsrc)] = rsrc
    data[RSRC_DEV : RSRC_DEV + SECTOR] = b"\x5a" * SECTOR  # the sector at rsrc's devOffset
    data[0x4200:0x4278] = (entry(b"osos", OSOS_DEV, len(osos), osos, vers)
                           + entry(b"rsrc", RSRC_DEV, len(rsrc), rsrc)
                           + entry(b"hibe", HIBE_DEV, SECTOR, b"", 0))
    return bytes(data)


STOCK_OSOS = bytes((i * 7) & 0xff for i in range(0x2000))
PATCHED_OSOS = STOCK_OSOS[:0x100] + b"\xee" * 4 + STOCK_OSOS[0x104:] + b"\x11" * SECTOR


class Video(unittest.TestCase):
    def test_partition_reads_images(self):
        part = pp502x.Partition(partition(STOCK_OSOS))
        self.assertEqual(part.base, SECTOR)
        self.assertEqual(part.image("osos"), STOCK_OSOS)
        self.assertEqual(part.osos_room(), RSRC_DEV - OSOS_DEV)

    def test_refuses_other_ipods_and_long_images(self):
        with self.assertRaises(SystemExit):
            pp502x.Partition(partition(STOCK_OSOS, vers=0x1a00))
        with self.assertRaises(SystemExit):  # longer than the room up to hibe
            flash.video_plan(partition(STOCK_OSOS), STOCK_OSOS + bytes(0x2000))

    def test_long_osos_moves_rsrc_past_hibe(self):
        stock = partition(STOCK_OSOS)
        part, sectors = flash.video_plan(stock, PATCHED_OSOS + bytes(0x800))
        moved = pp502x.Partition(part.data)
        self.assertEqual(moved.entry("rsrc")["offset"], HIBE_DEV + SECTOR)
        self.assertEqual(moved.image("rsrc"), pp502x.Partition(stock).image("rsrc"))
        self.assertEqual(part.data[HIBE_DEV:HIBE_DEV + 2 * SECTOR],
                         stock[HIBE_DEV:HIBE_DEV + 2 * SECTOR])
        restored, _ = flash.video_plan(bytes(part.data), STOCK_OSOS, pp502x.Partition(stock))
        self.assertEqual(bytes(restored.data), stock)

    def test_flash_writes_only_directory_and_osos(self):
        stock = partition(STOCK_OSOS)
        part, sectors = flash.video_plan(stock, PATCHED_OSOS)
        self.assertEqual(sectors, [0x4000, 0x5000, 0x7000])
        self.assertEqual(pp502x.Partition(part.data).image("osos"), PATCHED_OSOS)
        self.assertEqual(part.data[SECTOR + RSRC_DEV:], stock[SECTOR + RSRC_DEV:])

    def test_restore_brings_back_osos_and_the_covered_sector(self):
        stock = partition(STOCK_OSOS)
        flashed = bytearray(flash.video_plan(stock, PATCHED_OSOS)[0].data)
        backup = pp502x.Partition(stock)
        part, _ = flash.video_plan(bytes(flashed), backup.image("osos"), backup)
        self.assertEqual(bytes(part.data), stock)

    def test_restore_keeps_a_dropped_hibe_entry_dropped(self):
        stock = partition(STOCK_OSOS)
        flashed = bytearray(flash.video_plan(stock, PATCHED_OSOS)[0].data)
        flashed[0x4250:0x4278] = bytes(36) + b"\xff" * 4  # what the boot code leaves
        backup = pp502x.Partition(stock)
        part, _ = flash.video_plan(bytes(flashed), backup.image("osos"), backup)
        self.assertEqual(part.data[0x4250:0x4278], flashed[0x4250:0x4278])
        self.assertEqual(part.data[:0x4250], stock[:0x4250])
        self.assertEqual(part.data[0x4278:], stock[0x4278:])


if __name__ == "__main__":
    unittest.main()


class StatusBarIcons(unittest.TestCase):
    """toolkit/pp_statusbar.py: the Classic's sprites as 1.3 status-bar BMaps."""

    def test_header_and_white_key(self):
        # 3 x 1: clear, opaque white, half-transparent red
        rgba = bytes([0, 0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 128])
        data = pp_statusbar.bmap(3, 1, rgba)
        fmt, zero, stride, depth, pad, height, width, size = struct.unpack_from("<4H8s3I", data)
        self.assertEqual((fmt, zero, stride, depth, pad, height, width, size),
                         (0x0565, 0, 8, 16, bytes(8), 1, 3, 8))
        self.assertEqual(len(data), 28 + 8)
        clear, white, red = struct.unpack_from("<3H", data, 28)
        self.assertEqual(clear, 0xFFFF)  # left out by the bar
        self.assertEqual(white, pp_statusbar.NEAR_WHITE)  # shown
        self.assertEqual(red >> 11, 31)  # red over white
        self.assertLess(red & 0x7FF, 0x7FF)


class PageTranslations(unittest.TestCase):
    """toolkit/pp_menus.py: bluetooth.l10n as the engine's locales, keyed by
    1.3's Language setting (its row's key)."""

    def test_locales_from_l10n(self):
        ui = Path(__file__).resolve().parents[1] / "src/ui/bluetooth.ui"
        sections = [line for line in ui.with_suffix(".l10n").read_text(encoding="utf-8").splitlines()
                    if line.startswith("[")]
        with tempfile.TemporaryDirectory() as out:
            _, pages = pp_menus.generate(ui, Path(out), {})
            source = pages.read_text()
        self.assertIn(f'{{{pp_menus.LOCALE_KEYS["de_DE"]:#010x}, l10n_', source)
        self.assertIn('"Ger\\303\\244te"', source)       # Devices = Geräte, escaped
        count = source.split("const struct cfw_ui cfw_ui = {")[1].splitlines()[1]
        self.assertTrue(count.strip().endswith(f"{len(sections)},"), count)

    def test_stock_texts_are_apples(self):
        """STOCK_TEXTS names 1.3 'Str ' IDs whose English is that text (the
        firmware's pinned osos, when it is under inputs/)."""
        import hashlib
        import json
        root = Path(__file__).resolve().parents[1]
        pin = json.loads((root / "firmware/1.3/firmware.json").read_text())
        osos = next((p.read_bytes() for p in sorted((root / "inputs").glob("*/*"))
                     if p.is_file() and p.stat().st_size == pin["osos"]["bytes"]
                     and hashlib.sha256(p.read_bytes()).hexdigest() == pin["osos"]["sha256"]),
                    None)
        if osos is None:
            self.skipTest("the 1.3 osos is not under inputs/")
        table, data = pp502x.resources(osos, pin["resource_block"])
        for text, sid in pp_menus.STOCK_TEXTS.items():
            _, _, offset, size = struct.unpack_from("<hHII", osos, table[("Str ", sid)])
            self.assertEqual(osos[data + offset:data + offset + size].split(b"\0")[0],
                             text.encode(), text)

    def test_locale_keys_are_the_language_records(self):
        """LOCALE_KEYS are 1.3's language records (key, then the locale name
        with or without a hyphen), when the pinned osos is under inputs/."""
        import hashlib
        import json
        root = Path(__file__).resolve().parents[1]
        pin = json.loads((root / "firmware/1.3/firmware.json").read_text())
        osos = next((p.read_bytes() for p in sorted((root / "inputs").glob("*/*"))
                     if p.is_file() and p.stat().st_size == pin["osos"]["bytes"]
                     and hashlib.sha256(p.read_bytes()).hexdigest() == pin["osos"]["sha256"]),
                    None)
        if osos is None:
            self.skipTest("the 1.3 osos is not under inputs/")
        records, at = {}, pp_menus.LANGUAGE_RECORDS
        while True:
            key, _, name, _ = struct.unpack_from("<hHII", osos, at)
            if not key:
                break
            records[osos[name:name + 8].split(b"\0")[0].decode().replace("-", "")] = key & 0xFFFF
            at += 12
        for locale, key in pp_menus.LOCALE_KEYS.items():
            self.assertEqual(records[locale.replace("_", "")], key, locale)

    def test_locale_keys_are_distinct(self):
        self.assertEqual(len(set(pp_menus.LOCALE_KEYS.values())), len(pp_menus.LOCALE_KEYS))

    def test_device_rows_open_the_device_page(self):
        """As on the Classic: device rows are actions (a press connects), and
        Devices has the hold (CFW_BT_Hold), which may open the Device page
        (hold-opens; screens.c cfw_ui_open_hold): Forget only, Menu goes back."""
        ui = Path(__file__).resolve().parents[1] / "src/ui/bluetooth.ui"
        with tempfile.TemporaryDirectory() as out:
            _, pages = pp_menus.generate(ui, Path(out), {})
            source = pages.read_text()
        tables = source.split("static const struct cfw_ui_page pages[] = {")[1].split("};")[0]
        lines = tables.strip().splitlines()
        device = next(i for i, line in enumerate(lines)
                      if line.rstrip().endswith("/* CFW_BT_Device */"))
        devices = next(line for line in lines if line.rstrip().endswith("/* CFW_BT_Devices */"))
        self.assertIn(f'"CFW_BT_Hold", {device}}}', devices)
        self.assertIn('0, "CFW_BT_DevBack"', lines[device])
        rows = source.split("static const struct cfw_ui_row rows[] = {")[1].split("};")[0]
        for n in range(1, 7):
            line = next(l for l in rows.splitlines() if l.rstrip().endswith(f"/* CFW_BT_Device{n} */"))
            self.assertIn("CFW_ROW_ACTION", line)
        self.assertIn("CFW_BT_DevForget", rows)
        self.assertNotIn("CFW_BT_DevCancel", rows)
        self.assertNotIn("CFW_BT_DevConnect", rows)

