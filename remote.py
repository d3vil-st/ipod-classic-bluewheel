#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The iPod's screen and buttons on the computer, over USB: the computer's
side of the remote plugin (src/features/remote.c).

    remote.py view [--scale 2]        a window with the iPod's buttons on the
                                      keyboard and the mouse (below)
    remote.py shot out.png            the screen as a picture
    remote.py record out.mp4 [--seconds 10] [--fps 30]
                                      a film (needs ffmpeg)
    remote.py info                    what the iPod says about itself
    remote.py key menu select 5a ...  press buttons (menu, select, play,
                                      next, previous, or a key code in hex);
                                      --hold seconds keeps each one down
    remote.py wheel 4 4 -8            turn the click wheel (its steps, 96 a
                                      turn; 4 move a list one row down)
    remote.py windows                 what Windows reads to bind its WinUSB
                                      driver to the interface by itself (the
                                      Microsoft OS 2.0 descriptors), read here

The window's keys are the click wheel as it lies: the arrows are the four
buttons (up Menu, down Play/Pause, left Previous, right Next), Enter is the
centre button, and the mouse wheel (or Page Up / Page Down) turns the wheel.
Escape and Backspace are Menu too, Space is Play/Pause, Q closes the window.
A button is down for as long as its key is.

The iPod needs a build with the remote plugin and Settings > USB Mode set to
Screen Sharing (it counts from the next time the iPod is plugged in). It is
then no disk but a USB device of its own, 05ac:1362, and stays in its menus;
for syncing or flash.py set USB Mode back to Disk and plug it in again. On
Linux your user needs access to it, a udev rule as flash.py's for 05ac:1261.

The picture is put together here. The iPod's display blends several layers
in hardware (the UI's, the album art's or Cover Flow's, the video's); the
plugin says where each is and how it blends, this reads them and does the
same. The iPod draws a frame out of sight and then switches to it: a picture
is read when the plugin's `state` number changes, and thrown away if it
changed again under the reading.

No external tools but libusb (toolkit/libusb.py) and SDL 2, which draws.
"""
import argparse
import ctypes
import ctypes.util
import struct
import subprocess
import sys
import time
import uuid
import zlib
from pathlib import Path

from toolkit import libusb

APPLE = 0x05ac
# Screen Sharing's device, and the iPod as a disk (to say what it needs).
PRODUCTS = (0x1362, 0x1261)
INTERFACE = (0xff, ord("B"), ord("W"))  # class, subclass, protocol of the plugin's interface

REQUEST = struct.Struct("<4sHHII")   # magic, what, tag, a, b
REPLY = struct.Struct("<4sHHII")     # magic, what, tag, status, length
INFO = struct.Struct("<5I12x")       # version, columns, rows, state, usec
FRAME = struct.Struct("<4I")         # state, background, layers, -
LAYER = struct.Struct("<4B2h4HI4H2HI")
WHAT_INFO, WHAT_FRAME, WHAT_LAYER, WHAT_INPUT = 1, 2, 3, 4
STATUS = ("done", "unknown request", "bad argument", "stale")
OK, STALE = STATUS.index("done"), STATUS.index("stale")
PRESS, DOWN, UP, WHEEL = 0, 1, 2, 3
PIXELS, VIDEO = 1, 2

# The iPod's buttons (the key codes its input takes).
BUTTONS = dict(menu=0x6E, play=0x10, previous=0x59, next=0x5A, select=0x6F)
WHEEL_STEP = 4      # the wheel's steps that move a list by one row
WHEEL_PAUSE = 0.02  # seconds between two turns: turns the UI has not read yet count as one
STALE_AFTER = 0.5   # seconds a picture is shown before it is read again unasked
TRIES = 4           # readings of a picture before the last whole one is shown again


def open_ipod(context):
    """The iPod, in Screen Sharing if it can be; None if there is none to open."""
    for product in PRODUCTS:
        device = context.open(APPLE, product)
        if device:
            return device
    return None


class RemoteError(Exception):
    pass


class Remote:
    """The plugin's interface: a request out, its answer in."""

    def __init__(self, timeout=10):
        context, deadline = libusb.Context(), time.monotonic() + timeout
        while not (device := open_ipod(context)):
            if time.monotonic() > deadline:
                raise SystemExit("no iPod on USB, or no access to it (udev: 05ac:1362)")
            time.sleep(0.5)
        self.device, self.tag = device, 0
        number = self.find_interface()
        try:
            device.claim(number)
        except libusb.UsbError as error:
            raise SystemExit(f"the iPod's remote interface is taken ({error}): "
                             "is another remote.py running?")
        self.ep_in, self.ep_out = device.bulk_endpoints(number)

    def find_interface(self):
        header = self.device.control(0x80, 6, 0x0200, 0, 9)
        config = self.device.control(0x80, 6, 0x0200, 0, int.from_bytes(header[2:4], "little"))
        offset = 0
        while offset + 2 <= len(config) and config[offset] >= 2:
            if config[offset + 1] == 4 and tuple(config[offset + 5:offset + 8]) == INTERFACE:
                return config[offset + 2]
            offset += config[offset]
        raise SystemExit("this iPod has no remote interface: it needs the remote plugin and "
                         "Settings > USB Mode on Screen Sharing, then the cable out and in again")

    def ask(self, what, a=0, b=0, timeout_ms=2000, stale=False):
        """One request: the answer's bytes; None for an answer that is stale
        when the caller takes that (stale=True). Any other refusal raises."""
        self.tag = (self.tag + 1) & 0xffff
        self.device.bulk_out(self.ep_out, REQUEST.pack(b"BWRQ", what, self.tag, a & 0xffffffff,
                                                       b & 0xffffffff), timeout_ms)
        head = self.device.bulk_in(self.ep_in, REPLY.size, timeout_ms)
        magic, answered, tag, status, length = REPLY.unpack(head)
        if magic != b"BWRP" or answered != what or tag != self.tag:
            raise RemoteError(f"an answer out of step ({head.hex()})")
        data = self.device.bulk_in(self.ep_in, length, timeout_ms) if length else b""
        if len(data) != length:
            raise RemoteError(f"{len(data)} of {length} bytes")
        if status == STALE and stale:
            return None
        if status != OK:
            name = STATUS[status] if status < len(STATUS) else f"status {status}"
            raise RemoteError(f"request {what} ({a:#x}, {b:#x}): {name}")
        return data

    def info(self):
        version, columns, rows, state, usec = INFO.unpack(self.ask(WHAT_INFO))
        return dict(version=version, columns=columns, rows=rows, state=state, usec=usec)

    def frame(self):
        """What is on the screen: (state, background, the layers, lowest first)."""
        data = self.ask(WHAT_FRAME)
        state, background, count, _ = FRAME.unpack_from(data)
        names = ("kind", "format", "blend", "alpha", "x", "y", "columns", "rows", "stride", "skip",
                 "bytes", "left", "top", "right", "bottom", "chroma_stride", "_", "chroma_bytes")
        layers = [dict(zip(names, LAYER.unpack_from(data, FRAME.size + LAYER.size * i)))
                  for i in range(count)]
        return state, background, layers

    def layer(self, index, plane, state):
        """A layer's bytes, or None when the iPod has shown another frame."""
        return self.ask(WHAT_LAYER, index | plane << 8, state, stale=True)

    def input(self, kind, value):
        self.ask(WHAT_INPUT, kind, value)

    def wheel(self, steps):
        while steps:
            part = max(-32, min(32, steps))
            self.input(WHEEL, part)
            steps -= part

    def close(self):
        self.device.close()


def windows_descriptors(timeout=10):
    """What Windows asks for in Screen Sharing before it binds WinUSB to the
    interface (src/features/remote_msos.c): the device descriptor's bcdUSB,
    the BOS descriptor with the Microsoft OS 2.0 platform capability, and the
    descriptor set its vendor request answers. Printed, with a verdict; on the
    default pipe only, so it runs beside another remote.py."""
    context, deadline = libusb.Context(), time.monotonic() + timeout
    while not (device := open_ipod(context)):
        if time.monotonic() > deadline:
            raise SystemExit("no iPod on USB")
        time.sleep(0.5)
    try:
        descriptor = device.control(0x80, 6, 0x0100, 0, 18)
        bcd = int.from_bytes(descriptor[2:4], "little")
        product = int.from_bytes(descriptor[10:12], "little")
        print(f"bcdUSB {bcd >> 8}.{bcd & 0xff:02x}, 05ac:{product:04x}")
        head = device.control(0x80, 6, 0x0F00, 0, 5)
        if len(head) < 5:
            raise SystemExit("no BOS descriptor: not Screen Sharing, or no remote plugin")
        bos = device.control(0x80, 6, 0x0F00, 0, int.from_bytes(head[2:4], "little"))
        print("BOS", bos.hex())
        ms_os = "{D8DD60DF-4589-4CC7-9CD2-659D9E648A9F}"
        at, found = 5, None
        while at + 3 <= len(bos):
            size, kind, capability = bos[at], bos[at + 1], bos[at + 2]
            if kind == 0x10 and capability == 0x05 and size >= 28:
                if "{" + str(uuid.UUID(bytes_le=bytes(bos[at + 4:at + 20]))).upper() + "}" == ms_os:
                    found = (int.from_bytes(bos[at + 24:at + 26], "little"), bos[at + 26])
            at += max(size, 1)
        if not found:
            raise SystemExit("the BOS has no Microsoft OS 2.0 platform capability")
        length, code = found
        time.sleep(0.02)  # (toolkit/libusb.py control: not right after the last one)
        ms_set = device.control(0xC0, code, 0, 7, length)
        print(f"Microsoft OS 2.0 set ({len(ms_set)} of {length} bytes, vendor code {code:#04x}):",
              ms_set.hex())
        at, interface, compatible, guids = 0, "the device", None, None
        while at + 4 <= len(ms_set):
            size, kind = int.from_bytes(ms_set[at:at + 2], "little"), int.from_bytes(
                ms_set[at + 2:at + 4], "little")
            if kind == 0x02:   # a function subset: one interface of several
                interface = f"interface {ms_set[at + 4]}"
            elif kind == 0x03:
                compatible = ms_set[at + 4:at + 12].rstrip(b"\0").decode()
            elif kind == 0x04:
                name_bytes = int.from_bytes(ms_set[at + 6:at + 8], "little")
                data = ms_set[at + 10 + name_bytes:at + size]
                guids = data.decode("utf-16-le").split("\0")[0]
            at += max(size, 1)
        print(f"{interface}: compatible ID {compatible}, DeviceInterfaceGUIDs {guids}")
        ok = bcd >= 0x0201 and compatible == "WINUSB" and guids
        print("Windows binds WinUSB to it" if ok else "Windows would not bind WinUSB")
    finally:
        device.close()


# --- SDL 2, as much as the pictures need -------------------------------------------

SDL_INIT_VIDEO, SDL_WINDOW_RESIZABLE, SDL_WINDOWPOS_CENTERED = 0x20, 0x20, 0x2FFF0000
SDL_WINDOW_ALLOW_HIGHDPI = 0x2000  # the window's pixels are the display's, not the desktop's
SDL_RENDERER_PRESENTVSYNC, SDL_TEXTUREACCESS_STREAMING = 4, 1
SDL_BLENDMODE_NONE, SDL_BLENDMODE_BLEND = 0, 1
SDL_PIXELFORMAT_ARGB8888 = 0x16362004  # blue, green, red, alpha in memory
SDL_PIXELFORMAT_RGB888 = 0x16161804    # the same without the alpha
SDL_PIXELFORMAT_RGB565 = 0x15151002
SDL_PIXELFORMAT_IYUV = 0x56555949      # planes: luma, blue chroma, red chroma
# The display engine's pixel formats -> SDL's.
PIXEL_FORMATS = {3: SDL_PIXELFORMAT_RGB565, 6: SDL_PIXELFORMAT_RGB888, 7: SDL_PIXELFORMAT_ARGB8888}
SDL_QUIT, SDL_KEYDOWN, SDL_KEYUP, SDL_MOUSEWHEEL = 0x100, 0x300, 0x301, 0x403
SDLK = dict(enter=13, keypad_enter=0x40000058, escape=27, backspace=8, space=32, q=ord("q"),
            right=0x4000004F, left=0x40000050, down=0x40000051, up=0x40000052,
            page_up=0x4000004B, page_down=0x4000004E)
BUTTON_KEYS = {SDLK["up"]: "menu", SDLK["escape"]: "menu", SDLK["backspace"]: "menu",
               SDLK["down"]: "play", SDLK["space"]: "play", SDLK["left"]: "previous",
               SDLK["right"]: "next", SDLK["enter"]: "select", SDLK["keypad_enter"]: "select"}
WHEEL_KEYS = {SDLK["page_up"]: -1, SDLK["page_down"]: 1}
WHEEL_MOST = 8  # steps taken from one mouse-wheel event


class Rect(ctypes.Structure):
    _fields_ = [("x", ctypes.c_int), ("y", ctypes.c_int), ("w", ctypes.c_int), ("h", ctypes.c_int)]


class Surface(ctypes.Structure):  # SDL_Surface, up to its pixels
    _fields_ = [("flags", ctypes.c_uint32), ("format", ctypes.c_void_p), ("w", ctypes.c_int),
                ("h", ctypes.c_int), ("pitch", ctypes.c_int), ("pixels", ctypes.c_void_p)]


def load_sdl():
    name = ctypes.util.find_library("SDL2") or "libSDL2-2.0.so.0"
    try:
        sdl = ctypes.CDLL(name)
    except OSError as error:
        raise SystemExit(f"SDL 2 is needed ({error})")
    pointer, integer, u32, u8 = ctypes.c_void_p, ctypes.c_int, ctypes.c_uint32, ctypes.c_uint8
    for function, result, arguments in (
            ("SDL_Init", integer, [u32]),
            ("SDL_GetError", ctypes.c_char_p, []),
            ("SDL_SetHint", integer, [ctypes.c_char_p, ctypes.c_char_p]),
            ("SDL_CreateRGBSurfaceWithFormat", ctypes.POINTER(Surface),
             [u32, integer, integer, integer, u32]),
            ("SDL_CreateSoftwareRenderer", pointer, [ctypes.POINTER(Surface)]),
            ("SDL_CreateWindow", pointer, [ctypes.c_char_p, integer, integer, integer, integer, u32]),
            ("SDL_CreateRenderer", pointer, [pointer, integer, u32]),
            ("SDL_RenderSetLogicalSize", integer, [pointer, integer, integer]),
            ("SDL_CreateTexture", pointer, [pointer, u32, integer, integer, integer]),
            ("SDL_SetTextureBlendMode", integer, [pointer, integer]),
            ("SDL_SetTextureAlphaMod", integer, [pointer, u8]),
            ("SDL_UpdateTexture", integer, [pointer, pointer, pointer, integer]),
            ("SDL_UpdateYUVTexture", integer, [pointer, pointer, pointer, integer, pointer, integer,
                                               pointer, integer]),
            ("SDL_SetRenderDrawColor", integer, [pointer, u8, u8, u8, u8]),
            ("SDL_RenderClear", integer, [pointer]),
            ("SDL_RenderCopy", integer, [pointer, pointer, pointer, pointer]),
            ("SDL_RenderPresent", None, [pointer]),
            ("SDL_PollEvent", integer, [pointer]),
            ("SDL_SetWindowTitle", None, [pointer, ctypes.c_char_p]),
            ("SDL_GetWindowSize", None, [pointer, pointer, pointer]),
            ("SDL_SetWindowSize", None, [pointer, integer, integer]),
            ("SDL_GetRendererOutputSize", integer, [pointer, pointer, pointer]),
            ("SDL_Quit", None, [])):
        getattr(sdl, function).restype = result
        getattr(sdl, function).argtypes = arguments
    return sdl


class Screen:
    """The iPod's pictures: .picture() the one shown now (blue, green, red,
    alpha bytes, row after row), .fresh() whether it has shown a new one."""

    def __init__(self, remote, sdl):
        self.remote, self.sdl = remote, sdl
        info = remote.info()
        self.columns, self.rows = info["columns"], info["rows"]
        self.surface = sdl.SDL_CreateRGBSurfaceWithFormat(0, self.columns, self.rows, 32,
                                                          SDL_PIXELFORMAT_ARGB8888)
        self.renderer = self.surface and sdl.SDL_CreateSoftwareRenderer(self.surface)
        if not self.renderer:
            raise SystemExit(f"SDL: {sdl.SDL_GetError().decode()}")
        self.textures, self.state, self.last, self.told = {}, None, None, set()

    def tell(self, key, text):
        if key not in self.told:
            self.told.add(key)
            print(text, file=sys.stderr)

    def texture(self, pixel_format, columns, rows):
        key = (pixel_format, columns, rows)
        if key not in self.textures:
            self.textures[key] = self.sdl.SDL_CreateTexture(
                self.renderer, pixel_format, SDL_TEXTUREACCESS_STREAMING, columns, rows)
        return self.textures[key]

    def draw(self, layer, planes):
        sdl, source = self.sdl, None
        if layer["kind"] == PIXELS:
            pixel_format = PIXEL_FORMATS.get(layer["format"])
            if not pixel_format:
                self.tell(("format", layer["format"]),
                          f"a layer of format {layer['format']} is not drawn: not known here")
                return
            texture = self.texture(pixel_format, layer["columns"], layer["rows"])
            pixels = ctypes.cast(ctypes.c_char_p(planes[0]), ctypes.c_void_p).value
            sdl.SDL_UpdateTexture(texture, None, pixels + layer["skip"], layer["stride"])
        else:  # the video's planes; the part `source` of them is shown
            texture = self.texture(SDL_PIXELFORMAT_IYUV, layer["stride"], layer["bottom"])
            sdl.SDL_UpdateYUVTexture(texture, None, planes[0], layer["stride"], planes[1],
                                     layer["chroma_stride"], planes[2], layer["chroma_stride"])
            source = ctypes.byref(Rect(layer["left"], layer["top"], layer["right"] - layer["left"],
                                       layer["bottom"] - layer["top"]))
        if not texture:
            return
        # 1: the layer as it is; 5: by each pixel's alpha; 9: by one alpha for all of it
        sdl.SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE if layer["blend"] == 1
                                    else SDL_BLENDMODE_BLEND)
        sdl.SDL_SetTextureAlphaMod(texture, layer["alpha"] if layer["blend"] == 9 else 255)
        sdl.SDL_RenderCopy(self.renderer, texture, source, ctypes.byref(
            Rect(layer["x"], layer["y"], layer["columns"], layer["rows"])))

    def fresh(self):
        return self.remote.info()["state"] != self.state

    def picture(self):
        """The picture on the screen now. If the iPod keeps showing new
        frames under the reading, the last whole one is given again."""
        sdl = self.sdl
        for _ in range(TRIES):
            state, background, layers = self.remote.frame()
            read = []
            for index, layer in enumerate(layers):
                planes = [self.remote.layer(index, plane, state)
                          for plane in range(3 if layer["kind"] == VIDEO else 1)]
                if None in planes:
                    break
                read.append((layer, planes))
            else:
                if self.remote.info()["state"] == state:
                    sdl.SDL_SetRenderDrawColor(self.renderer, background >> 16 & 255,
                                               background >> 8 & 255, background & 255, 255)
                    sdl.SDL_RenderClear(self.renderer)
                    for layer, planes in read:
                        self.draw(layer, planes)
                    sdl.SDL_RenderPresent(self.renderer)
                    surface = self.surface.contents
                    self.last = ctypes.string_at(surface.pixels, surface.pitch * surface.h)
                    self.state = state
                    return self.last
        self.state = None  # not what is shown: look again at the next chance
        return self.last or bytes(self.columns * self.rows * 4)


def save_png(path, pixels, columns, rows, scale=1):
    """Blue, green, red, alpha bytes as a PNG, each pixel `scale` wide and high."""
    lines = []
    for row in range(rows):
        line = pixels[row * columns * 4:(row + 1) * columns * 4]
        rgb = bytearray(columns * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
        if scale > 1:
            wide = bytearray(len(rgb) * scale)
            for part in range(3):
                for step in range(scale):
                    wide[part + 3 * step::3 * scale] = rgb[part::3]
            rgb = wide
        lines += [b"\0" + bytes(rgb)] * scale

    parts = {b"IHDR": struct.pack(">2I5B", columns * scale, rows * scale, 8, 2, 0, 0, 0),
             b"IDAT": zlib.compress(b"".join(lines), 6), b"IEND": b""}
    with open(path, "wb") as png:
        png.write(b"\x89PNG\r\n\x1a\n")
        for kind, data in parts.items():
            png.write(len(data).to_bytes(4, "big") + kind + data)
            png.write(zlib.crc32(data, zlib.crc32(kind)).to_bytes(4, "big"))


def window_events(sdl, event):
    """The events waiting: (what the buttons do, in order, as (button, DOWN /
    UP) and ("wheel", rows); whether to close)."""
    actions, close = [], False
    while sdl.SDL_PollEvent(event):
        kind = struct.unpack_from("<I", event, 0)[0]
        if kind == SDL_QUIT:
            close = True
        elif kind in (SDL_KEYDOWN, SDL_KEYUP):  # SDL_KeyboardEvent: +13 repeat, +20 the key
            repeat, key = event[13][0], struct.unpack_from("<i", event, 20)[0]
            if kind == SDL_KEYUP:
                if key in BUTTON_KEYS:
                    actions.append((BUTTON_KEYS[key], UP))
            elif key == SDLK["q"]:
                close = True
            elif key in WHEEL_KEYS:
                actions.append(("wheel", WHEEL_KEYS[key]))
            elif key in BUTTON_KEYS and not repeat:
                actions.append((BUTTON_KEYS[key], DOWN))
        elif kind == SDL_MOUSEWHEEL:  # SDL_MouseWheelEvent: +20 y, +24 1 when flipped
            steps, flipped = struct.unpack_from("<iI", event, 20)
            if flipped == 1:
                steps = -steps
            actions += [("wheel", -1 if steps > 0 else 1)] * min(abs(steps), WHEEL_MOST)
    return actions, close


def view(remote, sdl, scale, fps, seconds, wheel_step):
    """A window: the screen's picture whenever the iPod shows a new one, the
    buttons from the keyboard and the mouse wheel."""
    screen = Screen(remote, sdl)
    columns, rows = screen.columns, screen.rows

    def need(result, what):
        if not result:
            raise SystemExit(f"SDL {what}: {sdl.SDL_GetError().decode()}")
        return result

    sdl.SDL_SetHint(b"SDL_RENDER_SCALE_QUALITY", b"0")  # nearest: the pixels as they are
    window = need(sdl.SDL_CreateWindow(b"iPod", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       round(columns * scale), round(rows * scale),
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI), "window")
    renderer = need(sdl.SDL_CreateRenderer(window, -1, SDL_RENDERER_PRESENTVSYNC) or
                    sdl.SDL_CreateRenderer(window, -1, 0), "renderer")
    sdl.SDL_RenderSetLogicalSize(renderer, columns, rows)
    texture = need(sdl.SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB888,
                                         SDL_TEXTUREACCESS_STREAMING, columns, rows), "texture")
    print("arrows: up Menu, down Play/Pause, left Previous, right Next; Enter: the centre "
          "button; mouse wheel or Page Up/Down: the wheel; Q closes")
    event = ctypes.create_string_buffer(64)  # an SDL_Event is 56 bytes

    def desktop_scale():
        """The display's pixels to one unit of the window's size: more than 1
        on a desktop that scales (1.5 at 150 %), known once the window is up."""
        units, pixels = ctypes.c_int(), ctypes.c_int()
        sdl.SDL_GetWindowSize(window, ctypes.byref(units), None)
        sdl.SDL_GetRendererOutputSize(renderer, ctypes.byref(pixels), None)
        return pixels.value / units.value if units.value and pixels.value else 1.0

    scaled = 1.0  # the desktop's scale the window's size was last set for
    frames, down, shown = 0, set(), 0.0
    start = last_title = time.monotonic()
    try:
        while True:
            began = time.monotonic()
            actions, close = window_events(sdl, event)
            if close or (seconds and began - start > seconds):
                break
            # --scale counts the display's own pixels: on a scaled desktop the
            # window is asked to be that much smaller in the desktop's units.
            now_scaled = desktop_scale()
            if abs(now_scaled - scaled) > 0.01:
                scaled = now_scaled
                sdl.SDL_SetWindowSize(window, round(columns * scale / scaled),
                                      round(rows * scale / scaled))
            for button, action in actions:
                if button == "wheel":
                    remote.wheel(action * wheel_step)
                    time.sleep(WHEEL_PAUSE)
                elif action == DOWN or button in down:
                    remote.input(action, BUTTONS[button])
                    (down.add if action == DOWN else down.discard)(button)
            if screen.fresh() or began - shown > STALE_AFTER:
                sdl.SDL_UpdateTexture(texture, None, screen.picture(), columns * 4)
                frames, shown = frames + 1, began
            sdl.SDL_RenderClear(renderer)
            sdl.SDL_RenderCopy(renderer, texture, None, None)
            sdl.SDL_RenderPresent(renderer)
            if began - last_title >= 1:
                sdl.SDL_SetWindowTitle(
                    window, f"iPod: {frames / (began - last_title):.0f} new frames a second".encode())
                frames, last_title = 0, began
            # With the display's own pace (vsync) this may wait for nothing.
            time.sleep(max(0, 1 / fps - (time.monotonic() - began)))
    except KeyboardInterrupt:
        pass
    except (libusb.UsbError, RemoteError) as error:
        print(f"the iPod stopped answering: {error}")
        down.clear()
    finally:
        for button in down:  # no button stays held on the iPod
            remote.input(UP, BUTTONS[button])


def button_code(name):
    return BUTTONS[name] if name in BUTTONS else int(name, 16)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="what", required=True)
    sub.add_parser("info")
    shot = sub.add_parser("shot")
    shot.add_argument("out", type=Path)
    shot.add_argument("--scale", type=int, default=2)
    record = sub.add_parser("record")
    record.add_argument("out", type=Path)
    record.add_argument("--seconds", type=float, default=10)
    record.add_argument("--fps", type=float, default=30)
    record.add_argument("--scale", type=int, default=2)
    viewer = sub.add_parser("view")
    viewer.add_argument("--scale", type=float, default=2,
                        help="the display's pixels for each of the iPod's (1: its true 320x240)")
    viewer.add_argument("--fps", type=float, default=60,
                        help="how often a second the iPod is asked for a new frame")
    viewer.add_argument("--seconds", type=float, default=0, help="close by itself after this long")
    viewer.add_argument("--wheel-step", type=int, default=WHEEL_STEP,
                        help="the click wheel's steps (96 a turn) for one notch of the mouse wheel")
    key = sub.add_parser("key")
    key.add_argument("buttons", nargs="+", help=f"{', '.join(BUTTONS)}, or a key code in hex")
    key.add_argument("--gap", type=float, default=0.4, help="seconds between presses")
    key.add_argument("--hold", type=float, default=0, help="hold each one down this long")
    wheel = sub.add_parser("wheel")
    wheel.add_argument("steps", nargs="+", type=int, help="the wheel's steps, negative: back")
    wheel.add_argument("--gap", type=float, default=0.3, help="seconds between turns")
    sub.add_parser("windows")
    args = ap.parse_args()

    if args.what == "windows":
        return windows_descriptors()
    remote = Remote()
    if args.what == "info":
        info = remote.info()
        state, background, layers = remote.frame()
        print(f"remote plugin, version {info['version']}: a screen of {info['columns']}x"
              f"{info['rows']}, state {info['state']:#010x}")
        for layer in layers:
            print("  {what} {columns}x{rows} at {x},{y}: format {format}, blend {blend}, "
                  "{bytes:,} bytes".format(what="video" if layer["kind"] == VIDEO else "pixels",
                                           **layer))
    elif args.what in ("shot", "record", "view"):
        sdl = load_sdl()
        if sdl.SDL_Init(SDL_INIT_VIDEO):
            raise SystemExit(f"SDL: {sdl.SDL_GetError().decode()}")
        try:
            if args.what == "view":
                view(remote, sdl, args.scale, args.fps, args.seconds, args.wheel_step)
            elif args.what == "shot":
                screen = Screen(remote, sdl)
                save_png(args.out, screen.picture(), screen.columns, screen.rows, args.scale)
                print(args.out)
            else:
                screen, frame = Screen(remote, sdl), None
                film = subprocess.Popen(
                    ["ffmpeg", "-loglevel", "error", "-y", "-f", "rawvideo", "-pixel_format",
                     "bgra", "-video_size", f"{screen.columns}x{screen.rows}", "-framerate",
                     str(args.fps), "-i", "-", "-vf",
                     f"scale=iw*{args.scale}:ih*{args.scale}:flags=neighbor", "-pix_fmt",
                     "yuv420p", str(args.out)], stdin=subprocess.PIPE)
                frames, start = 0, time.monotonic()
                while time.monotonic() - start < args.seconds:
                    if frame is None or screen.fresh():
                        frame = screen.picture()
                    film.stdin.write(frame)
                    frames += 1
                    time.sleep(max(0, start + frames / args.fps - time.monotonic()))
                film.stdin.close()
                film.wait()
                print(f"{args.out}: {frames} frames at {args.fps:g} a second")
        finally:
            sdl.SDL_Quit()
    elif args.what == "key":
        for name in args.buttons:
            code = button_code(name)
            if args.hold:
                remote.input(DOWN, code)
                time.sleep(args.hold)
                remote.input(UP, code)
            else:
                remote.input(PRESS, code)
            time.sleep(args.gap)
    elif args.what == "wheel":
        for steps in args.steps:
            remote.wheel(steps)
            time.sleep(args.gap)
    remote.close()


if __name__ == "__main__":
    main()
