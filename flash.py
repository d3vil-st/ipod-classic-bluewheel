#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Flash a bundle built by build.py onto the iPod, over USB through libusb.

    python3 flash.py bt                            # autodetects --fw
    python3 flash.py bt --fw 1.1.2                 # explicit, verified against device
    python3 flash.py bt --fw 2.0.4 --with lba48
    python3 flash.py core --fw 1.1.2 --high
    python3 flash.py --path build/1.1.2/bt/firmware-bt.mse
    python3 flash.py bt --sync-clock               # also set the iPod's clock first

What it does: it picks `build/<fw>/<profile>/firmware-<profile>.mse`, prints
its sha256 (so you can match it against a known build), waits for the iPod in
USB disk mode, and writes the bundle using Apple's 0xC6 vendor SCSI commands
(update start, 32 KiB chunks, update end, finalize) over USB mass storage,
then an eject that reboots the iPod. No external tools: libusb via
toolkit/libusb.py.

There is no DFU step: freeboot's ONB must already be on the iPod — install
it once from a DFU-mode iPod with `scripts/build_inplace.sh && mks5lboot
--dfusend dist/install.dfu` in the freeboot repo.

Connect the iPod with OSOS running: its own USB disk mode is what this talks
to. (Not the button-combo Disk Mode: on 1.1.2 that NOR image has the 28-bit
ATA driver, unsafe with disks above 128 GiB.) Linux's usb-storage driver is
detached for the duration, so unmount the iPod first. Without root, you need a
udev rule giving you access to 05ac:1261.

--sync-clock sets the iPod's clock to this computer's local time before the
bundle is written: SCSI WRITE BUFFER with 12 bytes, the same command libgpod's
ipod-time-sync sends. Not tested across a
flash yet. In disk mode OSOS keeps the new time in RAM and saves it to its
Preferences file only later, so the reboot after the flash may bring back the
old time.

The iPod Video (--fw 1.3) is a plain block device:

    sudo python3 flash.py core --debug --fw 1.3     # build/1.3/core+debug/osos.bin
    sudo python3 flash.py --fw 1.3 --restore build/1.3/backup/<serial>-first.bin

It finds the one Apple iPod on USB (or --disk /dev/sdX), its firmware
partition (Apple_MDFW in the partition map), saves the whole partition to
build/1.3/backup/ (<serial>-first.bin once, <serial>-last.bin every time),
puts the new osos image where the old one is with its length and checksum
(toolkit/pp502x.py), and for a build with CFW_EXTRA.BIN the rsrc.bin next to
it in place of rsrc's contents, writes only the changed 2 KiB sectors, all
inside the directory sector, the osos image and rsrc, and reads them back.
Nothing on the
iPod may be mounted. --restore puts a backup's osos back the same way, with
the backup's bytes in the sector a longer osos covered.
Disk mode is in the boot ROM, so a firmware that does not start is undone
from there (Menu+Select to reset, then Select+Play).
"""

import argparse
import datetime
import fcntl
import hashlib
import json
import os
import re
import struct
import sys
import time
from pathlib import Path

from toolkit import libusb, pp502x

ROOT = Path(__file__).resolve().parent

APPLE = 0x05ac
DISK_PID = 0x1261                   # every iPod Classic sub-model
# The iPod in another mode of Settings > USB Mode (src/features/usb_mode.c): no disk.
USB_MODE_PIDS = {0x1361: "Audio", 0x1362: "Screen Sharing"}
DFU_PIDS = {0x1223: "DFU", 0x1241: "WTF", 0x1245: "WTF", 0x1247: "WTF", 0x1250: "WTF"}

# UpdaterFamilyID -> firmware the hardware ships with (and that we build for).
# A Classic can't boot the "other" firmware, so this is also the safety check
# that stops --fw <wrong> from writing a bundle the iPod can't run.
FAMILY_FIRMWARE = {
    24: "1.1.2",  # Classic 6G
    33: "2.0.1",  # ClassicA, 120 GB (2008): Apple's 2.0.0/2.0.1 (iPod_33.2.0.1.ipsw), not built
    35: "2.0.4",  # ClassicB, 160 GB Late 2009 (ClassicC reports 35 too, running 2.0.5: see below)
    38: "2.0.5",  # ClassicC (2012): the family Apple's iPod_38.2.0.5.ipsw names
}
# The firmwares bluewheel builds for the Classic; any other is refused.
BUILT_FIRMWARE = ("1.1.2", "2.0.4", "2.0.5")

UPDATE_FIRMWARE = 0
UPDATE_START, UPDATE_CHUNK, UPDATE_END, UPDATE_FINALIZE = 0x90, 0x91, 0x92, 0x31
SECTOR = 4096
CHUNK = 8 * SECTOR                  # same chunk size the upstream tool uses

# WRITE / READ BUFFER, mode 1, buffer ID 0, offset 0x0c0000, 12 bytes: OSOS's
# clock. The same CDB as ipod-time-sync.
CLOCK_WRITE = bytes([0x3b, 0x01, 0x00, 0x0c, 0, 0, 0, 0, 0x0c, 0])
CLOCK_READ = bytes([0x3c, 0x01, 0x00, 0x0c, 0, 0, 0, 0, 0x0c, 0])
CLOCK_BYTES = 12
# For 1 s after a set, OSOS answers reads with the value it was given instead
# of its clock, so the readback waits longer than that.
CLOCK_READBACK_DELAY = 1.5
CLOCK_TOLERANCE = 2                 # seconds the readback may differ from this computer


class CommandFailed(Exception):
    pass


def bluewheel_fields(info):
    """`info` with sysinfo's keys decoded: Bluewheel as BluewheelProfile,
    BluewheelVersion and its BluewheelMask; the sysinfo plugin's
    BluewheelInstalled (a decimal bitmask) as BluewheelInstalledMask."""
    value = info.pop("Bluewheel", None)
    if value is not None:
        info["BluewheelProfile"], info["BluewheelVersion"] = bluewheel_key(value)
        fields = value.split("+")
        if info["BluewheelProfile"] != "unknown" and len(fields) > 1:
            info["BluewheelMask"] = int(fields[1])
    installed = info.pop("BluewheelInstalled", None)
    if installed is not None and re.fullmatch(r"\d{1,10}", installed):
        info["BluewheelInstalledMask"] = int(installed)
    failed = info.pop("BluewheelFailed", None)
    if failed is not None:
        info["BluewheelFailures"] = failures(failed)
    return info


PHASES = {"load": "while it was read", "init": "as it started", "hooks": "as it was put in place",
          "ready": "once all were loaded"}


def failures(value):
    """sysinfo's BluewheelFailed key (src/features/sysinfo.c) as sentences."""
    out = []
    for entry in value.split(","):
        found = re.fullmatch(r"(\d{1,2})(d?):(?:(load|init|hooks|ready)|refused-(\d{1,3}))", entry)
        if not found:
            out.append("the last start failed, no plugin to name" if entry == "unknown" else entry)
            continue
        bit, sidecar, phase, status = found.groups()
        name = profile_name(1 << int(bit)).removeprefix("core+") + ("'s debug file" if sidecar else "")
        out.append(f"the last start failed in {name}, {PHASES[phase]}" if phase
                   else f"{name} was not loaded (reason {status})")
    return out


def profile_name(mask):
    """The bitmask in sysinfo's Bluewheel key, the build's name (build.py
    PROFILE_BITS), as the name: the features in alphabetical order, then the
    variants and flags in bit order, by the bits firmware/features.json lists.
    A bit it doesn't list (a newer build) shows as bit<n>."""
    manifest = json.loads((ROOT / "firmware" / "features.json").read_text())
    features = {f["bit"]: f["name"] for f in manifest["features"]}
    others = {spec["bit"]: name for part in ("variants", "flags")
              for name, spec in manifest.get(part, {}).items()}
    bits = [bit for bit in range(mask.bit_length()) if mask >> bit & 1]
    names = sorted(features[b] for b in bits if b in features) or ["core"]
    return "+".join(names + [others.get(b, f"bit{b}") for b in bits if b not in features])


def bluewheel_key(value):
    """sysinfo's Bluewheel key, "v0.2.0+318" or "v0.1.2+318+dev-1b4e264"
    (src/features/sysinfo.c), as (the build's name, its version: "v0.2.0",
    "v0.1.2+dev-1b4e264"); ("unknown", "unknown") when malformed, the name
    "unknown" without the mask."""
    fields = value.split("+")
    if not (len(fields) <= 3 and re.fullmatch(r"v\d+\.\d+\.\d+", fields[0])
            and (len(fields) < 2 or re.fullmatch(r"\d{1,10}", fields[1]))
            and (len(fields) < 3 or re.fullmatch(r"dev-[0-9a-f]+(-dirty)?", fields[2]))):
        return "unknown", "unknown"
    name = profile_name(int(fields[1])) if len(fields) > 1 else "unknown"
    return name, "+".join([fields[0], *fields[2:]])


def plugins_report(info):
    """What an iPod with plugins holds (--identify), from sysinfo's keys: the
    plugins with a file on it (BluewheelInstalled, as Bluewheel's bitmask) and
    which of them are not loaded: kept in plugins/, or refused by the loader.
    None when the iPod reports no BluewheelInstalled (no sysinfo plugin)."""
    installed = info.get("BluewheelInstalledMask")
    if installed is None:
        return None
    idle = installed & ~info.get("BluewheelMask", 0)
    return (f"plugins on the iPod: {profile_name(installed) if installed else 'none'}"
            + (f" (not loaded: {profile_name(idle)})" if idle else "")
            + "".join(f"\n{line}" for line in info.get("BluewheelFailures", ())))


class MassStorage:
    """USB mass storage bulk-only transport, just enough for the iPod's updater."""

    def __init__(self, device):
        self.device = device
        device.claim(0)
        self.ep_in, self.ep_out = device.bulk_endpoints(0)
        self.tag = 0

    def command(self, cdb, data_out=None, data_in=0, timeout_ms=10_000):
        """Send one CDB; returns the bytes read for data_in, else b""."""
        self.tag += 1
        length = len(data_out) if data_out is not None else data_in
        flags = 0x80 if data_in else 0
        cbw = struct.pack("<4sIIBBB16s", b"USBC", self.tag, length, flags, 0, len(cdb), bytes(cdb))
        self.device.bulk_out(self.ep_out, cbw, timeout_ms)

        received = b""
        try:
            if data_out is not None:
                sent = self.device.bulk_out(self.ep_out, data_out, timeout_ms)
                if sent != len(data_out):
                    raise CommandFailed(f"wrote {sent} of {len(data_out)} bytes")
            elif data_in:
                received = self.device.bulk_in(self.ep_in, data_in, timeout_ms)
        except libusb.UsbError as error:
            # A stalled data phase still ends with a CSW once the halt is cleared.
            if error.code != libusb.LIBUSB_ERROR_PIPE:
                raise
            self.device.clear_halt(self.ep_out if data_out is not None else self.ep_in)

        try:
            csw = self.device.bulk_in(self.ep_in, 13, timeout_ms)
        except libusb.UsbError as error:
            if error.code != libusb.LIBUSB_ERROR_PIPE:
                raise
            self.device.clear_halt(self.ep_in)
            csw = self.device.bulk_in(self.ep_in, 13, timeout_ms)
        if len(csw) != 13:
            raise CommandFailed(f"CSW is {len(csw)} bytes")
        signature, tag, residue, status = struct.unpack("<4sIIB", csw)
        if signature != b"USBS":
            raise CommandFailed("CSW signature invalid")
        if tag != self.tag:
            raise CommandFailed(f"CSW tag {tag} != CBW tag {self.tag}")
        if status:
            raise CommandFailed(f"CDB {cdb[0]:#04x}: CSW status {status}")
        if data_in and residue:
            received = received[:data_in - residue]
        return received

    def inquiry_vpd(self, page, allocation=0xfc):
        data = self.command(bytes([0x12, 1, page, allocation >> 8, allocation & 0xff, 0]),
                            data_in=allocation)
        if len(data) < 4 or data[0] != 0 or data[1] != page:
            raise CommandFailed(f"VPD page {page:#04x}: invalid response")
        return data[4:4 + int.from_bytes(data[2:4], "big")]

    def device_information(self):
        """The fields flash.py needs out of the long XML plist the iPod
        splits across VPD pages 0xc2+. plistlib has choked on duplicate keys in
        some iPods' plists, so match them directly instead."""
        self.inquiry_vpd(0xc0)
        plist = b""
        for page in range(0xc2, 0x100):
            chunk = self.inquiry_vpd(page)
            plist += chunk
            if len(chunk) != 0xfc - 4:
                break
        info = {}
        # Bluewheel: a build with the sysinfo feature names itself.
        for key in ("BuildID", "VisibleBuildID", "SerialNumber", "UpdaterFamilyID", "Bluewheel",
                    "BluewheelInstalled"):
            match = re.search((rf"<key>{key}</key>\s*<[^>]*>([^<]+)<").encode(), plist)
            if match:
                info[key] = match.group(1).decode()
        if "UpdaterFamilyID" in info:
            try:
                info["UpdaterFamilyID"] = int(info["UpdaterFamilyID"])
            except ValueError:
                pass
        return bluewheel_fields(info)

    def ipod(self, subcommand, fields=b"", data_out=None, timeout_ms=0):
        """Apple's 0xC6 updater command. Timeout 0 waits as long as the upstream tool does."""
        size = 10 if subcommand == UPDATE_CHUNK else 16
        cdb = bytes([0xc6, subcommand]) + fields
        return self.command(cdb.ljust(size, b"\0"), data_out=data_out, timeout_ms=timeout_ms)

    def update_firmware(self, bundle):
        padded = bundle.ljust(-(-len(bundle) // SECTOR) * SECTOR, b"\0")
        self.ipod(UPDATE_START, struct.pack(">BI", UPDATE_FIRMWARE, len(bundle)))
        last = -1
        for offset in range(0, len(padded), CHUNK):
            percent = offset * 100 // len(padded)
            if percent != last:
                print(f"\r{percent}%...", end="", flush=True)
                last = percent
            chunk = padded[offset:offset + CHUNK]
            try:
                self.ipod(UPDATE_CHUNK, struct.pack(">H", len(chunk) // SECTOR), data_out=chunk)
            except (CommandFailed, libusb.UsbError) as error:
                raise CommandFailed(f"chunk at {offset:#x}: {error}") from error
        print("\r100%    ")
        self.ipod(UPDATE_END)

    def finalize_and_reset(self):
        self.ipod(UPDATE_FINALIZE)
        self.command(bytes([0x1e, 0, 0, 0, 0, 0]))     # allow medium removal
        self.command(bytes([0x1b, 0, 0, 0, 2, 0]))     # eject: the iPod reboots

    def read_clock(self):
        return self.command(CLOCK_READ, data_in=CLOCK_BYTES)

    def write_clock(self, payload):
        self.command(CLOCK_WRITE, data_out=payload)


def clock_payload(t):
    """OSOS's 12 clock bytes for a local time.struct_time: year and 0-based day
    of the year (big-endian), UTC offset in 15-minute units with DST included,
    hour, minute, second, DST flag, 3 zero bytes."""
    return struct.pack(">HHbBBBB3x", t.tm_year, t.tm_yday - 1, t.tm_gmtoff // 900,
                       t.tm_hour, t.tm_min, t.tm_sec, 1 if t.tm_isdst > 0 else 0)


def clock_datetime(payload):
    """The local date and time in a clock payload, as a naive datetime."""
    year, yday, _, hour, minute, second = struct.unpack(">HHbBBB", payload[:8])
    return datetime.datetime(year, 1, 1) + datetime.timedelta(
        days=yday, hours=hour, minutes=minute, seconds=second)


def format_clock(payload):
    try:
        when = clock_datetime(payload)
    except (struct.error, ValueError, OverflowError):
        return f"unreadable ({payload.hex(' ')})"
    minutes = struct.unpack(">b", payload[4:5])[0] * 15
    sign = "+" if minutes >= 0 else "-"
    zone = f"UTC{sign}{abs(minutes) // 60}:{abs(minutes) % 60:02d}"
    return f"{when:%Y-%m-%d %H:%M:%S} {zone}" + (" DST" if payload[8] else "")


def sync_clock(storage):
    """Set the iPod's clock to this computer's local time, then read it back.
    Returns whether the readback is within CLOCK_TOLERANCE of this computer."""
    before = storage.read_clock()
    time.sleep(1 - time.time() % 1)     # on a whole second, so the seconds byte is exact
    payload = clock_payload(time.localtime())
    storage.write_clock(payload)
    time.sleep(CLOCK_READBACK_DELAY)
    after = storage.read_clock()
    host = datetime.datetime.now()
    print(f"clock: iPod had {format_clock(before)}; set {format_clock(payload)}")
    try:
        drift = abs((clock_datetime(after) - host).total_seconds())
    except (struct.error, ValueError, OverflowError):
        drift = None
    if drift is None or drift > CLOCK_TOLERANCE:
        print(f"clock: WARNING: the iPod reads {format_clock(after)}, this computer "
              f"{host:%Y-%m-%d %H:%M:%S}")
        return False
    print(f"clock: the iPod reads {format_clock(after)}. Check it after the reboot: "
          "OSOS may restore the old time")
    return True


# After it enumerates in disk mode the iPod needs a moment before it takes
# the updater commands; commands sent too early fail and appear to reset it.
# So nothing is sent until it has been on the bus this long. 20 s was the
# first estimate; wheelhouse flashed fine after 5 s (2026-11-09).
SETTLE_SECONDS = 5


def enumerated_seconds_ago(device):
    """Time since the kernel created the device's /dev/bus/usb node (it does
    that when the device enumerates); None if the node can't be read."""
    bus, address = device.location()
    try:
        created = os.stat(f"/dev/bus/usb/{bus:03d}/{address:03d}").st_ctime
    except OSError:
        return None
    return time.time() - created


def wait_for_disk_mode(context, timeout):
    deadline = time.monotonic() + timeout
    warned = False
    while True:
        device = context.open(APPLE, DISK_PID)
        if device:
            age = enumerated_seconds_ago(device)
            if age is None or age >= SETTLE_SECONDS:
                return device
            device.close()
            wait = SETTLE_SECONDS - age
            print(f"iPod on USB for {age:.0f}s; waiting {wait:.0f}s more before writing")
            time.sleep(wait)
            continue  # look again: it may have re-enumerated meanwhile
        if not warned:
            for pid, mode in DFU_PIDS.items():
                other = context.open(APPLE, pid)
                if other:
                    other.close()
                    print(f"the iPod is in {mode} mode; this needs it booted into OSOS "
                          "and connected over USB")
                    warned = True
                    break
            for pid, mode in USB_MODE_PIDS.items():
                other = context.open(APPLE, pid)
                if other:
                    other.close()
                    print(f"the iPod is in {mode}, no disk: set its Settings > USB Mode to Disk "
                          "and plug it in again")
                    warned = True
                    break
        if time.monotonic() > deadline:
            raise SystemExit(f"no iPod in USB disk mode ({APPLE:04x}:{DISK_PID:04x}) after "
                             f"{timeout:g}s (check the cable, or udev permissions)")
        time.sleep(1)


def resolve_bundle(args):
    """Explicit --path wins; otherwise the bundle build.py would have written."""
    if args.path:
        bundle = Path(args.path).expanduser().resolve()
        if not bundle.is_file():
            raise SystemExit(f"bundle not found: {bundle}")
        return bundle
    if not args.profile:
        raise SystemExit("pass <profile> [--fw <fw>], or --path <mse>")
    if not args.fw:
        raise SystemExit("could not resolve bundle without a firmware")
    name = "+".join([args.profile, *args.addons, *(["high"] if args.high else []),
                     *(["debug"] if args.debug or args.bt_log else []),
                     *(["btlog"] if args.bt_log else []), *(["demo"] if args.demo else [])])
    bundle = ROOT / "build" / args.fw / name / f"firmware-{name}.mse"
    if not bundle.is_file():
        # Rebuilding here would hide a stale bundle; name the build command instead.
        rebuild = ["python3", "build.py", args.profile, "--fw", args.fw]
        for addon in args.addons:
            rebuild += ["--with", addon]
        if args.high:
            rebuild += ["--high"]
        if args.debug:
            rebuild += ["--debug"]
        if args.bt_log:
            rebuild += ["--bt-log"]
        if args.demo:
            rebuild += ["--demo"]
        raise SystemExit(f"bundle not built: {bundle}\n"
                         f"run: {' '.join(rebuild)}")
    return bundle


# --- iPod Video (1.3): the firmware partition as a block device ----------------

BLKFLSBUF = 0x1261  # drop the block device's page cache, so a read-back hits the disk


def video_disk(disk):
    """The iPod's whole-disk node and serial: --disk, or the one Apple iPod on USB."""
    found = {}
    for link in Path("/dev/disk/by-id").glob("usb-Apple_iPod_*"):
        match = re.fullmatch(r"usb-Apple_iPod_(\w+)-0:0", link.name)
        if match:
            found[Path(os.path.realpath(link))] = match.group(1)
    if disk:
        node = Path(os.path.realpath(disk))
        if node not in found:
            raise SystemExit(f"{disk} is not an Apple iPod on USB")
        return node, found[node]
    if len(found) != 1:
        raise SystemExit(f"{len(found)} Apple iPods on USB; pass --disk /dev/sdX")
    return next(iter(found.items()))


def firmware_partition(disk):
    """The Apple_MDFW partition: (node, size), from the Apple Partition Map,
    checked against what the kernel made of the same map."""
    with open(disk, "rb") as f:
        ddm = f.read(512)
        if ddm[:2] != b"ER":
            raise SystemExit(f"{disk}: no Apple Partition Map")
        block = struct.unpack_from(">H", ddm, 2)[0]
        start = count = None
        for index in range(1, 64):
            f.seek(index * block)
            entry = f.read(512)
            if entry[:2] != b"PM":
                break
            if entry[48:80].split(b"\0")[0] == b"Apple_MDFW":
                start, count = (value * block for value in struct.unpack_from(">II", entry, 8))
                break
    if start is None:
        raise SystemExit(f"{disk}: no Apple_MDFW (firmware) partition")
    sysfs = Path("/sys/class/block") / disk.name
    for child in sorted(sysfs.glob(disk.name + "*")):
        if int((child / "start").read_text()) * 512 == start:
            if int((child / "size").read_text()) * 512 != count:
                raise SystemExit(f"{child.name}: size differs from the partition map")
            return Path("/dev") / child.name, count
    raise SystemExit(f"{disk}: the kernel has no partition at {start:#x}")


def mounted(disk):
    with open("/proc/mounts") as mounts:
        return [line.split()[0] for line in mounts
                if os.path.realpath(line.split()[0]).startswith(str(disk))]


def video_plan(current, osos, backup=None, rsrc=None):
    """The firmware partition `current` with `osos` in place of its osos (and
    `rsrc`, the same length, in place of rsrc's contents), and the 2 KiB
    sectors that differ, all inside the directory sector, the osos image and
    rsrc. With `backup` (a pp502x.Partition), `osos` is its osos, and rsrc and
    the bytes past the osos go back to what the backup has."""
    partition = pp502x.Partition(current)
    directory = partition.directory - partition.directory % pp502x.IMAGE_STEP
    allowed = [(directory, directory + pp502x.IMAGE_STEP)]
    if backup:
        if (backup.base, backup.entry("osos")["offset"], len(backup.data)) != \
                (partition.base, partition.entry("osos")["offset"], len(current)):
            raise SystemExit("the backup is of a differently laid out firmware partition")
        moved = partition.entry("rsrc")["offset"]
        if moved != backup.entry("rsrc")["offset"]:
            # The copy at the moved place goes back to the backup's bytes too.
            start = partition.base + moved
            end = start + partition.entry("rsrc")["length"]
            partition.data[start:end] = backup.data[start:end]
            allowed.append((start, end))
        allowed.append(partition.restore_image("rsrc", backup))
    else:
        moved = partition.make_room(len(osos))
        if moved:
            allowed.append(moved)
        if rsrc is not None:
            allowed.append(partition.replace_image("rsrc", rsrc))
    span = partition.osos_span(len(osos))
    allowed.append(span)
    partition.replace_osos(osos)
    if backup:
        # A longer osos covered the sector at the next image's devOffset,
        # which holds data in stock (not read at boot), or rsrc's old place;
        # put the backup's bytes back. Of the directory only the osos and
        # rsrc entries are restored: the boot code may have dropped the hibe
        # entry since, and it must not come back (iPodFirm
        # re/hibernation-restore.md).
        tail = span[0] + len(osos)
        partition.data[tail : span[1]] = backup.data[tail : span[1]]
    sectors = [offset for offset in range(0, len(current), pp502x.IMAGE_STEP)
               if current[offset : offset + pp502x.IMAGE_STEP] !=
               partition.data[offset : offset + pp502x.IMAGE_STEP]]
    stray = [s for s in sectors if not any(a <= s < b for a, b in allowed)]
    if stray:
        raise SystemExit(f"refuse: changes outside the directory and osos at {stray[0]:#x}")
    return partition, sectors


def flash_video(args):
    descriptor = json.loads((ROOT / "firmware/1.3/firmware.json").read_text())
    backup = None
    if args.restore:
        source = Path(args.restore).expanduser().resolve()
        backup = pp502x.Partition(source.read_bytes())
        osos = backup.image("osos")
    else:
        source = (Path(args.path).expanduser().resolve() if args.path else
                  ROOT / "build/1.3" / (args.profile + ("+debug" if args.debug else "")
                                        + ("+demo" if args.demo else "")) / "osos.bin")
        if not source.is_file():
            raise SystemExit(f"not built: {source}\nrun: python3 build.py {args.profile} --fw 1.3"
                             + (" --debug" if args.debug else "") + (" --demo" if args.demo else ""))
        osos = source.read_bytes()
    # A build with CFW_EXTRA.BIN has its rsrc next to the osos (build.py).
    rsrc_path = source.with_name("rsrc.bin")
    rsrc = rsrc_path.read_bytes() if not backup and rsrc_path.is_file() else None
    if rsrc is not None:
        print(f"rsrc: {rsrc_path} ({len(rsrc):#x} bytes, with CFW_EXTRA.BIN)")
    print(f"osos: {source} ({len(osos):#x} bytes)\n"
          f"sha256: {hashlib.sha256(osos).hexdigest()}"
          + ("  (stock)" if hashlib.sha256(osos).hexdigest() == descriptor["osos"]["sha256"] else ""))

    disk, serial = video_disk(args.disk)
    node, size = firmware_partition(disk)
    print(f"iPod {serial}: {disk}, firmware partition {node} ({size // 0x100000} MiB)")
    if mounted(disk):
        raise SystemExit(f"unmount first: {', '.join(mounted(disk))}")
    fd = os.open(node, os.O_RDWR)
    try:
        current = os.pread(fd, size, 0)
        if len(current) != size:
            raise SystemExit("short read of the firmware partition")
        old = pp502x.Partition(current).image("osos")
        print(f"current osos: {len(old):#x} bytes, sha256 {hashlib.sha256(old).hexdigest()}"
              + ("  (stock)" if hashlib.sha256(old).hexdigest() == descriptor["osos"]["sha256"]
                 else ""))
        partition, sectors = video_plan(current, osos, backup, rsrc)
        if not sectors:
            print("the iPod already has this osos; nothing to write")
            return 0
        print(f"{len(sectors)} sectors to write, {sectors[0]:#x}..{sectors[-1] + pp502x.IMAGE_STEP:#x}")
        if args.dry_run:
            return 0

        backups = ROOT / "build/1.3/backup"
        backups.mkdir(parents=True, exist_ok=True)
        first = backups / f"{serial}-first.bin"
        if not first.exists():
            first.write_bytes(current)
        (backups / f"{serial}-last.bin").write_bytes(current)
        print(f"backup: {backups / (serial + '-last.bin')} (and {first.name}, kept from the "
              "first flash)")

        for offset in sectors:
            os.pwrite(fd, partition.data[offset : offset + pp502x.IMAGE_STEP], offset)
        os.fsync(fd)
        fcntl.ioctl(fd, BLKFLSBUF)
        for offset in sectors:
            if os.pread(fd, pp502x.IMAGE_STEP, offset) != \
                    partition.data[offset : offset + pp502x.IMAGE_STEP]:
                raise SystemExit(f"read-back differs at {offset:#x}: restore with --restore "
                                 f"{first}")
        print("written and read back. Eject the iPod; if it does not restart by itself, hold "
              "Menu+Select. If it does not start, reset, hold Select+Play for disk mode and run "
              f"--restore {first}")
        return 0
    finally:
        os.close(fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("profile", nargs="?",
                        help="full, ble, bt, formats, core, albumyear, clicker, resampler, lba "
                             "(see build.py)")
    parser.add_argument("--fw", choices=("2.0.4", "2.0.5", "1.1.2", "1.3"),
                        help="firmware the bundle was built for (default: autodetect from "
                             "the iPod's UpdaterFamilyID over USB; 1.3 is never autodetected)")
    parser.add_argument("--with", dest="addons", action="append", default=[],
                        help="--with lba48 for 1.1.2 (matches build.py)")
    parser.add_argument("--high", action="store_true",
                        help="high-section build (matches build.py --high)")
    parser.add_argument("--debug", action="store_true",
                        help="the --debug build (CFW Info, Bluetooth > Debug and Log)")
    parser.add_argument("--bt-log", action="store_true",
                        help="the --bt-log build (Bluetooth Log saved to CFWBTnn.TXT, "
                             "implies --debug)")
    parser.add_argument("--demo", action="store_true",
                        help="the --demo build (a pretend Bluetooth module)")
    parser.add_argument("--path", help="skip the profile+fw lookup; flash this .mse")
    parser.add_argument("--timeout", type=float, default=60,
                        help="seconds to wait for the iPod over USB (default 60)")
    parser.add_argument("--identify", action="store_true",
                        help="only say what the connected iPod runs: its firmware, and with the "
                             "sysinfo feature the build, its loaded plugins and the plugins "
                             "kept on it; nothing is written")
    parser.add_argument("--dry-run", action="store_true",
                        help="resolve and hash the bundle, don't touch USB")
    parser.add_argument("--sync-clock", action="store_true",
                        help="before flashing, set the iPod's clock to this computer's local "
                             "time (may not survive the reboot after the flash; see above)")
    parser.add_argument("--disk", help="1.3: the iPod's whole-disk node, if more than one iPod")
    parser.add_argument("--restore", metavar="BACKUP",
                        help="1.3: put the osos of this firmware-partition backup back")
    args = parser.parse_args()

    if args.fw == "1.3":
        if not (args.profile or args.path or args.restore):
            raise SystemExit("pass <profile>, --path <osos.bin> or --restore <backup>")
        return flash_video(args)
    if args.disk or args.restore:
        raise SystemExit("--disk and --restore are for --fw 1.3")

    # Resolve the bundle up-front when we can, so --dry-run doesn't need USB.
    bundle_path = (resolve_bundle(args) if (args.path or args.fw) and not args.identify
                   else None)
    if bundle_path:
        print(f"bundle: {bundle_path}")
        print(f"sha256: {hashlib.sha256(bundle_path.read_bytes()).hexdigest()}  "
              f"({bundle_path.stat().st_size:,} bytes)")
    if args.dry_run:
        if not bundle_path:
            raise SystemExit("--dry-run needs --fw or --path (no USB without those)")
        return 0

    context = libusb.Context()
    device = None
    try:
        print("waiting for the iPod (OSOS running, connected over USB)")
        device = wait_for_disk_mode(context, args.timeout)
        storage = MassStorage(device)
        info = storage.device_information()
        family = info.get("UpdaterFamilyID")
        detected = FAMILY_FIRMWARE.get(family) if isinstance(family, int) else None
        if family == 35 and info.get("VisibleBuildID") == "2.0.5":
            detected = "2.0.5"  # ClassicC: the family alone doesn't tell it from ClassicB
        print(f"device: serial {info.get('SerialNumber')}, build {info.get('BuildID')}, "
              f"family {family} -> {detected or 'unknown'}"
              + (f", running bluewheel {info['BluewheelProfile']} {info['BluewheelVersion']}"
                 if "BluewheelProfile" in info else ""))
        if args.identify:
            report = plugins_report(info)
            if report:
                print(report)
            return 0
        if detected and detected not in BUILT_FIRMWARE and args.fw != "1.3":
            raise SystemExit(f"refuse: this iPod runs firmware {detected} (UpdaterFamilyID {family}), "
                             f"which bluewheel doesn't build for ({', '.join(BUILT_FIRMWARE)} only)")
        if args.fw and detected and args.fw != detected:
            raise SystemExit(f"refuse: --fw {args.fw} but this is a {detected} iPod "
                             f"(UpdaterFamilyID {family}). A {args.fw} image won't boot "
                             f"on this hardware. Omit --fw to autodetect.")
        if not args.fw:
            if not detected:
                raise SystemExit(f"could not detect firmware (UpdaterFamilyID {family!r}); "
                                 "pass --fw explicitly")
            args.fw = detected
        if not bundle_path:
            bundle_path = resolve_bundle(args)
            print(f"bundle: {bundle_path}")
            print(f"sha256: {hashlib.sha256(bundle_path.read_bytes()).hexdigest()}  "
                  f"({bundle_path.stat().st_size:,} bytes)")
        bundle = bundle_path.read_bytes()

        if args.sync_clock:
            try:
                sync_clock(storage)
            except CommandFailed as error:
                print(f"clock: not set ({error}); flashing anyway")

        print(f"writing {len(bundle):,} bytes...")
        storage.update_firmware(bundle)
        # SYNCHRONIZE CACHE before the reset (Scsi_SynchronizeCache10: the disk
        # object's flush, vt+0x68, CDB ignored). Without it, flashes after the
        # HFS+ conversion reported success but didn't take (2026-11-04).
        storage.command(bytes([0x35] + [0] * 9), timeout_ms=60_000)
        print("flushed (SYNCHRONIZE CACHE)")
        time.sleep(2)
        print("bundle written; resetting the iPod")
        try:
            storage.finalize_and_reset()
        except (CommandFailed, libusb.UsbError) as error:
            raise SystemExit(f"bundle written, but finalize/reset failed: {error}\n"
                             "reboot the iPod by hand (Menu+Select)")
        print("done; the iPod should now boot the new bundle")
        return 0
    except (CommandFailed, libusb.UsbError) as error:
        raise SystemExit(f"flash failed: {error}")
    finally:
        if device:
            device.close()
        context.close()


if __name__ == "__main__":
    sys.exit(main())
