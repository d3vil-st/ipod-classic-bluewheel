#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage the build inputs for one firmware in inputs/<fw>/.

    python3 prepare.py --fw 2.0.4
    python3 prepare.py --fw 1.1.2 --mse path/to/Firmware-24.9.1.2

1. The stock MSE: copied from --mse, or (2.0.4, 2.0.5) downloaded from Apple's
   CDN natively (toolkit/osos_export.py). For 1.1.2, take
   Firmware-24.9.1.2 out of the iPod_24.1.1.2 IPSW (it is a zip).
2. toolkit.osos_export.extract_from_mse() pulls out the OSOS component.
3. toolkit.osos_export.export_osos() uses the iPod itself (in DFU mode)
   to produce the plaintext OSOS; this is the only step that needs the
   device. No external tool is required — bluewheel carries the ported
   DFU flow itself (see toolkit/osos_export.py attribution).

Each step is skipped when its output already matches the hashes pinned
in firmware/<fw>/firmware.json. The export step needs raw USB access to
the iPod in DFU mode (VID 05ac, PID 1223); without a udev rule it runs
under sudo (--no-sudo to skip that).
"""

import argparse
import hashlib
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

from toolkit import osos_export

ROOT = Path(__file__).resolve().parent


def matches(path, pin):
    path = Path(path)
    if not path.is_file() or path.stat().st_size != pin["bytes"]:
        return False
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest() == pin["sha256"]


def require(path, pin, what):
    if not matches(path, pin):
        sys.exit(f"error: {what} at {path} is not the pinned file "
                 f"({pin['bytes']} B, sha256 {pin['sha256']})")


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--fw", choices=("2.0.4", "2.0.5", "1.1.2"), required=True)
    parser.add_argument("--mse", type=Path, help="stock MSE you already have")
    parser.add_argument("--no-sudo", action="store_true",
                        help="don't re-exec under sudo for the DFU step")
    parser.add_argument("--yes", action="store_true",
                        help="don't wait for Enter before the export step")
    args = parser.parse_args()

    descriptor = json.loads((ROOT / "firmware" / args.fw / "firmware.json").read_text())
    out = ROOT / "inputs" / args.fw
    out.mkdir(parents=True, exist_ok=True)
    mse_path = out / descriptor["mse"]["name"]
    osos_path = out / "osos.bin"

    # ---- 1. Stock MSE ---------------------------------------------------
    if not matches(mse_path, descriptor["mse"]):
        if args.mse:
            require(args.mse, descriptor["mse"], "--mse")
            shutil.copyfile(args.mse, mse_path)
        elif descriptor.get("input", {}).get("download"):
            print(f"==> downloading the {args.fw} stock IPSW")
            with tempfile.TemporaryDirectory(dir=out) as work:
                ipsw = Path(work) / f"iPod_{args.fw}.ipsw"
                osos_export.download_ipsw(args.fw, ipsw)
                print(f"==> extracting {descriptor['mse']['name']} from IPSW")
                extracted = Path(work) / descriptor["mse"]["name"]
                osos_export.extract_mse_from_ipsw(ipsw, extracted, descriptor["mse"]["name"])
                require(extracted, descriptor["mse"], "extracted MSE")
                os.replace(extracted, mse_path)
        else:
            sys.exit(f"error: pass --mse with {descriptor['mse']['name']} from the {args.fw} IPSW")

    # ---- 2. OSOS component out of the MSE ------------------------------
    if not matches(osos_path, descriptor["osos"]):
        print("==> reading the OSOS component from MSE")
        mse = mse_path.read_bytes()
        stored = osos_export.extract_from_mse(mse, "osos")  # with 0x1000 trailer
        # Sanity: the extracted slice of a trusted MSE must match the pin
        # byte-for-byte before we spend minutes on the on-device step.
        pin_stored = descriptor["osos_encrypted"]
        stored_digest = hashlib.sha256(stored).hexdigest()
        if len(stored) != pin_stored["bytes"] or stored_digest != pin_stored["sha256"]:
            sys.exit(f"error: stored osos {len(stored)} B sha {stored_digest} "
                     f"!= pinned {pin_stored['bytes']} B sha {pin_stored['sha256']}")

        # ---- 3. Plaintext OSOS via the iPod in DFU mode ---------------
        if not args.yes and sys.stdin.isatty():
            input("==> Put the iPod in DFU mode (hold Menu+Select through the reboot\n"
                  "    until the screen stays black) and press Enter... ")

        if not args.no_sudo and os.geteuid() != 0:
            # Re-exec under sudo so libusb can open the DFU device without
            # a udev rule. Hand control back; we re-enter at the top.
            print("==> re-exec under sudo for DFU access")
            os.execvp("sudo", ["sudo", "-E", sys.executable, *sys.argv])

        with tempfile.TemporaryDirectory(dir=out) as work:
            dec = Path(work) / "osos.plain"
            with osos_export.open_dfu_session() as dev:
                print("==> exporting osos from the device (this takes a few minutes)")
                sys.stdout.flush()
                plain = osos_export.export_osos(dev, stored)
            dec.write_bytes(plain)
            if not args.no_sudo and os.geteuid() == 0:
                # We came in via sudo: hand the result back to the invoking user.
                sudo_uid = int(os.environ.get("SUDO_UID", os.getuid()))
                sudo_gid = int(os.environ.get("SUDO_GID", os.getgid()))
                os.chown(dec, sudo_uid, sudo_gid)
            require(dec, descriptor["osos"], "exported osos")
            os.replace(dec, osos_path)
            if not args.no_sudo and os.geteuid() == 0:
                sudo_uid = int(os.environ.get("SUDO_UID", os.getuid()))
                sudo_gid = int(os.environ.get("SUDO_GID", os.getgid()))
                os.chown(osos_path, sudo_uid, sudo_gid)

    print(f"inputs ready in {out}:\n  {mse_path.name}\n  osos.bin")
    print(f"next: python3 build.py bt --fw {args.fw}")


if __name__ == "__main__":
    main()
