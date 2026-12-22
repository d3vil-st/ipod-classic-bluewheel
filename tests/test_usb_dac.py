# SPDX-License-Identifier: GPL-3.0-or-later
"""USB DAC (src/features/usb_dac.c, src/ui/usb_dac*.ui).

- The media keys' HID report descriptor (usb_dac.c) is well formed: Consumer
  Control, Play/Pause, Next, Previous, one byte per report.
- The Settings row's texts are translated for all 20 language banks.
- `full` has the USB DAC on both Classic firmwares.
- The generated UI on both Classic firmwares, from the user's own osos.bin
  (skips without inputs/):
  the Settings row's place (after Bluetooth when the build has it, else after
  About) and its hover preview; the DAC screen as disk mode's Connected
  layout: no transition (layout kind 10), the grey status bar without the
  title/clock swapper, both pictures of the connected icon, the layout
  events, font seeds that cover every line, the debug line only with
  --debug, and every element an instance's bindings name present in that
  instance's View (a binding to a missing element rebooted the iPod).
"""

import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tests"))

import build  # noqa: E402
from toolkit import menus  # noqa: E402
from test_resources import _find_osos  # noqa: E402

SORC = 0x534F5243
TEXT, IMAG, PGOG = 0x74657874, 0x696D6167, 0x70676F67


def hid_report_descriptor():
    source = (ROOT / "src/features/usb_dac.c").read_text()
    body = re.search(r"hid_report_descriptor\[\] = \{(.*?)\};", source, re.S).group(1)
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    return bytes(int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]{2}", body))


class HidReport(unittest.TestCase):
    def test_consumer_control_one_byte(self):
        data = hid_report_descriptor()
        position, depth, size, count, bits = 0, 0, 0, 0, 0
        pages, usages = [], []
        while position < len(data):
            prefix = data[position]
            length = (0, 1, 2, 4)[prefix & 3]
            value = int.from_bytes(data[position + 1:position + 1 + length], "little")
            tag = prefix & 0xFC
            if tag == 0x04:
                pages.append(value)
            elif tag == 0x08:
                usages.append(value)
            elif tag == 0x74:
                size = value
            elif tag == 0x94:
                count = value
            elif tag == 0x80:          # Input
                bits += size * count
            elif tag == 0xA0:
                depth += 1
            elif tag == 0xC0:
                depth -= 1
                self.assertGreaterEqual(depth, 0)
            position += 1 + length
        self.assertEqual(position, len(data))
        self.assertEqual(depth, 0)
        self.assertEqual(pages, [0x0C])                     # Consumer
        # Control; Play/Pause, Next, Prev, Volume Up, Volume Down, Mute
        self.assertEqual(usages, [0x01, 0xCD, 0xB5, 0xB6, 0xE9, 0xEA, 0xE2])
        self.assertEqual(bits, 8)                           # the report is one byte


class Host(unittest.TestCase):
    @unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
    def test_how_a_volume_change_reaches_the_host(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "test_usb_dac_host"
            built = subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                                    f"-I{ROOT / 'src/features'}",
                                    str(ROOT / "tests/host/test_usb_dac_host.c"), "-o", str(binary)],
                                   capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout)


class Translations(unittest.TestCase):
    LOCALES = {"cs_CZ", "da_DK", "de_DE", "el_GR", "es_ES", "fi_FI", "fr_FR", "hu_HU", "it_IT",
               "ja_JP", "ko_KR", "nl_NL", "no_NO", "pl_PL", "pt_PT", "ru_RU", "sv_SE", "tr_TR",
               "zh_CN", "zh_TW"}

    def test_every_language_has_the_row(self):
        """usb_dac.l10n: "USB Mode" and "Disk" in all 20 language banks ("Audio"
        is Apple's own)."""
        tables = menus.read_l10n(build.SRC / "ui" / "usb_dac.l10n")
        self.assertEqual(set(tables), self.LOCALES)
        for locale, table in tables.items():
            self.assertEqual(set(table), {"USB Mode", "Disk"}, locale)


class Profiles(unittest.TestCase):
    def test_full_has_the_dac_on_the_classic(self):
        for fw in build.CLASSIC:
            self.assertIn("usbdac", build.full_preset(fw))
            full = build.resolve_profile("full", fw)[1]
            self.assertIn("CFW_FEATURE_USBDAC", full["defines"])
            self.assertIn("usb_dac_screen.ui", full["ui"])


def generate(fw, profile_name, debug):
    """The Menus a build of profile_name on fw generates, or None without
    the user's osos.bin."""
    import json
    osos = _find_osos(fw)
    if osos is None:
        return None
    descriptor = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
    bank = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                      descriptor["resource_bank"]["header"])
    profile = build.resolve_profile(profile_name, fw)[1]
    m = menus.Menus(bank, descriptor["resources"])
    ids = {}
    for name in [*(["cfw_info.ui"] if debug else []), *profile.get("ui", [])]:
        document = menus.parse(build.SRC / "ui" / name, {"revision": "test",
                                                         "hash": menus.BUILD_HASH},
                               debug, fw in profile.get("ble", []))
        ids.update(m.compile(document)[0])
    return m, ids


def blocks(blob):
    return menus.split_blocks(menus.Blob(blob))


class Generated(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.builds = {}
        for fw in build.CLASSIC:
            for profile in ("full", "usbdac"):
                for debug in (False, True):
                    result = generate(fw, profile, debug)
                    if result is None:
                        raise unittest.SkipTest(f"no {fw} osos.bin under inputs/")
                    cls.builds[fw, profile, debug] = result

    def settings_items(self, m):
        rows = blocks(m.current("ITEM", m.native("SettingsMenu_Items")))
        return [data.word(0x30) for _, data in rows]

    def test_settings_row_after_bluetooth_else_about(self):
        for (fw, profile, debug), (m, ids) in self.builds.items():
            with self.subTest(fw=fw, profile=profile, debug=debug):
                items = self.settings_items(m)
                about = items.index(m.native("SettingsMenu_ListItem_About"))
                dac = items.index(m.settings_rows["CFW_DAC_Enabled"])
                if profile == "full":
                    self.assertEqual(items.index(m.settings_rows["CFW_BT"]), about + 1)
                    self.assertEqual(dac, about + 2)
                else:
                    self.assertNotIn("CFW_BT", m.settings_rows)
                    self.assertEqual(dac, about + 1)

    def test_settings_row_preview(self):
        for fw in build.CLASSIC:
            with self.subTest(fw=fw):
                self.check_preview(self.builds[fw, "usbdac", False][0])

    def check_preview(self, m):
        screen = m.native("SettingsMenus_Main_Screen")
        layout = m.named["CFW_DAC_Enabled_Preview_Layout"]
        self.assertIn(layout, [data.word(0) for _, data in blocks(m.current("SLst", screen))])
        events = bytes(m.current("CEVT", screen).data)
        item = m.settings_rows["CFW_DAC_Enabled"]
        self.assertIn(f"list.pid.{item}.delayedselected".encode(), events)
        self.assertIn(f"list.pid.{item}.chosen".encode(), events)

    def test_screen(self):
        for (fw, profile, debug), (m, ids) in self.builds.items():
            with self.subTest(fw=fw, profile=profile, debug=debug):
                screens = blocks(m.current("SLst", ids["CFW_DAC_Screen"]))
                self.assertEqual(len(screens), 1)
                entry = screens[0][1]
                self.assertEqual(entry.word(0), ids["CFW_DAC_Layout"])
                self.assertEqual(entry.word(4), 10)   # no transition either way

                layout = blocks(m.current("SLyt", ids["CFW_DAC_Layout"]))
                instances = blocks(m.current("SSin", layout[0][1].word(0)))
                templates = [data.word(4) for _, data in instances]
                stock_layout = blocks(m.bank.get("SLyt", m.native("DiskMode_ScreenLayout_Connected")))
                stock_instances = blocks(m.bank.get("SSin", stock_layout[0][1].word(0)))
                self.assertEqual(templates[0], stock_instances[0][1].word(4))   # the background
                self.assertNotEqual(templates[1], m.native("NowPlaying_StatusBar_Template"))
                self.assertNotEqual(templates[2], m.native("DiskMode_View"))

                # Every element an instance's bindings name is in its View.
                for _, instance in instances:
                    template, bindings = instance.word(4), instance.word(8)
                    if ("VLyt", bindings) not in m.added and ("VLyt", bindings) not in m.bank.index:
                        continue
                    elements = {data.word(0x30) for _, data in blocks(m.current("View", template))}
                    for element, _ in blocks(m.current("VLyt", bindings)):
                        self.assertIn(element, elements, hex(template))

                # The grey bar: the stock View but for the title's swapper flag.
                stock = blocks(m.current("View", m.native("NowPlaying_StatusBar_Template")))
                ours = blocks(m.current("View", templates[1]))
                title = m.native("NowPlaying_StatusBar_Text_View")
                for (kind, a), (kind_, b) in zip(stock, ours):
                    self.assertEqual(kind, kind_)
                    if kind == TEXT and a.word(0x30) == title:
                        self.assertEqual(b.word(0x5C), a.word(0x5C) & ~0x80)
                        self.assertTrue(a.word(0x5C) & 0x80)
                    else:
                        self.assertEqual(bytes(a.data), bytes(b.data))

                view = blocks(m.current("View", templates[2]))
                pictures = [data.word(0x74) for kind, data in view if kind == IMAG]
                # The orange layer and the connector: disk mode's first two pictures.
                stock_view = blocks(m.bank.get("View", m.native("DiskMode_View")))
                self.assertEqual(pictures, [data.word(0x74) for _, data in stock_view[:2]])
                self.assertEqual([kind for kind, _ in view].count(PGOG), 1)

                lines, seeds = {}, {}
                for kind, data in view:
                    if kind != TEXT:
                        continue
                    source = blocks(m.current("SORC", data.word(0x64)))[0][1]
                    domain, value = source.word(0), source.word(4)
                    text = bytes(m.current("Str ", value).data).rstrip(b"\0").decode()
                    font = data.word(0x68)
                    (lines if domain == 0x8900 else seeds).setdefault(font, []).append(text)
                    if domain == 0x80:   # a seed sits below the screen
                        self.assertGreaterEqual(data.word(0x0C), 240)
                for font, texts in lines.items():
                    self.assertLessEqual(set("".join(texts)), set("".join(seeds.get(font, []))))
                self.assertEqual(len(lines.get(m.native("DiskModeLargeFont"), [])), 1)
                self.assertEqual("CFW_DAC_Debug_Value" in ids, debug)

                events = bytes(m.current("SEVT", ids["CFW_DAC_Layout"]).data)
                for event, handler in (("wheel", "Wheel"), ("button.select.up", "Select"),
                                       ("button.playpause.up", "PlayPause"),
                                       ("button.next.up", "Next"), ("button.prev.up", "Prev"),
                                       ("button.menu.up", "Menu")):
                    self.assertIn(event.encode(), events)
                    self.assertIn(f"CFW_DAC_{handler}".encode(), events)


if __name__ == "__main__":
    unittest.main()
