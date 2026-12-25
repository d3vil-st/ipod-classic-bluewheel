# SPDX-License-Identifier: GPL-3.0-or-later
"""Plugins: features as files on the rsrc volume (src/core/plugin.h).

- The loader's OSOS-free half on the host (tests/host/test_plugins.c): the
  checksum, the header's refusals, relocation, the hooks checked then
  installed through trampolines, and the store's record: believed only whole,
  written only into a block that is empty or already holds one. Needs host gcc.
- The store's record as the packer seeds a bundle with it is the loader's,
  and goes only into the bundle's empty stretch before its directory.
- The file format as toolkit/plugin.py writes it is the one src/core/plugin.h
  declares, and round-trips.
- Each plugin of build.py's PLUGINS builds for its firmwares (needs the ARM
  toolchain, no Apple inputs): its id is its feature's bit, its hook targets
  are ARM code of the image, and its relocations are exactly what a link at
  another base changes. What can't be relocated fails the build: a branch to
  a fixed address.
- The base's table names every plugin, and a plugin can only be asked for
  with the base.
- A base's recipe lists every plugin as a blob with its hash, for an
  installer to choose from; other recipes list none.
- flash.py --identify reads the sysinfo plugin's keys: the loaded plugins
  with what the base has built in, and the plugins kept on the iPod.
"""

import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

import build  # noqa: E402
from toolkit import compile, menus, plugin, statusbar, stock  # noqa: E402

FLAGS = ["-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-DCFW_HOST_TEST",
         f"-I{ROOT / 'src/core'}"]
SANITIZE = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
ARM = shutil.which("arm-none-eabi-gcc") and shutil.which("arm-none-eabi-objcopy")
FIRMWARES = build.PROFILES["base"]["firmwares"]


def host_loader(directory):
    """tests/host/test_plugins.c built for the host, in `directory`."""
    binary = Path(directory) / "test_plugins"
    command = ["gcc", *FLAGS, str(ROOT / "tests/host/test_plugins.c"), "-o", str(binary)]
    built = subprocess.run(command + SANITIZE, capture_output=True, text=True)
    if built.returncode:  # no sanitizer runtimes on this host
        built = subprocess.run(command, capture_output=True, text=True)
    if built.returncode:
        raise AssertionError(built.stderr)
    return binary


@unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
class LoaderHost(unittest.TestCase):
    def test_loader(self):
        with tempfile.TemporaryDirectory() as tmp:
            run = subprocess.run([str(host_loader(tmp))], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


class Format(unittest.TestCase):
    def test_constants_are_the_headers(self):
        header = (ROOT / "src/core/plugin.h").read_text()

        def define(name):
            return int(re.search(rf"#define {name}\s+(\w+)", header).group(1).rstrip("u"), 0)

        self.assertEqual(plugin.MAGIC, define("CFW_PLUGIN_MAGIC"))
        self.assertEqual(plugin.MAGIC, struct.unpack("<I", b"BWPL")[0])
        self.assertEqual(plugin.FORMAT, define("CFW_PLUGIN_FORMAT"))
        self.assertEqual(plugin.API, define("CFW_PLUGIN_API"))
        self.assertEqual(plugin.NONE, define("CFW_PLUGIN_NONE"))
        self.assertEqual(plugin.IDS, define("CFW_PLUGIN_IDS"))
        self.assertIn(f"sizeof(struct cfw_plugin_header) == {plugin.HEADER.size}", header)
        self.assertIn(f"sizeof(struct cfw_plugin_hook) == {plugin.HOOK.size}", header)
        # The loader looks where the build puts them, and only reads files:
        # the plugins' on the rsrc volume, the way-out's name on the data volume.
        loader = (ROOT / "src/core/plugins.c").read_text()
        self.assertIn(f'#define DIRECTORY   "{plugin.DIRECTORY}/"', loader)
        self.assertIn(f'#define SUFFIX      "{plugin.SUFFIX}"', loader)
        self.assertIn(f'#define SAFE_FILE   "{plugin.SAFE_FILE}"', loader)
        self.assertEqual(re.findall(r"file_open\((\w+), ", loader),
                         ["DATA_VOLUME", "RSRC_VOLUME", "RSRC_VOLUME"])  # ..., a plugin, its sidecar
        self.assertIn(f'#define SIDECAR     "{plugin.SIDECAR_SUFFIX}"', loader)
        self.assertEqual(plugin.SIDECAR, define("CFW_PLUGIN_SIDECAR"))
        self.assertEqual((plugin.ALWAYS, plugin.DEBUG),
                         (define("CFW_PLUGIN_ALWAYS"), define("CFW_PLUGIN_DEBUG")))
        self.assertNotIn("OSOS_FILE_WRITE", loader)
        self.assertNotIn("OSOS_FILE_DELETE", loader)
        # The store: one record, in the bundle's empty stretch before its directory.
        self.assertEqual(plugin.STORE_MAGIC, define("CFW_STORE_MAGIC"))
        self.assertEqual(plugin.STORE_MAGIC, struct.unpack("<I", b"BWST")[0])
        self.assertEqual(plugin.STORE_VERSION, define("CFW_STORE_VERSION"))
        self.assertEqual(plugin.STORE_OFFSET, define("CFW_STORE_OFFSET"))
        self.assertEqual(plugin.STORE_BYTES, define("CFW_STORE_BYTES"))
        self.assertIn(f"sizeof(struct cfw_store) == {plugin.STORE.size}", header)
        self.assertEqual(struct.unpack("<I", b"]ih[")[0],
                         int(re.search(r"#define FW_HEADER_MAGIC (\w+)", loader).group(1)
                             .rstrip("u"), 0))

    def test_round_trip(self):
        image = bytes(range(64))
        hooks = [compile.Hook(compile.WORD, 0x08001000, struct.pack("<I", 0x11), 0x22, ""),
                 compile.Hook(compile.JUMP, 0x08002000, struct.pack("<II", 0x33, 0x44), 0x20, "f")]
        data = plugin.pack(16, 0xF4368251, image, 8, [4, 60], hooks,
                           {"cfw_plugin_ready": 0x11})
        header, got_image, relocs, got_hooks = plugin.unpack(data)
        self.assertEqual((header["magic"], header["format"], header["header_size"]),
                         (plugin.MAGIC, plugin.FORMAT, 60))
        self.assertEqual((header["resources"], header["flags"], header["parent"]),
                         (plugin.NONE, 0, 0))
        sidecar, *_ = plugin.unpack(plugin.pack(16, 0xF4368251, image, 8, [], [], {},
                                                parent=0x1234ABCD))
        self.assertEqual((sidecar["flags"], sidecar["parent"]), (plugin.SIDECAR, 0x1234ABCD))
        self.assertEqual((header["firmware"], header["api"], header["id"]),
                         (0xF4368251, plugin.API, 16))
        self.assertEqual((header["image_size"], header["bss_size"]), (64, 8))
        self.assertEqual((header["init"], header["ready"]), (plugin.NONE, 0x11))
        self.assertEqual(header["crc32"], zlib.crc32(data[plugin.HEADER.size:]))
        self.assertEqual((got_image, relocs), (image, [4, 60]))
        self.assertEqual(got_hooks, [(compile.WORD, 0x08001000, 0x11, 0, 0x22),
                                     (compile.JUMP, 0x08002000, 0x33, 0x44, 0x20)])

    def test_pack_refusals(self):
        for arguments in ((32, 0, bytes(8), 0, [], [], {}),          # no such id
                          (1, 0, bytes(6), 0, [], [], {}),           # not whole words
                          (1, 0, bytes(8), 0, [], [], {"cfw_plugin_init": 8})):
            with self.assertRaises(SystemExit):
                plugin.pack(*arguments)

    @unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
    def test_the_store_is_the_loaders(self):
        # The record the packer writes into a bundle is the one the loader seals.
        with tempfile.TemporaryDirectory() as tmp:
            loader = host_loader(tmp)
            for disabled, flags in ((0, 0), (1 << 6, 0), (0x00010148, 1), (0xFFFFFFFF, 0)):
                sealed = subprocess.run([str(loader), hex(disabled), hex(flags)],
                                        capture_output=True, text=True).stdout.strip()
                self.assertEqual(plugin.pack_store(disabled, flags).hex(), sealed)

    def test_seeding_a_bundle(self):
        header = bytearray(0x6000)
        header[0x100:0x108] = b"]ih[" + struct.pack("<I", 0x4000)
        untouched = bytes(header)
        plugin.seed_store(header, 0)  # none switched off: the zeros say so
        self.assertEqual(header, untouched)
        plugin.seed_store(header, 1 << 6)
        record = plugin.pack_store(1 << 6)
        self.assertEqual(header[plugin.STORE_OFFSET : plugin.STORE_OFFSET + 20], record)
        self.assertEqual(header[:plugin.STORE_OFFSET], untouched[:plugin.STORE_OFFSET])
        self.assertFalse(any(header[plugin.STORE_OFFSET + 20 : 0x4000]))
        # Not into a bundle that has something there, or another layout.
        with self.assertRaises(SystemExit):
            plugin.seed_store(header, 1)
        other = bytearray(untouched)
        other[0x104:0x108] = struct.pack("<I", 0x2000)  # its directory where the store would be
        with self.assertRaises(SystemExit):
            plugin.seed_store(other, 1)

    def test_relocate(self):
        image = struct.pack("<3I", 0x10, 0x08001234, 0xFFFFFFFC)
        self.assertEqual(plugin.relocate(image, [0, 8], 0x0A000000),
                         struct.pack("<3I", 0x0A000010, 0x08001234, 0x09FFFFFC))

    def test_overlaps(self):
        def hook(address, size=4):
            return compile.Hook(compile.WORD, address, bytes(size), 0, "")

        plugin.check_overlaps([("the base", [hook(0x100)]), ("a", [hook(0x104)])])
        with self.assertRaisesRegex(SystemExit, "a and b both hook 0x108"):
            plugin.check_overlaps([("a", [hook(0x104, 8)]), ("b", [hook(0x108)])])


def arguments(**more):
    return argparse.Namespace(prefix=compile.find_toolchain("arm-none-eabi-"), debug=False,
                              revision="v9.8.7+dev-1a2b3c4", **more)


@unittest.skipUnless(ARM, "ARM toolchain missing")
class Builds(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.work = Path(self.tmp.name)

    def build(self, name, fw):
        descriptor = build.json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
        return build.build_plugin(arguments(), fw, descriptor, name, self.work / fw / name), descriptor

    def test_every_plugin_builds(self):
        for fw in FIRMWARES:
            for name in build.PLUGINS:
                with self.subTest(fw=fw, plugin=name):
                    built, descriptor = self.build(name, fw)
                    header, image, relocs, hooks = plugin.unpack(built.data)
                    self.assertEqual(header["id"], build.PROFILE_BITS[name])
                    self.assertEqual(header["firmware"], build.firmware_tag(descriptor))
                    self.assertEqual(f"{header['firmware']:08x}", descriptor["osos"]["sha256"][:8])
                    self.assertEqual(header["crc32"], zlib.crc32(built.data[plugin.HEADER.size:]))
                    self.assertTrue(hooks or header["resources"] != plugin.NONE)
                    for kind, address, _, _, value in hooks:
                        self.assertEqual(address % 4, 0)
                        if kind != compile.WORD:  # ARM code of the image
                            self.assertEqual(value % 4, 0)
                            self.assertLess(value, len(image))
                    self.assertEqual(relocs, sorted(set(relocs)))
                    for where in relocs:  # each holds an address inside the plugin
                        word, = struct.unpack_from("<I", image, where)
                        self.assertLessEqual(word, len(image) + header["bss_size"])

    @unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
    def test_the_loader_takes_the_built_files(self):
        # The C loader's own checks on what the Python packer wrote: one
        # format on both sides, and only for the firmware and id it is for.
        loader = host_loader(self.work)
        for fw in FIRMWARES:
            for name in build.PLUGINS:
                built, descriptor = self.build(name, fw)
                path = self.work / f"{name}.bwp"
                path.write_bytes(built.data)
                tag, bit = build.firmware_tag(descriptor), build.PROFILE_BITS[name]

                def status(*arguments):
                    return subprocess.run([str(loader), str(path), *map(str, arguments)],
                                          capture_output=True).returncode

                with self.subTest(fw=fw, plugin=name):
                    self.assertEqual(status(tag, bit), 0)
                    self.assertEqual(status(tag ^ 1, bit), 3)   # CFW_PLUGIN_BAD_FIRMWARE
                    self.assertEqual(status(tag, bit + 1), 5)   # CFW_PLUGIN_BAD_ID
                    path.write_bytes(built.data[:-1] + bytes([built.data[-1] ^ 1]))
                    self.assertEqual(status(tag, bit), 7)       # CFW_PLUGIN_BAD_FILE

    def test_simpleiap(self):
        built, _ = self.build("simpleiap", "2.0.4")
        header, image, relocs, hooks = plugin.unpack(built.data)
        self.assertEqual((header["init"], header["ready"]), (plugin.NONE, plugin.NONE))
        self.assertEqual(sorted(kind for kind, *_ in hooks),
                         [compile.WORD] * 3 + [compile.CALL])
        self.assertEqual(relocs, [])  # its shim touches nothing of its own

    def test_clicker(self):
        # The row's handler replaced by a jump, six words of OSOS's own code
        # changed; its state is published for a debug sidecar, not written
        # to a page (the old builds' CFW Info line).
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                built, _ = self.build("clicker", fw)
                header, image, relocs, hooks = plugin.unpack(built.data)
                self.assertNotEqual(header["init"], plugin.NONE)
                self.assertEqual(header["bss_size"], 12)  # struct cfw_clicker_state
                self.assertEqual(sorted(kind for kind, *_ in hooks),
                                 [compile.WORD] * 6 + [compile.JUMP])

    def test_a_sidecar_is_tied_to_its_feature_file(self):
        # A debug sidecar (every plugin's that has one): the feature's id, its
        # resource IDs from the block's second half, and the feature file's
        # checksum as its parent, so the loader takes it only beside that very
        # file. It hooks nothing: it reads what the feature publishes.
        with_sidecar = [name for name, spec in build.PLUGINS.items() if "sidecar" in spec]
        self.assertIn("clicker", with_sidecar)
        for fw in FIRMWARES:
            for name in with_sidecar:
                with self.subTest(fw=fw, plugin=name):
                    feature, descriptor = self.build(name, fw)
                    sidecar = build.build_plugin(arguments(), fw, descriptor, name,
                                                 self.work / fw / (name + "-debug"), parent=feature)
                    header, image, relocs, hooks = plugin.unpack(sidecar.data)
                    self.assertEqual(sidecar.name, name + "-debug")
                    self.assertEqual(header["id"], build.PROFILE_BITS[name])
                    self.assertEqual((header["flags"], header["parent"]),
                                     (plugin.SIDECAR, feature.crc))
                    self.assertEqual(plugin.unpack(feature.data)[0]["flags"], 0)
                    self.assertNotEqual(header["resources"], plugin.NONE)
                    self.assertEqual(hooks, [])
                    first = menus.plugin_first_id(build.PROFILE_BITS[name], sidecar=True)
                    self.assertIn(struct.pack("<I", first), image)  # its row's item

    def test_the_bluetooth_log_goes_through_a_hook(self):
        # The plugin has the log's producers and a hook that is 0 until its
        # sidecar is loaded; the ring and the pages' text are the sidecar's.
        feature, descriptor = self.build("bt", "2.0.4")
        self.assertIn("cfw_bt_log_hook", feature.symbols)
        self.assertNotIn("cfw_bt_debug_dump", feature.symbols)
        sidecar = build.build_plugin(arguments(), "2.0.4", descriptor, "bt",
                                     self.work / "2.0.4" / "bt-debug", parent=feature)
        for name in ("cfw_bt_debug_dump", "cfw_bt_log_dump", "log_line", "cfw_bt_debug_state"):
            self.assertIn(name, sidecar.symbols)
        self.assertNotIn("cfw_bt_log_hook", sidecar.symbols)

    def sites(self, fw):
        """firmware/<fw>/sites.h and bindings.h: name -> value."""
        found = {}
        for header in ("sites.h", "bindings.h"):
            for name, value in re.findall(r"^#define (OSOS_\w+)\s+(0x[0-9a-fA-F]+)u?\b",
                                          (ROOT / "firmware" / fw / header).read_text(), re.M):
                found[name] = int(value, 16)
        return found

    def test_no_plugin_hooks_what_the_base_shares_out(self):
        # The audio output's fill, disk mode's enter and exit, the Settings
        # and Backlight-class handlers: the base's own hooks, which the
        # plugins ask for (src/core/plugin_shared.c, plugin_settings.c). A
        # plugin with a record there would be refused when it loads.
        shared = ("OSOS_I2S_SET_FILL_SLOT", "OSOS_DISK_MODE_ENTER_CALL", "OSOS_DISK_MODE_EXIT_CALL",
                  "OSOS_DISK_MODE_LOAD_CALL", "OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_A",
                  "OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_B", "OSOS_SETTINGS_PROPERTY_SLOT",
                  "OSOS_RSRC_MOUNT_CALL")
        for fw in FIRMWARES:
            sites = self.sites(fw)
            taken = {sites[name]: name for name in shared}
            self.assertEqual(len(taken), len(shared))
            for name in build.PLUGINS:
                built, _ = self.build(name, fw)
                for hook in plugin.unpack(built.data)[3]:
                    self.assertNotIn(hook[1], taken, (fw, name))

    def payload_plugin(self, name, kinds, resources=False, ready=False):
        """A feature that was a payload profile, as a plugin: from the
        profile's sources, with what the payload's framework did for it asked
        of the core at cfw_plugin_init. Its hooks by kind, whether it has
        menus and a cfw_plugin_ready; returns its 2.0.4 build."""
        for fw in FIRMWARES:
            with self.subTest(fw=fw, plugin=name):
                built, _ = self.build(name, fw)
                header, image, relocs, hooks = plugin.unpack(built.data)
                self.assertNotEqual(header["init"], plugin.NONE)
                counted = {}
                for kind, *_ in hooks:
                    counted[kind] = counted.get(kind, 0) + 1
                self.assertEqual(counted, kinds)
                self.assertEqual(header["resources"] != plugin.NONE, resources)
                self.assertEqual(header["ready"] != plugin.NONE, ready)
        return self.build(name, "2.0.4")[0]

    def test_waveform(self):
        # The fill and disk mode's exit are the core's now: the bar's draw,
        # four words of its place on Now Playing, the artwork task's call.
        self.payload_plugin("waveform", {compile.POINTER: 1, compile.WORD: 4, compile.CALL: 1})

    def test_battery(self):
        # The battery view's draw, the call that shows its pictures, and the image of one of them.
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                built, _ = self.build("battery", fw)
                header, _, _, hooks = plugin.unpack(built.data)
                self.assertEqual(sorted(kind for kind, *_ in hooks),
                                 [compile.WORD] * 4 + [compile.POINTER, compile.CALL])
                self.assertNotEqual(header["resources"], plugin.NONE)

    def test_badge(self):
        # The loader's copy, the end of the round at a new track; the model's properties.
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                built, _ = self.build("badge", fw)
                header, _, _, hooks = plugin.unpack(built.data)
                self.assertEqual(sorted(kind for kind, *_ in hooks),
                                 [compile.POINTER, compile.CALL, compile.CALL])
                self.assertNotEqual(header["resources"], plugin.NONE)  # its place on Now Playing
                self.assertNotEqual(header["ready"], plugin.NONE)      # asks for the formats plugin
                self.assertLess(len(built.data), 12_000)

    def test_clear_pixels_are_not_stored(self):
        # A plugin's bitmap has its zero bytes as runs (menus._zero_runs, src/core/plugin_ui.c).
        data = b"\1" * 28 + bytes(4000) + b"\2" * 8 + bytes(31) + b"\3" + bytes(32)
        self.assertEqual(menus._zero_runs(data), [(28, None, 4000), (4068, None, 32)])

    def test_usbdac(self):
        # Its mode is one of Settings > USB Mode's: offered to the usbmode
        # plugin once every plugin is loaded (cfw_plugin_ready).
        self.payload_plugin("usbdac", {compile.POINTER: 19, compile.CALL: 5}, resources=True,
                            ready=True)
        self.assertEqual(build.PLUGINS["usbdac"]["requires"], ["usbmode"])

    def test_usbmode(self):
        # Settings > USB Mode, for the plugins with a mode: a row and a
        # setting, no hook. It is put on the iPod with a plugin that needs
        # it, has no row in Settings > Plugins and is never switched off.
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                built, _ = self.build("usbmode", fw)
                header, image, relocs, hooks = plugin.unpack(built.data)
                self.assertEqual(hooks, [])
                self.assertNotEqual(header["init"], plugin.NONE)
                # ready: the row is shown only once a plugin offers a mode besides Disk
                self.assertNotEqual(header["ready"], plugin.NONE)
                self.assertNotEqual(header["resources"], plugin.NONE)
        spec = build.PLUGINS["usbmode"]
        self.assertTrue(spec.get("shared"))
        self.assertFalse(spec.get("always"))
        for name, other in build.PLUGINS.items():
            for needed in other.get("requires", []):
                self.assertTrue(build.PLUGINS[needed].get("shared"), (name, needed))
                # A plugin is listed after what it needs: the row it joins is there.
                names = list(build.PLUGINS)
                self.assertLess(names.index(needed), names.index(name), (name, needed))

    def test_remote(self):
        # The screen and buttons over USB: the configuration descriptor's
        # reply, and the disk handler's "configured" and "reset" slots. Its
        # interface is there in the Screen Sharing mode of Settings > USB Mode.
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                built, _ = self.build("remote", fw)
                header, image, relocs, hooks = plugin.unpack(built.data)
                counted = {}
                for kind, *_ in hooks:
                    counted[kind] = counted.get(kind, 0) + 1
                # the descriptor reply and the vendor request (Windows's descriptor set)
                self.assertEqual(counted, {compile.CALL: 2, compile.POINTER: 2})
                self.assertEqual(header["init"], plugin.NONE)
                self.assertNotEqual(header["ready"], plugin.NONE)
                self.assertNotEqual(header["resources"], plugin.NONE)  # its status-bar icons
        self.assertEqual(build.PLUGINS["remote"]["requires"], ["usbmode", "statusbar"])

    @unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
    def test_windows_binds_winusb_to_the_interface(self):
        # src/features/remote_msos.c on the host against the Microsoft OS 2.0
        # Descriptors Specification's layout, built here from its fields.
        import uuid
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "test_remote_msos"
            built = subprocess.run(["gcc", *FLAGS, f"-I{ROOT / 'src/features'}",
                                    str(ROOT / "tests/host/test_remote_msos.c"),
                                    str(ROOT / "src/features/remote_msos.c"), "-o", str(binary)],
                                   capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout)
        bos, ms_set = (bytes.fromhex(line) for line in run.stdout.split())
        header = (ROOT / "src/features/remote_msos.h").read_text()
        code = int(re.search(r"REMOTE_MS_VENDOR_CODE (0x[0-9a-f]+)u", header).group(1), 16)
        self.assertNotEqual(code, 0x40)  # Apple's own vendor requests
        windows = 0x06030000
        platform = struct.pack("<BBBB16sIHBB", 28, 0x10, 0x05, 0,
                               uuid.UUID("D8DD60DF-4589-4CC7-9CD2-659D9E648A9F").bytes_le,
                               windows, len(ms_set), code, 0)
        extension = struct.pack("<BBBI", 7, 0x10, 0x02, 0)
        self.assertEqual(bos, struct.pack("<BBHB", 5, 0x0f, 5 + 7 + 28, 2) + extension + platform)
        source = (ROOT / "src/features/remote_msos.c").read_text()
        guid = re.search(r'interface_guid\[\] = "(\{[0-9A-F-]+\})"', source).group(1)
        uuid.UUID(guid)
        name = "DeviceInterfaceGUIDs\0".encode("utf-16-le")
        data = (guid + "\0\0").encode("utf-16-le")
        prop = struct.pack("<HHHH", 10 + len(name) + len(data), 0x04, 7, len(name)) + name + \
            struct.pack("<H", len(data)) + data
        # the whole device's: one interface, no configuration or function subsets
        compatible = struct.pack("<HH8s8s", 20, 0x03, b"WINUSB", b"")
        body = compatible + prop
        self.assertEqual(ms_set, struct.pack("<HHIH", 10, 0x00, windows, 10 + len(body)) + body)

    def test_the_client_and_the_plugin_agree_on_the_protocol(self):
        # remote.py's structs against src/features/remote.c's: the sizes its
        # _Static_assert names, and the numbers of the requests and states.
        import remote
        source = (ROOT / "src" / "features" / "remote.c").read_text()
        sizes = re.search(r"sizeof\(struct remote_request\) == (\d+) && "
                          r"sizeof\(struct remote_reply\) == (\d+) &&\s+"
                          r"sizeof\(struct remote_info\) == (\d+) && "
                          r"sizeof\(struct remote_frame\) == (\d+) &&\s+"
                          r"sizeof\(struct remote_layer\) == (\d+)", source)
        self.assertEqual([int(n) for n in sizes.groups()],
                         [remote.REQUEST.size, remote.REPLY.size, remote.INFO.size,
                          remote.FRAME.size, remote.LAYER.size])
        self.assertIn("enum { REMOTE_INFO = 1, REMOTE_FRAME, REMOTE_LAYER, REMOTE_INPUT };", source)
        self.assertEqual((remote.WHAT_INFO, remote.WHAT_FRAME, remote.WHAT_LAYER,
                          remote.WHAT_INPUT), (1, 2, 3, 4))
        self.assertIn("enum { REMOTE_OK = 0, REMOTE_UNKNOWN, REMOTE_BAD, REMOTE_STALE };", source)
        self.assertEqual(remote.STATUS, ("done", "unknown request", "bad argument", "stale"))
        self.assertIn("enum { INPUT_PRESS = 0, INPUT_DOWN, INPUT_UP, INPUT_WHEEL };", source)
        self.assertEqual((remote.PRESS, remote.DOWN, remote.UP, remote.WHEEL), (0, 1, 2, 3))
        self.assertIn(f"#define REQUEST_MAGIC 0x{int.from_bytes(b'BWRQ', 'little'):08x}u", source)
        self.assertIn(f"#define REPLY_MAGIC   0x{int.from_bytes(b'BWRP', 'little'):08x}u", source)

    def test_formats(self):
        built = self.payload_plugin("formats", {compile.CALL: 6, compile.BRANCH: 1})
        self.assertGreater(len(built.image), 170_000)  # the three DSP programs are in its file

    def test_bluetooth(self):
        # bt and ble: the codec's rate (a pointer), the deep-sleep alarm and
        # the resampler's two calls. The status bar is the statusbar plugin's.
        for name in ("bt", "ble"):
            self.payload_plugin(name, {compile.POINTER: 1, compile.CALL: 3}, resources=True,
                                ready=True)
            self.assertEqual(build.PLUGINS[name]["requires"], ["statusbar"])

    def test_statusbar(self):
        # The one plugin with the stock status-bar templates and their hook;
        # those with an icon bring their bitmaps and claim a slot.
        self.payload_plugin("statusbar", {compile.POINTER: 1}, resources=True)
        self.assertTrue(build.PLUGINS["statusbar"].get("shared"))
        text = (ROOT / "src/core/plugin_interfaces.h").read_text()
        slots = re.search(r"enum \{ (CFW_STATUS_[^}]*) \}", text).group(1).split(",")
        self.assertEqual(len(slots) - 1, statusbar.SLOTS)
        source = (ROOT / "src/features/status_bar.c").read_text()
        first = int(re.search(r"CFW_STATUS_PROPERTY (0x[0-9a-f]+)u", source).group(1), 16)
        self.assertEqual(statusbar.PROPERTIES, {"white": first, "dark": first + 1})
        # The templates themselves need the firmware (skips without inputs/).
        sys.path.insert(0, str(ROOT / "tests"))
        from test_resources import _find_osos
        images = {fw: osos for fw in FIRMWARES if (osos := _find_osos(fw)) is not None}
        if not images:
            self.skipTest("no stock firmware in inputs/")
        for fw, osos in images.items():
            with self.subTest(fw=fw):
                descriptor = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
                bank = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                                  descriptor["resource_bank"]["header"])
                m = menus.Menus(bank, descriptor["resources"], menus.plugin_first_id(21), True)
                statusbar.shared(m)
                for name, bar in statusbar.TEMPLATES.items():
                    blocks = [b for k, b in menus.split_blocks(m.current("View", m.native(name)))
                              if k == statusbar.IMAG]
                    views = {statusbar._word(b, statusbar.SELF): b for b in blocks}
                    reads = {statusbar._source(m, statusbar._word(b, statusbar.SOURCE)): b
                             for b in blocks}
                    play = next(b for (model, _), b in reads.items() if model == statusbar.PLAYBACK)
                    # Play <- slot 0 <- slot 1 <- the padlock, each to the next one's left edge
                    at = play
                    for slot in range(statusbar.SLOTS):
                        mine = reads[statusbar.POWER, statusbar.PROPERTIES[bar] + 2 * slot]
                        self.assertIs(views[statusbar._word(mine, statusbar.ANCHOR)], at, (name, slot))
                        self.assertEqual(statusbar._word(mine, statusbar.ANCHOR_EDGE), statusbar.LEFT_EDGE)
                        at = mine
                    # and a block anchors to an earlier one only
                    order = [statusbar._word(b, statusbar.SELF) for b in blocks]
                    for b in blocks:
                        anchor, own = (statusbar._word(b, statusbar.ANCHOR),
                                       statusbar._word(b, statusbar.SELF))
                        if anchor in order and anchor != own:  # (stock: one names itself)
                            self.assertLess(order.index(anchor), order.index(own))

    def test_the_interfaces_header_has_the_plugins_ids(self):
        text = (ROOT / "src/core/plugin_interfaces.h").read_text()
        ids = dict(re.findall(r"^#define CFW_ID_(\w+)\s+(\d+)u$", text, re.M))
        self.assertTrue(ids)
        for name, value in ids.items():
            self.assertEqual(int(value), build.PROFILE_BITS[name.lower()], name)

    def test_sysinfo_reports_the_loaded_plugins(self):
        built, _ = self.build("sysinfo", "2.0.4")
        header, image, relocs, hooks = plugin.unpack(built.data)
        # The core calls it once every plugin is loaded; the value is built then.
        self.assertNotEqual(header["ready"], plugin.NONE)
        self.assertGreater(header["bss_size"], 0)
        self.assertTrue(relocs)
        self.assertIn(b"v9.8.7+\0", image)
        self.assertIn(b"+dev-1a2b3c4\0", image)
        self.assertIn(b"BluewheelInstalled\0", image)
        self.assertIn(b"BluewheelFailed\0", image)
        self.assertEqual([kind for kind, *_ in hooks], [compile.CALL])

    def link(self, source, text):
        path = self.work / source
        path.write_text(text)
        return plugin.build(arguments().prefix, "probe", 1, 0, [path], ["-DOSOS_FIRMWARE_204=1"],
                            [ROOT / "firmware/2.0.4", ROOT / "src/core"], self.work / "probe")

    def test_data_and_calls_relocate(self):
        built = self.link("probe.c", """
            #include "patch.h"
            static int counter;
            static int bump(void) { return ++counter; }
            static int (*const table[])(void) = {bump};
            int cfw_plugin_init(const void *api) { (void)api; return table[0]() - 1; }
            PATCH_ARM int hooked(void) { return ((int (*)(void))0x08001000)() + bump(); }
            PATCH_CALL(0x08000100, 0x08001000, hooked);
        """)
        header, image, relocs, hooks = plugin.unpack(built.data)
        self.assertTrue(relocs)
        self.assertEqual(header["bss_size"], 4)
        self.assertEqual(header["init"] & 1, 1)  # Thumb, like the rest of the C
        self.assertEqual(hooks[0][4] % 4, 0)
        self.assertIn(struct.pack("<I", 0x08001000), image)  # OSOS's address stays as it is

    def test_a_branch_to_a_fixed_address_is_refused(self):
        with self.assertRaisesRegex(SystemExit, "branch at .* to a fixed address"):
            self.link("probe.S", ".arm\n.text\n.global wrapper\nwrapper:\n"
                                 "    mov r0, #1\n    b 0x08001004\n")

    def test_a_thumb_hook_target_is_refused(self):
        with self.assertRaisesRegex(SystemExit, "must be ARM code"):
            self.link("probe.c", """
                #include "patch.h"
                int hooked(void) { return 1; }
                PATCH_POINTER(0x08000100, 0x08001000, hooked);
            """)


class Profile(unittest.TestCase):
    def test_the_base_names_every_plugin(self):
        with tempfile.TemporaryDirectory() as tmp:
            table = build.plugin_names(Path(tmp), "v9.8.7").read_text()
        for name, spec in build.PLUGINS.items():
            flags = ((plugin.ALWAYS if spec.get("always") else 0)
                     | (plugin.DEBUG if spec.get("debug") else 0))
            title = spec.get("title") or build.FEATURE_TITLES[name]
            self.assertIn(f'{{{build.PROFILE_BITS[name]}, "{name}", {flags}, "{title}"}}', table)
            self.assertLess(build.PROFILE_BITS[name], plugin.IDS)
        self.assertIn('cfw_base_version[] = "v9.8.7"', table)
        self.assertIn(f"cfw_plugin_name_count = {len(build.PLUGINS)};", table)
        self.assertIn("CFW_PLUGINS", build.PROFILES["base"]["defines"])

    def test_plugins_need_the_base(self):
        for argv in (["core", "--fw", "2.0.4", "--plugins", "albumyear"],
                     ["base", "--fw", "2.0.4", "--plugins", "nonesuch"],
                     ["base", "--fw", "2.0.4", "--plugins", "clock24", "--plugins-off", "clock24"],
                     ["base", "--fw", "2.0.4", "--plugins-off", "sysinfo"],  # a system plugin
                     ["base", "--fw", "2.0.4", "--plugins", "bt,ble"],  # one of the two
                     ["base", "--fw", "2.0.4", "--plugins-off", "plugins"],
                     ["base", "--fw", "2.0.4", "--plugins-off", "usbmode"],  # others need it
                     ["base", "--fw", "2.0.4", "--plugins", "all", "--without-firmware"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit):
                with open("/dev/null", "w") as null:
                    stderr, sys.stderr = sys.stderr, null
                    try:
                        build.main(argv)
                    finally:
                        sys.stderr = stderr


@unittest.skipUnless(ARM, "ARM toolchain missing")
class Recipe(unittest.TestCase):
    def test_a_base_recipe_lists_its_plugins(self):
        # Without Apple's firmware, as an installer's build: the base's recipe
        # and every plugin as a blob beside it, each with its hash.
        import contextlib
        import hashlib
        import io
        with tempfile.TemporaryDirectory() as tmp:
            with contextlib.redirect_stdout(io.StringIO()):
                build.main(["base", "--fw", "2.0.4", "--without-firmware", "--out", tmp,
                            "--revision", "v9.8.7"])
            out = Path(tmp) / "2.0.4" / "base"
            manifest = build.json.loads((out / "recipe.json").read_text())["plugins"]
            self.assertEqual((manifest["directory"], manifest["suffix"]),
                             (plugin.DIRECTORY, plugin.SUFFIX))
            self.assertEqual(manifest["store"], {"offset": plugin.STORE_OFFSET,
                                                 "version": plugin.STORE_VERSION})
            self.assertEqual(manifest["safe_file"], plugin.SAFE_FILE)
            self.assertEqual([f["name"] for f in manifest["files"]], list(build.PLUGINS))
            for entry in manifest["files"]:
                data = (out / entry["blob"]).read_bytes()
                header, image, _, hooks = plugin.unpack(data)
                self.assertEqual(entry["sha256"], hashlib.sha256(data).hexdigest())
                self.assertEqual(entry["size"], len(data))
                self.assertEqual(entry["bit"], header["id"])
                self.assertEqual(entry["always"],
                                 bool(build.PLUGINS[entry["name"]].get("always")))
                self.assertEqual(entry["ram"], len(image) + header["bss_size"] + 20 * len(hooks))
                self.assertEqual(entry["title"], build.PLUGINS[entry["name"]].get("title")
                                 or build.FEATURE_TITLES[entry["name"]])
                self.assertEqual(entry["debug"], bool(build.PLUGINS[entry["name"]].get("debug")))
                # What it needs on the iPod with it, for the installer to add.
                self.assertEqual(entry.get("requires", []),
                                 build.PLUGINS[entry["name"]].get("requires", []))
                self.assertEqual(entry.get("shared", False),
                                 bool(build.PLUGINS[entry["name"]].get("shared")))
                # Its debug sidecar, a blob of its own, built against the plugin's.
                self.assertEqual("sidecar" in entry, "sidecar" in build.PLUGINS[entry["name"]])
                if "sidecar" in entry:
                    side = (out / entry["sidecar"]["blob"]).read_bytes()
                    self.assertEqual(entry["sidecar"]["sha256"], hashlib.sha256(side).hexdigest())
                    self.assertEqual(plugin.unpack(side)[0]["parent"], header["crc32"])
            self.assertEqual([f["name"] for f in manifest["files"] if f["debug"]], ["debug"])
            # The signal meter's glyphs go into the bundle's fonts with the Bluetooth plugin.
            self.assertEqual([f["name"] for f in manifest["files"] if "cjk_glyphs" in f],
                             [n for n, spec in build.PLUGINS.items() if spec.get("cjk_glyphs")])
            self.assertEqual({f["name"]: f["instead_of"] for f in manifest["files"]
                              if "instead_of" in f},
                             {n: spec["instead_of"] for n, spec in build.PLUGINS.items()
                              if "instead_of" in spec})
            # Another profile's recipe has none.
            with contextlib.redirect_stdout(io.StringIO()):
                build.main(["core", "--fw", "2.0.4", "--without-firmware", "--out", tmp])
            self.assertNotIn("plugins", build.json.loads(
                (Path(tmp) / "2.0.4" / "core" / "recipe.json").read_text()))
            # --demo: the Bluetooth plugins (and their sidecars) with the pretend module, every
            # other plugin the same file; the base says demo in its name and its bits.
            with contextlib.redirect_stdout(io.StringIO()):
                build.main(["base", "--fw", "2.0.4", "--demo", "--without-firmware", "--out", tmp,
                            "--revision", "v9.8.7"])
            demo = Path(tmp) / "2.0.4" / "base+demo"
            differ = sorted(blob.name for blob in out.glob("plugin-*.bwp")
                            if blob.read_bytes() != (demo / blob.name).read_bytes())
            bluetooth = [n for n, spec in build.PLUGINS.items() if "bt/bt_uart.c" in spec["sources"]]
            self.assertEqual(differ, sorted(f"plugin-{n}{suffix}.bwp" for n in bluetooth
                                            for suffix in ("", "-debug")))
            self.assertEqual(build.json.loads((demo / "recipe.json").read_text())["profile"],
                             "base+demo")

    def test_the_release_lists_the_bases(self):
        # Their recipes, demo too, are among the sets a release records goldens for.
        import contextlib
        import io
        listing = io.StringIO()
        with contextlib.redirect_stdout(listing):
            build.main(["--list-sets"])
        sets = listing.getvalue().split()
        self.assertEqual(len(sets), len(set(sets)))
        # The Classic's features are plugins: nothing but the bases there.
        self.assertEqual({s for s in sets if not s.startswith("1.3/")},
                         {f"{fw}/base{demo}" for fw in build.CLASSIC for demo in ("", "+demo")}
                         | {"1.1.2/base+lba48", "1.1.2/base+lba48+demo"})
        # The iPod Video has no plugins: its 128 sets, and the 64 with Bluetooth +demo.
        self.assertEqual(sum(s.startswith("1.3/") for s in sets), 192)


def host_binary(directory, source):
    """tests/host/<source>.c built for the host, in `directory`."""
    binary = Path(directory) / source
    command = ["gcc", *FLAGS, str(ROOT / "tests/host" / (source + ".c")), "-o", str(binary)]
    built = subprocess.run(command + SANITIZE, capture_output=True, text=True)
    if built.returncode:  # no sanitizer runtimes on this host
        built = subprocess.run(command, capture_output=True, text=True)
    if built.returncode:
        raise AssertionError(built.stderr)
    return binary


def splice_menus(fw, ui, bank=None, first_id=None, roots=None):
    """`ui` generated as a plugin's (splice mode) into a scratch directory:
    the Menus, with its splices."""
    descriptor = build.json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
    collected = menus.Menus(bank or stock.Stock(ROOT, fw, descriptor).bank(),
                            descriptor["resources"],
                            first_id or menus.plugin_first_id(build.PROFILE_BITS["debug"]),
                            splice=True, roots=roots)
    collected.compile(menus.parse(ROOT / "src/ui" / ui, {"revision": "r", "hash": "-"}))
    return collected, descriptor


class Menus(unittest.TestCase):
    """A plugin's menus (src/core/plugin_ui.h): its own block of IDs, and
    what it adds to the lists the stock UI and the other plugins share."""

    @unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
    def test_splices_on_the_host(self):
        with tempfile.TemporaryDirectory() as tmp:
            run = subprocess.run([str(host_binary(tmp, "test_plugin_ui"))], capture_output=True,
                                 text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_a_plugins_settings_row_is_a_splice(self):
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                collected, descriptor = splice_menus(fw, "debug.ui")
                first = menus.plugin_first_id(build.PROFILE_BITS["debug"])
                names = descriptor["resources"]
                (insert, kind, rid, anchors, block, count), append = collected.splices
                self.assertEqual((insert, kind, rid, count),
                                 (menus.SPLICE_INSERT, "ITEM", names["SettingsMenu_Items"], 1))
                self.assertEqual(anchors, [names["SettingsMenu_ListItem_Legal"]])
                # The block: its size and kind words, a row whose item is the
                # block of IDs' first.
                self.assertEqual(struct.unpack_from("<II", block.data), (len(block) - 8, 0))
                self.assertEqual(struct.unpack_from("<I", block.data, 8 + 0x30)[0], first)
                self.assertEqual(append[:3] + append[5:],
                                 (menus.SPLICE_APPEND, "CEVT", names["SettingsMenus_Main_Screen"], 1))
                self.assertIn(f"list.pid.{first}.chosen".encode(), bytes(append[4].data))
                # Nothing of the stock lists is replaced, and every ID is the block's.
                self.assertNotIn(("ITEM", names["SettingsMenu_Items"]), collected.added)
                self.assertNotIn(("CEVT", names["SettingsMenus_Main_Screen"]), collected.added)
                for _, resource in collected.added:
                    self.assertTrue(first + menus.ROOT_SLOTS <= resource < first + menus.PLUGIN_IDS)

    def test_a_sidecars_row_goes_into_the_debug_menu(self):
        # <settings-entry in>: the row is spliced into the debug plugin's menu
        # (its ITEM table, at the end: no anchor) and the event that opens the
        # page into that menu's screen, by the IDs the debug plugin's own
        # build gives them.
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                descriptor = build.json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
                bank = stock.Stock(ROOT, fw, descriptor).bank()
                hosts = build.debug_menus(fw, descriptor, bank)
                first = menus.plugin_first_id(build.PROFILE_BITS["clicker"], sidecar=True)
                collected = menus.Menus(bank, descriptor["resources"], first, splice=True,
                                        hosts=hosts)
                collected.compile(menus.parse(ROOT / "src/ui/clicker_debug.ui", {}))
                table, screen = hosts["CFW_Debug"]
                debug_first = menus.plugin_first_id(build.PROFILE_BITS["debug"])
                for rid in (table, screen):  # the debug plugin's own, not the sidecar's half
                    self.assertTrue(debug_first <= rid < debug_first + menus.PLUGIN_IDS // 2)
                (insert, kind, rid, anchors, block, count), append = collected.splices
                self.assertEqual((insert, kind, rid, anchors, count),
                                 (menus.SPLICE_INSERT, "ITEM", table, [], 1))
                self.assertEqual(struct.unpack_from("<I", block.data, 8 + 0x30)[0], first)
                self.assertEqual(append[:4], (menus.SPLICE_APPEND, "CEVT", screen, []))
                self.assertIn(b"CFW_CKD_Open", bytes(append[4].data))
                for _, resource in collected.added:
                    self.assertTrue(first <= resource < first + menus.PLUGIN_IDS // 2)

    def test_a_toggle_row_and_its_preview_are_splices(self):
        # A root <toggle> (usb_dac.ui): its Clicker-style row into Settings
        # after the first anchor there is (another plugin's row when that
        # plugin is on the iPod, else a stock one), the preview's layout at
        # the end of the Settings screen's list of layouts, and the row's two
        # events; no stock resource is replaced.
        for fw in FIRMWARES:
            with self.subTest(fw=fw):
                bluetooth = menus.plugin_first_id(build.PROFILE_BITS["bt"])
                collected, descriptor = splice_menus(
                    fw, "usb_dac.ui", first_id=menus.plugin_first_id(build.PROFILE_BITS["usbdac"]),
                    roots={"CFW_BT": bluetooth})
                names = descriptor["resources"]
                first = menus.plugin_first_id(build.PROFILE_BITS["usbdac"])
                row, layout, events = collected.splices
                self.assertEqual(row[:4], (menus.SPLICE_INSERT, "ITEM", names["SettingsMenu_Items"],
                                           [bluetooth, names["SettingsMenu_ListItem_About"]]))
                self.assertEqual(struct.unpack_from("<I", row[4].data, 8 + 0x30)[0], first)
                self.assertEqual(layout[:4], (menus.SPLICE_INSERT, "SLst",
                                              names["SettingsMenus_Main_Screen"], []))
                self.assertEqual(struct.unpack_from("<II", layout[4].data),
                                 (len(layout[4]) - 8, 0))
                self.assertEqual(events[:4] + events[5:],
                                 (menus.SPLICE_APPEND, "CEVT", names["SettingsMenus_Main_Screen"],
                                  [], 2))
                self.assertIn(b"CFW_DAC_Enabled_Toggle", bytes(events[4].data))
                for _, resource in collected.added:
                    self.assertTrue(first + menus.ROOT_SLOTS <= resource < first + menus.PLUGIN_IDS)

    def test_a_row_goes_after_a_row_or_into_a_menu(self):
        with tempfile.TemporaryDirectory() as tmp:
            for entry in ('menu="CFW_T"', 'menu="CFW_T" after="SettingsMenu_ListItem_About" in="X"'):
                ui = Path(tmp) / "t.ui"
                ui.write_text(f'<ui><text id="CFW_T" title="T" file="t.txt"/>'
                              f'<settings-entry {entry}/></ui>')
                (Path(tmp) / "t.txt").write_text("text\n")
                with self.assertRaisesRegex(ValueError, "`after` or `in`"):
                    menus.parse(ui, {})

    def test_blocks_of_ids_do_not_meet(self):
        blocks = sorted(menus.plugin_first_id(i, sidecar) for i in range(plugin.IDS)
                        for sidecar in (False, True))
        self.assertEqual(blocks[0], menus.FIRST_ID + menus.PLUGIN_IDS)  # the payload's own before
        self.assertTrue(all(b - a == menus.PLUGIN_IDS // 2 for a, b in zip(blocks, blocks[1:])))
        self.assertLessEqual(blocks[-1] + menus.PLUGIN_IDS // 2, 0x0D000000)  # resources.h's end

    def test_a_check_row(self):
        # <toggle style="check">: the row style of Settings > Main Menu's rows
        # and the image at the right bound to the row's value, which the
        # plugin answers; a plain toggle beside it keeps its blue text. With
        # the firmware (skips without inputs/).
        sys.path.insert(0, str(ROOT / "tests"))
        from test_resources import _find_osos
        done = 0
        with tempfile.TemporaryDirectory() as tmp:
            ui = Path(tmp) / "check.ui"
            ui.write_text('<ui><menu id="CFW_T" title="T" style="list">'
                          '<toggle id="CFW_T_A" title="A" style="check"/>'
                          '<toggle id="CFW_T_B" title="B"/></menu>'
                          '<settings-entry menu="CFW_T" after="SettingsMenu_ListItem_About"'
                          ' open="CFW_T_Open" skip-preview="true"/></ui>')
            for fw in FIRMWARES:
                osos = _find_osos(fw)
                if osos is None:
                    continue
                descriptor = build.json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
                names = descriptor["resources"]
                collected = menus.Menus(
                    menus.Bank(osos, descriptor["resource_bank"]["offset"],
                               descriptor["resource_bank"]["header"]),
                    names, menus.plugin_first_id(build.PROFILE_BITS["debug"]), splice=True)
                ids, _ = collected.compile(menus.parse(ui, {}))
                self.assertEqual(ids["CFW_UI_CheckBlack"],
                                 names["Settings_MainMenu_CheckmarkBlack_Image"])
                styles = {}
                for (kind, _), table in collected.added.items():
                    if kind != "ITEM":
                        continue
                    for _, row in menus.split_blocks(table):
                        bound = [struct.unpack("<III", bytes(b.data)) for _, b in
                                 menus.split_blocks(collected.added["SORC", row.word(0x68)])]
                        styles[row.word(0x30)] = (row.word(0x60), bound[-1])
                self.assertEqual(styles[ids["CFW_T_A_Item"]], (3, (0x8900, ids["CFW_T_A_Value"], 12)))
                self.assertEqual(styles[ids["CFW_T_B_Item"]], (12, (0x8900, ids["CFW_T_B_Value"], 10)))
                done += 1
        if not done:
            self.skipTest("no firmware inputs")

    @unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
    def test_the_core_splices_as_the_generator_lists(self):
        # The loader's splice of the row and the events into Apple's own
        # Settings lists, against the generator's block-list code doing the
        # same: with the firmware (skips without inputs/).
        sys.path.insert(0, str(ROOT / "tests"))
        from test_resources import _find_osos
        done = 0
        with tempfile.TemporaryDirectory() as tmp:
            tool = host_binary(tmp, "test_plugin_ui")
            for fw in FIRMWARES:
                osos = _find_osos(fw)
                if osos is None:
                    continue
                descriptor = build.json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
                bank = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                                  descriptor["resource_bank"]["header"])
                collected, _ = splice_menus(fw, "debug.ui", bank)
                for op, kind, rid, anchors, block, count in collected.splices:
                    stock_list = bank.get(kind, rid)
                    (Path(tmp) / "list").write_bytes(bytes(stock_list.data))
                    (Path(tmp) / "block").write_bytes(bytes(block.data))
                    run = subprocess.run([str(tool), str(op), str(count), str(Path(tmp) / "list"),
                                          str(Path(tmp) / "block"), *map(str, anchors)],
                                         capture_output=True, text=True)
                    self.assertEqual(run.returncode, 0, run.stderr)
                    if op == menus.SPLICE_INSERT:
                        rows = menus.split_blocks(stock_list)
                        at = next(i for i, (_, data) in enumerate(rows)
                                  if data.word(0x30) == anchors[0])
                        rows.insert(at + 1, (0, block.slice(8, len(block))))
                        expected = menus.join_blocks(rows)
                    else:
                        expected = menus.Blob(stock_list)
                        expected.put(0, expected.word(0) + count)
                        expected.append(block)
                    self.assertEqual(run.stdout.strip(), bytes(expected.data).hex(), (fw, kind))
                    done += 1
        if not done:
            self.skipTest("no stock firmware in inputs/")


class Identify(unittest.TestCase):
    """flash.py --identify: what the sysinfo plugin's keys say of an iPod."""

    def test_loaded_and_kept_plugins(self):
        import flash
        bits = build.PROFILE_BITS
        loaded = sum(1 << bits[n] for n in ("simpleiap", "albumyear", "sysinfo", "lba48"))
        installed = sum(1 << bits[n] for n in ("simpleiap", "albumyear", "sysinfo", "clock24"))
        info = flash.bluewheel_fields({"Bluewheel": f"v0.9.0+{loaded}+dev-1a2b3c4",
                                       "BluewheelInstalled": str(installed)})
        self.assertEqual(info["BluewheelProfile"], "albumyear+lba48+simpleiap+sysinfo")
        self.assertEqual(info["BluewheelVersion"], "v0.9.0+dev-1a2b3c4")
        self.assertEqual(flash.plugins_report(info),
                         "plugins on the iPod: albumyear+clock24+simpleiap+sysinfo "
                         "(not loaded: clock24)")
        # Everything loaded; a build without the plugin's second key; a key that is no number.
        info = flash.bluewheel_fields({"Bluewheel": f"v0.9.0+{installed}",
                                       "BluewheelInstalled": str(installed)})
        self.assertEqual(flash.plugins_report(info),
                         "plugins on the iPod: albumyear+clock24+simpleiap+sysinfo")
        self.assertIsNone(flash.plugins_report(flash.bluewheel_fields({"Bluewheel": "v0.8.1+318"})))
        self.assertIsNone(flash.plugins_report(
            flash.bluewheel_fields({"Bluewheel": "v0.9.0+256", "BluewheelInstalled": "x"})))

    def test_failed_plugins(self):
        import flash
        bits = build.PROFILE_BITS
        info = flash.bluewheel_fields({
            "Bluewheel": "v0.9.0+256", "BluewheelInstalled": "272",
            "BluewheelFailed": f"{bits['clicker']}:init,{bits['formats']}d:ready,"
                               f"{bits['waveform']}:refused-12,unknown,later:news"})
        self.assertEqual(flash.plugins_report(info).splitlines()[1:], [
            "the last start failed in clicker, as it started",
            "the last start failed in formats's debug file, once all were loaded",
            "waveform was not loaded (reason 12)",
            "the last start failed, no plugin to name", "later:news"])

    def test_the_base_reports_what_it_has_built_in(self):
        self.assertEqual(build.base_features("base"), 0)
        self.assertEqual(build.base_features("base+lba48"), 1 << build.PROFILE_BITS["lba48"])
        self.assertEqual(build.base_features("base+lba48+debug"),
                         1 << build.PROFILE_BITS["lba48"] | 1 << build.PROFILE_BITS["debug"])


if __name__ == "__main__":
    unittest.main()
