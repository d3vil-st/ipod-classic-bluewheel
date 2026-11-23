# SPDX-License-Identifier: GPL-3.0-or-later
#
# Attribution
# -----------
# This module is a Python port of the DFU-mode OSOS-export routines from
# the freemyipod project <https://github.com/freemyipod/wInd3x>
# (Copyright 2022 q3k, user890104, with help from zizzy and d42;
# GPL-2.0-or-later). It re-implements only the subset bluewheel needs so
# prepare.py can stage its inputs without an external tool.
#
# The two device-side payload blobs below (STAGE_PAYLOAD_N3G,
# EXPORT_PAYLOAD_N3G) are byte-for-byte outputs of the upstream
# project's own payload assembly for the Nano3G/Classic parameters,
# produced by linking against the upstream packages and dumping the
# result. Credit for the device-side design and the ARM payloads goes
# to the upstream authors. The iPod Classic 6G/6.5G/7G shares the
# Nano3G DFU USB IDs and relevant entry points, so the Nano3G payloads
# apply unchanged (confirmed by the upstream ClassicA/B/C mapping ->
# &epNano3G{}).

"""DFU-mode OSOS export for the iPod Classic: DFU 1.1 protocol, the
device-side payload calls bluewheel needs, firmware download, and the
IMG1 wrapping. Enough to let prepare.py stage its inputs without an
external tool."""

import base64
import contextlib
import struct
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

from . import libusb


# -- Device parameters (epNano3G) --------------------------------------
USB_VID = 0x05AC
USB_PID_DFU = 0x1223              # Nano3G / all Classic sub-models in DFU
DFU_BUF_ADDR = 0x22028220         # ep.DFUBufAddr
EXEC_ADDR    = 0x220284A8         # ep.ExecAddr
PREFIX_LEN   = EXEC_ADDR - DFU_BUF_ADDR   # 0x288

# The trigger setup packet. First four bytes also parse as the ARM
# instruction `b 0x220284a8` that transfers control to the payload.
SETUP_PACKET = bytes.fromhex("a0feffea06000000")

PRODUCT_STRING_STAGED = "haxed dfu"  # upstream-set marker; kept verbatim
MAX_PAYLOAD_LEN = 0x400

# --- device-side payload blobs (deterministic) -------------------------
# Produced by linking against the upstream project with the Nano3G
# parameters and base64-encoding the raw output bytes.
STAGE_PAYLOAD_N3G = base64.b64decode(
    "9OCf5T7/L+HwAJ/lAACQ5ewQn+UBAIDg6BCf5QAg0eUAMNHlADDA5QEQgeIBAIDiASBC4gAAUuP4"
    "//8aFQAA6gTQTeIA4I3lsECf5QAQlOU4B5HlLACQ5awQn+UAEIHgqCCf5TL/L+GQAJ/lAACQ5QEQ"
    "oOMsEIDllBCf5TQQgOUAEKDjMBCA5QDgneUE0I3iAACg4x7/L+F4AJ/leBCf5Xggn+UAMNHlADDA"
    "5QEQgeIBAIDiASBC4gAAUuP4//8aOACf5QAAkOVIEJ/lKBCA5UwAn+VAEKDjSCCf5TL/L+FE4J/l"
    "Hv8v4RQDaABhAHgAZQBkACAAZABmAHUAGAQAIPj/AyJ7AQAAkIUCIgAIAADECgAgMS4wAADYAyLo"
    "hAIiAAEAAAAAACBAqgAg1EgAIA==")
EXPORT_PAYLOAD_N3G = base64.b64decode(
    "QOCf5T7/L+EE0E3iAACg4wAAjeUwAJ/lQBCg4wEgoOMAMKDjJOCf5T7/L+EE0I3iFACf5UAQoOMU"
    "IJ/lMv8v4RDgn+Ue/y/hGAQAICCCAiIEHwAgQKoAINRIACA=")
assert len(STAGE_PAYLOAD_N3G) == 304, len(STAGE_PAYLOAD_N3G)
assert len(EXPORT_PAYLOAD_N3G) == 92, len(EXPORT_PAYLOAD_N3G)


# -- DFU protocol (USB DFU 1.1 control requests) -----------------------
DFU_DNLOAD     = 1
DFU_UPLOAD     = 2
DFU_GETSTATUS  = 3
DFU_CLRSTATUS  = 4
DFU_GETSTATE   = 5
DFU_ABORT      = 6

STATE_IDLE = 2

DEFAULT_TIMEOUT_MS = 5000
TRIGGER_TIMEOUT_MS = 50       # upstream SetControlTimeout before the call


def dfu_clear_status(dev):
    dev.control(0x21, DFU_CLRSTATUS, 0, 0, b"", timeout_ms=DEFAULT_TIMEOUT_MS)

def dfu_get_state(dev):
    data = dev.control(0xa1, DFU_GETSTATE, 0, 0, 1, timeout_ms=DEFAULT_TIMEOUT_MS)
    return data[0]

def dfu_get_status(dev):
    data = dev.control(0xa1, DFU_GETSTATUS, 0, 0, 6, timeout_ms=DEFAULT_TIMEOUT_MS)
    err = data[0]
    timeout_ms = data[1] | (data[2] << 8) | (data[3] << 16)
    state = data[4]
    return err, state, timeout_ms

def dfu_send_chunk(dev, data, blockno, timeout_ms=DEFAULT_TIMEOUT_MS):
    dev.control(0x21, DFU_DNLOAD, blockno, 0, bytes(data), timeout_ms=timeout_ms)

def dfu_recv_chunk(dev, length, blockno, timeout_ms=DEFAULT_TIMEOUT_MS):
    return dev.control(0xa1, DFU_UPLOAD, blockno, 0, length, timeout_ms=timeout_ms)

def dfu_clean(dev):
    dfu_clear_status(dev)
    state = dfu_get_state(dev)
    if state != STATE_IDLE:
        raise RuntimeError(f"unexpected DFU state {state}, wanted idle")


# -- USB string descriptor (used to detect the staged DFU mode) --------
def get_string_descriptor(dev, index):
    data = dev.control(0x80, 6, 0x0300 | (index & 0xff), 0x0409, 255,
                       timeout_ms=DEFAULT_TIMEOUT_MS)
    if len(data) < 2 or data[1] != 0x03:
        return ""
    return data[2:data[0]].decode("utf-16-le", errors="replace")


# -- Device-side payload call (upstream payload-handoff port) ---------
def _run_payload(dev, payload, data):
    """Upload `data + Z-pad + payload` to the DFU buffer and hand control
    to it. Returns the 0x40-byte result the payload wrote back via the
    handler footer. Faithful port of the upstream flow for Nano3G (no
    trampoline); the payload is expected to end with HandlerFooter so the
    final control-in transfer returns its output buffer."""
    data = data or b""
    if len(data) > PREFIX_LEN:
        raise ValueError(f"payload data {len(data)} > prefix {PREFIX_LEN}")
    buf = bytes(data) + b"Z" * (PREFIX_LEN - len(data)) + bytes(payload)
    if len(buf) > MAX_PAYLOAD_LEN:
        raise ValueError(f"payload {len(buf)} > {MAX_PAYLOAD_LEN}")

    dfu_send_chunk(dev, buf, 0)
    dfu_clean(dev)

    # "First upload" — read & discard. Some devices need this to advance
    # their state machine before the hand-off.
    try:
        dfu_recv_chunk(dev, 0x40, 0)
    except libusb.UsbError:
        pass

    # Hand control to the uploaded payload. The 8-byte SETUP_PACKET's
    # first 4 bytes also parse as `b 0x220284a8`, branching to the
    # payload; the response is the payload's HandlerFooter output
    # (0x40 bytes).
    bm = SETUP_PACKET[0]
    br = SETUP_PACKET[1]
    w_value = SETUP_PACKET[2] | (SETUP_PACKET[3] << 8)
    w_index = SETUP_PACKET[4] | (SETUP_PACKET[5] << 8)
    return dev.control(bm, br, w_value, w_index, 0x40,
                       timeout_ms=TRIGGER_TIMEOUT_MS)


# -- Staged-DFU hand-off (upstream stage-payload port) ----------------
def stage_dfu(dev, force=False):
    """Put the device in the staged DFU mode where the OSOS export
    payload can run (string descriptor #2 becomes 'haxed dfu'; the
    marker string is upstream-defined). Idempotent: a no-op when the
    device is already staged."""
    if not force and get_string_descriptor(dev, 2) == PRODUCT_STRING_STAGED:
        return
    dfu_clean(dev)
    _run_payload(dev, STAGE_PAYLOAD_N3G, b"")
    # Verify by re-reading the product string.
    for _ in range(5):
        if get_string_descriptor(dev, 2) == PRODUCT_STRING_STAGED:
            return
        time.sleep(0.05)
    raise RuntimeError("staged DFU hand-off: string descriptor did not change")


# -- IMG1 body export (upstream export-payload port) -------------------
IMG1_MAGIC = b"8702"
IMG1_HEADER_SIZE = 0x800


def _export_block(dev, ct_block_0x40):
    """One 0x40-byte block through the export payload. Retries a few
    times, like upstream — the first attempt after a reset occasionally
    times out. Upstream does a dfu.Clean before each call; we mirror
    that so the DFU state machine is at Idle for the SendChunk."""
    last = None
    for _ in range(10):
        try:
            dfu_clean(dev)
            return _run_payload(dev, EXPORT_PAYLOAD_N3G, ct_block_0x40)
        except (libusb.UsbError, RuntimeError) as exc:
            last = exc
            time.sleep(0.1)
    raise RuntimeError(f"export: out of retries ({last})")


def export_body(dev, ciphertext, progress=None):
    """Export `ciphertext` block-by-block. Returns the plaintext body.

    The on-device primitive processes 0x40 bytes at a time with a zero
    IV; upstream reconstructs chaining by feeding the previous block's
    last 0x10 bytes of ciphertext as the first 0x10 bytes of the next
    0x40-byte input and discarding those 0x10 bytes of output. The very
    first block is 0x30 bytes of body from offset 0, no prefix. Net:
    0x30 bytes of output per call."""
    out = bytearray()
    total = len(ciphertext)
    ix = 0
    while ix < total:
        ixe = min(ix + 0x30, total)
        block = ciphertext[ix:ixe]
        if len(block) < 0x30:
            block = block + b"\x00" * (0x30 - len(block))
        if ix == 0:
            data = block + b"\x00" * 0x10
        else:
            data = bytes(ciphertext[ix - 0x10:ix]) + block
        res = _export_block(dev, data)
        if ix == 0:
            out.extend(res[0x00:0x30])
        else:
            out.extend(res[0x10:0x40])
        ix += 0x30
        if progress is not None and (ix // 0x30) % 128 == 0:
            progress(min(ix, total) / total)
    if progress is not None:
        progress(1.0)
    # Return the full 0x30-aligned buffer (upstream does the same): the
    # last 0..0x30-1 trailing bytes are the output for zero-padded
    # tail, carried into the unsigned IMG1 to match upstream bytes.
    return bytes(out)


def _wrap_plain_img1(entrypoint, body):
    """Build an unsigned ("FormatSigned", plaintext) IMG1 wrapper for a
    Nano3G/Classic device: magic '8702', version '1.0', format 2, no
    signature/cert footer, body padded to 16 B and placed at offset
    0x800. Mirrors upstream image.MakeUnsigned for Nano3G."""
    if len(body) % 16:
        body = body + b"\x00" * (16 - (len(body) % 16))
    header = struct.pack("<4s3sBIIII",
                         b"8702",          # Magic
                         b"1.0",           # Version
                         2,                # Format = FormatSigned (plaintext)
                         entrypoint,
                         len(body),        # BodyLength
                         len(body),        # DataLength (sig+cert both 0)
                         len(body))        # FooterCertOffset
    header += struct.pack("<I", 0)         # FooterCertLength = 0
    # Fixed trailer fields: Salt[32] + Unknown1[2] + SecurityEpoch[2] +
    # HeaderSignature[16] = 52 bytes of zeroes (upstream doesn't set
    # these for an unsigned Nano3G image; MakeUnsigned leaves them zero
    # via binary.Write of the zero-valued IMG1Header struct fields).
    header += b"\x00" * 52
    if len(header) != 80:
        raise AssertionError(f"IMG1 header size {len(header)} != 80")
    # Pad to 0x800 (Nano3G/Classic convention).
    header = header + b"\x00" * (IMG1_HEADER_SIZE - len(header))
    return header + body


def export_osos(dev, img1, progress=None):
    """Export the plaintext OSOS from an IMG1 and wrap it as an unsigned
    IMG1 (byte-identical to the upstream tool's output for
    Nano3G/Classic)."""
    if not img1.startswith(IMG1_MAGIC):
        raise ValueError("not an IMG1 (missing '8702' magic)")
    header = img1[:IMG1_HEADER_SIZE]
    body = img1[IMG1_HEADER_SIZE:]
    entrypoint, body_length = struct.unpack_from("<II", header, 8)
    if body_length == 0 or body_length > len(body):
        raise ValueError(f"IMG1 body_length {body_length:#x} out of range")
    plaintext = export_body(dev, body[:body_length], progress=progress)
    return _wrap_plain_img1(entrypoint, plaintext)


# -- Firmware download (upstream `cache/phobos` port, subset) ----------
# URLs come from Apple's public CDN, as catalogued by the upstream
# phobos cache. Only the Classic-side ones bluewheel needs; add more if
# used.
CLASSIC_IPSW_URLS = {
    "2.0.4": "https://secure-appldnld.apple.com/iPod/SBML/osx/bundles/"
             "061-7299.20091217.Bghyt/iPod_35.2.0.4.ipsw",
    "2.0.5": "https://secure-appldnld.apple.com/iPod/SBML/osx/bundles/"
             "041-8552.20121203.Bile3/iPod_38.2.0.5.ipsw",
}


def download_ipsw(fw, dest):
    """Fetch the Classic IPSW for `fw` to `dest` (resuming if partial).
    Returns the dest path. Raises if the IPSW isn't catalogued here."""
    url = CLASSIC_IPSW_URLS.get(fw)
    if url is None:
        raise ValueError(f"no IPSW URL catalogued for Classic {fw}")
    dest = Path(dest)
    if dest.exists() and dest.stat().st_size > 0:
        return dest
    tmp = dest.with_suffix(dest.suffix + ".part")
    sys.stderr.write(f"download: {url}\n")
    sys.stderr.flush()
    with urllib.request.urlopen(url, timeout=60) as resp, open(tmp, "wb") as f:
        total = int(resp.headers.get("Content-Length") or 0)
        read = 0
        while True:
            chunk = resp.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
            read += len(chunk)
            if total:
                pct = read * 100 / total
                sys.stderr.write(f"\r  {read/1e6:.1f} / {total/1e6:.1f} MB ({pct:.1f}%)")
                sys.stderr.flush()
        sys.stderr.write("\n")
    tmp.rename(dest)
    return dest


# -- IPSW -> MSE unpack ------------------------------------------------
def extract_mse_from_ipsw(ipsw_path, dest, mse_name):
    """Pull the named Firmware-* MSE out of the IPSW zip into `dest`."""
    with zipfile.ZipFile(ipsw_path) as z:
        names = z.namelist()
        # IPSWs often prefix the MSE with 'Firmware/' or similar — match
        # either the exact name or any path-suffix equal to it.
        match = next((n for n in names
                      if n == mse_name or n.endswith("/" + mse_name)), None)
        if match is None:
            raise ValueError(f"{mse_name} not in {ipsw_path.name}; "
                             f"entries: {names}")
        data = z.read(match)
    Path(dest).write_bytes(data)
    return Path(dest)


# -- MSE component extraction (the subset of toolkit/bundle.py we need) --
def _mse_entries(mse):
    """Parse the !ATA directory at 0x5000 and return [(name, off, len)]."""
    DIRECTORY, ENTRY, SLOTS = 0x5000, 0x28, 16
    entries = []
    for i in range(SLOTS):
        raw = mse[DIRECTORY + i * ENTRY : DIRECTORY + (i + 1) * ENTRY]
        if raw[:4] == b"\x00\x00\x00\x00":
            return entries
        if raw[:4] != b"!ATA":
            raise ValueError(f"unexpected MSE directory entry {raw[:4]!r}")
        name = raw[4:8][::-1].decode("ascii", "replace")
        start, length = struct.unpack_from("<II", raw, 0xc)
        entries.append((name, start, length))
    raise ValueError("MSE directory has no terminator")


def extract_from_mse(mse_bytes, name, with_trailer=True):
    """Return the named component (osos/aupd/rsrc/hash) out of an MSE.

    By default returns `length + 0x1000` bytes (matching the upstream
    convention — the 0x1000 trailer that follows each component is part
    of the stored slice). Pass with_trailer=False for just the
    directory-reported length."""
    for cname, start, length in _mse_entries(mse_bytes):
        if cname == name:
            take = length + (0x1000 if with_trailer else 0)
            if start + take > len(mse_bytes):
                raise ValueError(f"MSE truncated at {name!r}")
            return mse_bytes[start : start + take]
    raise ValueError(f"MSE has no {name!r} component")


# -- One-call connect + stage context manager -------------------------
@contextlib.contextmanager
def open_dfu_session():
    """Open the iPod in DFU mode, staged, ready for the export payload.
    Closes on exit."""
    ctx = libusb.Context()
    try:
        dev = ctx.open(USB_VID, USB_PID_DFU)
        if dev is None:
            raise RuntimeError(f"no iPod in DFU mode ({USB_VID:04x}:"
                               f"{USB_PID_DFU:04x}); hold Menu+Select")
        try:
            dev.claim(0)
            stage_dfu(dev)
            yield dev
        finally:
            dev.close()
    finally:
        ctx.close()
