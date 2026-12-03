# SPDX-License-Identifier: GPL-3.0-or-later
"""flash.py: the clock bytes, --sync-clock and where it runs in the flash."""

import contextlib
import io
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import flash  # noqa: E402


def local(year, month, day, hour, minute, second, yday, gmtoff, isdst):
    return time.struct_time((year, month, day, hour, minute, second, 0, yday, isdst,
                             "TZ", gmtoff))


OLD = bytes.fromhex("07ea012e04020b1700000000")    # 2026-10-30 02:11:23 UTC+1


class FakeStorage:
    """Answers the clock commands like OSOS: a write sets the clock, a read returns it."""

    def __init__(self, ignore_writes=False, refuse=False):
        self.clock = OLD
        self.ignore_writes = ignore_writes
        self.refuse = refuse
        self.calls = []

    def device_information(self):
        self.calls.append("info")
        return {"BuildID": "0x09008000", "SerialNumber": "TEST", "UpdaterFamilyID": 35}

    def read_clock(self):
        self.calls.append("read_clock")
        return self.clock

    def write_clock(self, payload):
        self.calls.append("write_clock")
        if self.refuse:
            raise flash.CommandFailed("CDB 0x3b: CSW status 1")
        if not self.ignore_writes:
            self.clock = payload

    def update_firmware(self, bundle):
        self.calls.append("update_firmware")

    def command(self, cdb, timeout_ms=0):
        self.calls.append("sync_cache" if cdb[0] == 0x35 else f"cdb {cdb[0]:#x}")

    def finalize_and_reset(self):
        self.calls.append("finalize_and_reset")


class ClockBytesTest(unittest.TestCase):
    def test_matches_ipod_time_sync(self):
        # Rockbox utils/time-sync README (from libgpod): 2010-01-21 12:48:43, UTC+1.
        t = local(2010, 1, 21, 12, 48, 43, yday=21, gmtoff=3600, isdst=0)
        self.assertEqual(flash.clock_payload(t), bytes.fromhex("07da0014040c302b00000000"))

    def test_dst_and_negative_offset(self):
        summer = local(2026, 7, 1, 12, 0, 0, yday=182, gmtoff=7200, isdst=1)
        self.assertEqual(flash.clock_payload(summer), bytes.fromhex("07ea00b5080c000001000000"))
        new_york = local(2026, 11, 3, 16, 52, 47, yday=307, gmtoff=-5 * 3600, isdst=0)
        self.assertEqual(flash.clock_payload(new_york)[4], 0xec)        # -20 quarter hours

    def test_decode(self):
        self.assertEqual(flash.format_clock(OLD), "2026-10-30 02:11:23 UTC+1:00")
        self.assertIn("unreadable", flash.format_clock(bytes(12)))

    def test_cdbs(self):
        self.assertEqual(flash.CLOCK_WRITE.hex(" "), "3b 01 00 0c 00 00 00 00 0c 00")
        self.assertEqual(flash.CLOCK_READ.hex(" "), "3c 01 00 0c 00 00 00 00 0c 00")


class SyncClockTest(unittest.TestCase):
    def run_sync(self, storage):
        with mock.patch.object(flash.time, "sleep"), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            return flash.sync_clock(storage), out.getvalue()

    def test_set_and_read_back(self):
        storage = FakeStorage()
        ok, out = self.run_sync(storage)
        self.assertTrue(ok)
        self.assertEqual(storage.calls, ["read_clock", "write_clock", "read_clock"])
        self.assertIn("iPod had 2026-10-30 02:11:23", out)

    def test_readback_mismatch(self):
        ok, out = self.run_sync(FakeStorage(ignore_writes=True))
        self.assertFalse(ok)
        self.assertIn("WARNING", out)


class MainTest(unittest.TestCase):
    def run_main(self, storage, *argv):
        with tempfile.NamedTemporaryFile(suffix=".mse") as bundle:
            bundle.write(b"bundle")
            bundle.flush()
            argv = ["flash.py", "--path", bundle.name, *argv]
            with mock.patch.object(sys, "argv", argv), \
                    mock.patch.object(flash.libusb, "Context"), \
                    mock.patch.object(flash, "wait_for_disk_mode"), \
                    mock.patch.object(flash, "MassStorage", lambda device: storage), \
                    mock.patch.object(flash.time, "sleep"), \
                    contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(flash.main(), 0)
        return out.getvalue()

    def test_without_sync_clock(self):
        storage = FakeStorage()
        self.run_main(storage)
        self.assertEqual(storage.calls, ["info", "update_firmware", "sync_cache",
                                         "finalize_and_reset"])

    def test_sync_clock_before_the_bundle(self):
        storage = FakeStorage()
        self.run_main(storage, "--sync-clock")
        self.assertEqual(storage.calls, ["info", "read_clock", "write_clock", "read_clock",
                                         "update_firmware", "sync_cache", "finalize_and_reset"])

    def test_refused_clock_still_flashes(self):
        storage = FakeStorage(refuse=True)
        out = self.run_main(storage, "--sync-clock")
        self.assertIn("clock: not set", out)
        self.assertEqual(storage.calls[-3:],
                         ["update_firmware", "sync_cache", "finalize_and_reset"])



class BluewheelKey(unittest.TestCase):
    """sysinfo's Bluewheel key as flash.py reads it."""

    def test_release_and_development(self):
        self.assertEqual(flash.bluewheel_key("v0.2.0+272"), ("clicker+sysinfo", "v0.2.0"))
        self.assertEqual(flash.bluewheel_key("v0.1.2+318+dev-1b4e264"),
                         ("albumyear+ble+clicker+clock24+formats+sysinfo", "v0.1.2+dev-1b4e264"))
        self.assertEqual(flash.bluewheel_key("v0.1.2+272+dev-1b4e264-dirty"),
                         ("clicker+sysinfo", "v0.1.2+dev-1b4e264-dirty"))
        # A bit features.json doesn't list: a newer build's.
        self.assertEqual(flash.bluewheel_key(f"v0.2.0+{0x100 | 1 << 30}"),
                         ("sysinfo+bit30", "v0.2.0"))

    def test_malformed(self):
        self.assertEqual(flash.bluewheel_key("v0.2.0"), ("unknown", "v0.2.0"))
        for bad in ("", "0.2.0+272", "v0.2+272", "v0.2.0+x", "v0.2.0+272+rc1",
                    "v0.2.0+272+dev-1b4e264+x", "v0.2.0-dev+1b4e264"):
            self.assertEqual(flash.bluewheel_key(bad), ("unknown", "unknown"), bad)


if __name__ == "__main__":
    unittest.main()
