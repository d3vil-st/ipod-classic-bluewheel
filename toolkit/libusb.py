# SPDX-License-Identifier: GPL-3.0-or-later
"""The few libusb-1.0 calls flash.py needs, through ctypes (no pyusb).

Only synchronous transfers on an opened device. The kernel's usb-storage
driver is detached automatically when an interface is claimed (Disk Mode)."""

import ctypes
import ctypes.util
import time

_lib = None


class UsbError(Exception):
    def __init__(self, call, code):
        name = _lib.libusb_error_name(code).decode() if _lib else str(code)
        super().__init__(f"{call}: {name}")
        self.code = code


LIBUSB_ERROR_TIMEOUT = -7
LIBUSB_ERROR_NO_DEVICE = -4
LIBUSB_ERROR_PIPE = -9


def _load():
    global _lib
    if _lib is not None:
        return _lib
    path = ctypes.util.find_library("usb-1.0")
    if not path:
        raise SystemExit("libusb-1.0 not found (install the libusb1 package)")
    lib = ctypes.CDLL(path)
    p, i, u8, u16, u32 = ctypes.c_void_p, ctypes.c_int, ctypes.c_uint8, ctypes.c_uint16, ctypes.c_uint
    signatures = {
        "libusb_init": (i, [ctypes.POINTER(p)]),
        "libusb_exit": (None, [p]),
        "libusb_open_device_with_vid_pid": (p, [p, u16, u16]),
        "libusb_close": (None, [p]),
        "libusb_set_auto_detach_kernel_driver": (i, [p, i]),
        "libusb_claim_interface": (i, [p, i]),
        "libusb_release_interface": (i, [p, i]),
        "libusb_control_transfer": (i, [p, u8, u8, u16, u16, p, u16, u32]),
        "libusb_bulk_transfer": (i, [p, ctypes.c_ubyte, p, i, ctypes.POINTER(i), u32]),
        "libusb_clear_halt": (i, [p, ctypes.c_ubyte]),
        "libusb_error_name": (ctypes.c_char_p, [i]),
        "libusb_get_device": (p, [p]),
        "libusb_get_bus_number": (u8, [p]),
        "libusb_get_device_address": (u8, [p]),
    }
    for name, (restype, argtypes) in signatures.items():
        function = getattr(lib, name)
        function.restype, function.argtypes = restype, argtypes
    _lib = lib
    return lib


class Context:
    def __init__(self):
        self.lib = _load()
        self.ctx = ctypes.c_void_p()
        if self.lib.libusb_init(ctypes.byref(self.ctx)):
            raise SystemExit("libusb_init failed")

    def open(self, vid, pid):
        """The first device with these IDs, or None."""
        handle = self.lib.libusb_open_device_with_vid_pid(self.ctx, vid, pid)
        return Device(self.lib, handle) if handle else None

    def close(self):
        self.lib.libusb_exit(self.ctx)


class Device:
    def __init__(self, lib, handle):
        self.lib, self.handle, self.claimed = lib, handle, []

    def location(self):
        """(bus number, device address): the device's /dev/bus/usb/BBB/DDD."""
        device = self.lib.libusb_get_device(self.handle)
        return self.lib.libusb_get_bus_number(device), self.lib.libusb_get_device_address(device)

    def claim(self, interface):
        self.lib.libusb_set_auto_detach_kernel_driver(self.handle, 1)
        code = self.lib.libusb_claim_interface(self.handle, interface)
        if code:
            raise UsbError("claim_interface", code)
        self.claimed.append(interface)

    def control(self, request_type, request, value, index, data_or_length, timeout_ms=5000):
        """OUT: pass bytes, returns the count sent. IN: pass a length, returns bytes.
        A standard read is asked again when it is refused: OSOS refuses about
        1 in 25 that come right after another request, and none 10 ms apart."""
        if isinstance(data_or_length, int):
            buf = ctypes.create_string_buffer(max(data_or_length, 1))
            length = data_or_length
        else:
            buf = ctypes.create_string_buffer(bytes(data_or_length), max(len(data_or_length), 1))
            length = len(data_or_length)
        for again in (True, True, True, False):
            code = self.lib.libusb_control_transfer(self.handle, request_type, request, value,
                                                    index, buf, length, timeout_ms)
            if code != LIBUSB_ERROR_PIPE or request_type != 0x80 or not again:
                break
            time.sleep(0.02)
        if code < 0:
            raise UsbError("control_transfer", code)
        return buf.raw[:code] if isinstance(data_or_length, int) else code

    def bulk_out(self, endpoint, data, timeout_ms):
        buf = ctypes.create_string_buffer(bytes(data), max(len(data), 1))
        done = ctypes.c_int()
        code = self.lib.libusb_bulk_transfer(self.handle, endpoint, buf, len(data),
                                             ctypes.byref(done), timeout_ms)
        if code:
            raise UsbError("bulk_transfer out", code)
        return done.value

    def bulk_in(self, endpoint, length, timeout_ms):
        buf = ctypes.create_string_buffer(length)
        done = ctypes.c_int()
        code = self.lib.libusb_bulk_transfer(self.handle, endpoint, buf, length,
                                             ctypes.byref(done), timeout_ms)
        if code:
            raise UsbError("bulk_transfer in", code)
        return buf.raw[:done.value]

    def clear_halt(self, endpoint):
        code = self.lib.libusb_clear_halt(self.handle, endpoint)
        if code:
            raise UsbError("clear_halt", code)

    def bulk_endpoints(self, interface=0):
        """(in, out) bulk endpoint addresses of the interface's first alt setting,
        read from the active configuration descriptor."""
        header = self.control(0x80, 6, 0x0200, 0, 9)
        config = self.control(0x80, 6, 0x0200, 0, int.from_bytes(header[2:4], "little"))
        endpoints, current, offset = {}, None, 0
        while offset + 2 <= len(config):
            length, kind = config[offset], config[offset + 1]
            if length < 2:
                break
            if kind == 4:  # interface: [2] number, [3] alt setting
                current = (config[offset + 2], config[offset + 3])
            elif kind == 5 and current == (interface, 0) and config[offset + 3] & 3 == 2:
                address = config[offset + 2]
                endpoints.setdefault("in" if address & 0x80 else "out", address)
            offset += length
        if len(endpoints) != 2:
            raise SystemExit(f"interface {interface}: no bulk IN+OUT endpoint pair")
        return endpoints["in"], endpoints["out"]

    def close(self):
        for interface in self.claimed:
            self.lib.libusb_release_interface(self.handle, interface)
        self.lib.libusb_close(self.handle)
