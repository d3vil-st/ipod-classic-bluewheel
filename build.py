#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a patched firmware bundle (MSE) for the freeboot iPod Classic, or a
patched osos image for the iPod Video (firmware 1.3).

    python3 build.py bt --fw 2.0.4 --inputs <dir>
    python3 build.py bt --fw 1.1.2 --inputs <dir> --inputs <2.0.4 dir> --with lba48
    python3 build.py core --fw 1.3 --debug

--inputs directories are searched (by size and SHA-256) for the stock MSE
and the plaintext osos.bin pinned in firmware/<fw>/firmware.json; see
prepare.py. The result is build/<fw>/<profile>/firmware-<profile>.mse, which
`python3 flash.py <profile>` writes to the device over its own USB mass
storage. --debug adds the developer pages (Settings > CFW Info, Bluetooth >
Debug) and writes <profile>+debug instead.

    python3 build.py base --fw 2.0.4 --without-firmware
    python3 build.py --describe-stock

--without-firmware writes only the recipe installers apply (--emit-recipe
--recipe-only), from firmware/<fw>/stock.json instead of the firmware;
--describe-stock writes stock.json from the firmware (toolkit/stock.py).

    python3 build.py base --fw 2.0.4 --plugins all
    python3 build.py base --fw 1.1.2 --with lba48 --plugins plugins,sysinfo,bt --plugins-off clicker

The plugins' base (the Classic): the framework and a loader, and the features
as files of their own on the rsrc volume (PLUGINS, toolkit/plugin.py,
src/core/plugin.h); --plugins puts them there, --plugins-off switched off. A
base's recipe lists every plugin as a blob for an installer to choose from.

1.3 (iPod Video 5G/5.5G) needs only the stock osos
image from the iPod's firmware partition (pinned the same way) and writes
build/1.3/<profile>/osos.bin, which flash.py --fw 1.3 puts into the
firmware partition. core, clicker, sysinfo and bt (with full = clicker + bt)
so far; --debug adds Settings > CFW Info and Bluetooth > Debug / Log, --demo the
pretend module. --emit-recipe / --without-firmware write the
recipe installers replay on Apple's own 1.3 osos and rsrc (the IPSW holds
both; toolkit/recipe.py emit_pp), for the 1.3 feature sets (PP_FEATURES).
"""

import argparse
import functools
import hashlib
import os
import json
import re
import struct
import subprocess
import sys
from pathlib import Path

from toolkit import (bundle, compile, glyphs, image, lba48, menus, pp502x, pp_menus, pp_rating,
                     pp_statusbar, stock)
from toolkit import plugin as plugin_file
from toolkit import cache
from toolkit import goldens as goldens_file
from toolkit import recipe as recipe_emit
from toolkit import version as bw_version

ROOT = Path(__file__).resolve().parent
SRC = ROOT / "src"
CLASSIC = ("2.0.4", "2.0.5", "1.1.2")
FIRMWARES = (*CLASSIC, "1.3")
# Bluetooth's signal meter: the CJK fonts get its glyphs where the font
# preflight hook (OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL) hands them our screens.
SIGNAL_METER_FIRMWARES = CLASSIC
FRAMEWORK = ["core/irq.c", "core/bank.c", "core/resources.c", "core/settings.S",
             "core/settings.c"]
# The iPod Video's framework (src/pp/): another UI, so other sources; a
# profile lists them as `pp_sources`, and its menus (src/ui/*.ui, the
# Classic's) as `pp_ui`, made into pages by toolkit/pp_menus.py. --debug adds
# pp/info.c (CFW Info, a text page); pages bring pp/screens.c.
PP_FRAMEWORK = ["pp/lookup.S", "pp/lookup.c", "pp/settings.c"]
# CFW_EXTRA on 1.3 when a build has pages (pp_ui, or --debug's CFW Info):
# the page engine, which publishes itself to the payload's hooks.
PP_EXTRA = ["pp/extra_entry.S", "pp/extra.c", "pp/screens.c"]

# The additional formats on the Classic: the DSP driver's hooks, the audio sources, the Vorbis setup reader.
FORMATS_SOURCES = ["formats/formats.c", "formats/codecs.c", "formats/source_flac.c", "formats/source_ogg.c", "formats/vorbis_setup.c"]
FORMATS_PROGRAMS = ["flac", "opus", "vorbis"]        # the DSP programs (toolkit/sm1/programs)

# One profile per build. Sources link in basename order; hook files carry
# only build-time records. high_sources (high=True only) link whole into the
# high section above Apple's BSS instead of the dead zone, .bss included.
PROFILES = {
    # Framework plus the CFW Info page.
    "core": dict(sources=FRAMEWORK + ["core/ui.c"], firmwares=FIRMWARES,
                 pp_sources=PP_FRAMEWORK),
    # The base of a firmware with plugins: the framework and the plugin loader
    # (src/core/plugins.c), no feature of its own. Features come as files on
    # the rsrc volume (PLUGINS, --plugins), loaded at boot from plugins/;
    # with none it runs as stock.
    # Its menus' resources come with the plugins (core/plugin_ui.c in place of
    # the framework's core/resources.c).
    "base": dict(sources=["core/irq.c", "core/bank.c", "core/settings.S",
                          "core/plugin_settings.c", "core/plugin_shared.c", "core/plugin_ui.c",
                          "core/plugin_log.c",
                          "core/plugins.c", "core/plugin_cache.S"],
                 defines=["CFW_PLUGINS"], firmwares=list(CLASSIC)),
    # Bluetooth (FSC-BT1036 on the dock UART, audio over I2S). The dead-zone
    # payload holds the framework, the menus and the CFW_EXTRA loader; the
    # Bluetooth code itself is CFW_EXTRA.BIN on the rsrc volume, loaded at
    # boot into RAM the heap push frees. Carries the resampler lock, gated
    # on an active Bluetooth link, and deep sleep 10 minutes after light sleep
    # instead of 30 while Bluetooth is on (CFW_FEATURE_BT_DEEP_SLEEP, the Classic).
    # On 1.3: the Classic's worker
    # (src/bt over src/pp/osos.h) and its Bluetooth menu (bluetooth.ui as
    # pages) in CFW_EXTRA with the page engine and the dock UART driver
    # (pp/uart.c); the payload keeps the hooks, the loader, the SER0
    # interrupt hook (ser0.c), the database-loaded signal and the sleep hook.
    "bt": dict(
        firmwares=FIRMWARES,
        pp_sources=PP_FRAMEWORK + ["pp/ser0.c", "pp/database.c", "pp/sleep.c",
                                   "pp/resampler.c"],
        pp_defines=["CFW_FEATURE_BT", "CFW_FEATURE_RESAMPLER_LOCK",
                    "CFW_FEATURE_RESAMPLER_LOCK_BT_GATED"],
        pp_ui=["bluetooth.ui"],
        pp_extra=PP_EXTRA + ["core/irq.c", "pp/osos13.c", "pp/uart.c", "bt/bt.c",
                             "bt/bt_menu.c", "bt/bt_devices.c", "bt/bt_power.c",
                             "bt/bt_debug.c"],
        sources=FRAMEWORK + ["bt/deep_sleep.c", "bt/disk_mode.c", "core/statusbar.c",
                             "features/resampler_lock.c"],
        ui=["bluetooth.ui"],
        hooks=["bt/bt_hooks.c"],
        high=True,
        defines=["CFW_HEAP_PUSH_ONLY", "CFW_LOAD_EXTRA", "CFW_FEATURE_RESAMPLER_LOCK",
                 "CFW_FEATURE_RESAMPLER_LOCK_BT_GATED", "CFW_FEATURE_BT_STATUSBAR",
                 "CFW_FEATURE_BT_DEEP_SLEEP"],
        extra=["bt/extra_entry.S", "bt/extra_main.c", "bt/bt.c", "bt/bt_menu.c",
               "bt/bt_devices.c", "bt/bt_power.c", "bt/bt_debug.c",
               "bt/bt_uart.c", "core/ui.c", "core/irq.c"],
    ),
    # "{Year} - {Album}" in album lists and "{Album} ({Year})" on Now Playing.
    "albumyear": dict(
        sources=FRAMEWORK + ["core/ui.c", "features/album_year.c",
                             "features/now_playing_year.c"],
        hooks=["features/album_year_hooks.c"],
        firmwares=FIRMWARES,
        pp_sources=PP_FRAMEWORK + ["pp/album_year.c"],
    ),
    # Settings > Clicker cycles Off / Speaker / Headphones / Both (1.3: src/pp/clicker.c).
    "clicker": dict(sources=FRAMEWORK + ["core/ui.c", "features/clicker.c"],
                    defines=["CFW_FEATURE_CLICKER"], firmwares=FIRMWARES,
                    pp_sources=PP_FRAMEWORK + ["pp/clicker.c"],
                    pp_defines=["CFW_FEATURE_CLICKER"]),
    # Every track plays out at 44.1 kHz through OSOS's own resampler.
    "resampler": dict(sources=FRAMEWORK + ["core/ui.c", "features/resampler_lock.c"],
                      defines=["CFW_FEATURE_RESAMPLER_LOCK"]),
    # The Now Playing idle clock follows Settings > Date & Time > 24 Hour Clock.
    "clock24": dict(sources=FRAMEWORK + ["core/ui.c", "features/clock24.c"],
                    firmwares=CLASSIC),
    # SysInfoExtended (the device-info plist a PC reads over USB) names the
    # build: a Bluewheel key, its version and its features as a bitmask
    # (PROFILE_BITS; src/features/sysinfo.c, the same source on 1.3). Opt-in:
    # not in full.
    "sysinfo": dict(sources=FRAMEWORK + ["features/sysinfo.c"], defines=["CFW_FEATURE_SYSINFO"],
                    firmwares=FIRMWARES, pp_sources=PP_FRAMEWORK + ["features/sysinfo.c"],
                    pp_defines=["CFW_FEATURE_SYSINFO"]),
    # USB DAC: Audio in Settings > USB Mode turns the accessory
    # configuration's USB Audio microphone into a headphone output. PCM from
    # the host arrives on an iso OUT endpoint that src/features/usb_dac.c runs
    # itself (the DWC interrupt wrapper). 2.0.4 only; opt-in while it is a
    # proof of concept.
    "usbdac": dict(sources=FRAMEWORK + ["core/ui.c"],
                   high_sources=["features/usb_dac.c"],
                   hooks=["features/usb_dac_hooks.c"],
                   ui=["usb_dac.ui", "usb_dac_screen.ui"],
                   high=True,
                   defines=["CFW_HEAP_PUSH_ONLY", "CFW_FEATURE_USBDAC"],
                   firmwares=list(CLASSIC)),
    # Simple iAP: NOPs three branches at the head of the Extended Interface
    # (0x04) command dispatcher so the iPod runs library browse / Now Playing
    # for any host or accessory. No payload code, no menu.
    "simpleiap": dict(sources=FRAMEWORK + ["features/simple_iap.c"],
                      defines=["CFW_FEATURE_SIMPLEIAP"], firmwares=list(CLASSIC)),
    # Stock 1.1.2 plus the LBA48 disk patch, no payload.
    "lba": dict(sources=None, firmwares=["1.1.2"], addons=["lba48"]),
    # Additional formats. On the Classic (src/formats/): FLAC, Ogg Opus and Ogg Vorbis tracks get audio sources of
    # their own and are decoded by programs of ours on the audio DSP - the sources, the Vorbis setup reader, the
    # DSP programs (made by their generators in toolkit/sm1 and built in). On 1.3: FLAC
    # (Rockbox's libffmpegFLAC, src/flac/) - ".flac" tracks are WAV tracks whose file reads decode: the decoder in
    # CFW_EXTRA, the payload's hooks on the type, the info filler and FSbuf's open.
    "formats": dict(
        sources=FRAMEWORK + ["core/ui.c"],
        high_sources=FORMATS_SOURCES,
        dsp_programs=FORMATS_PROGRAMS,
        hooks=["formats/formats_hooks.c"],
        high=True,
        defines=["CFW_HEAP_PUSH_ONLY", "CFW_FEATURE_FORMATS"],
        firmwares=FIRMWARES,
        pp_sources=PP_FRAMEWORK + ["pp/flac_hooks.c"],
        pp_defines=["CFW_FEATURE_FLAC"],
        pp_extra=PP_EXTRA + ["pp/flac_media.c", "pp/flac_forward.S", "flac/flac.c",
                             "flac/flac_decoder.c", "flac/flac_arm.S"],
    ),
    # Now Playing's position bar as a music track's loudness waveform, from the iPod's WaveformDB
    # (iPod_Control/Waveforms/WaveformDB: an index by iTunesDB id and NTWV records): src/features/waveform.c. The cache of waveforms is in the high section. In full, not in default.
    "waveform": dict(sources=FRAMEWORK + ["core/ui.c"],
                     high_sources=["features/waveform.c", "features/wavelearn.c"],
                     hooks=["features/waveform_hooks.c"],
                     high=True,
                     defines=["CFW_HEAP_PUSH_ONLY", "CFW_FEATURE_WAVEFORM"],
                     firmwares=list(CLASSIC)),
    # Now Playing on 1.3 shows the track's rating under the album, as the
    # Classic's does: copies of the
    # song-line Views with five star slots under the album, which the
    # payload's lookup fills with our blue star (toolkit/pp_rating.py). 1.3
    # only (the Classic shows it already), opt-in (FEATURE_OPT_IN); recipes
    # carry the View copies (toolkit/recipe.py now_playing_rating).
    "rating": dict(sources=None, firmwares=["1.3"],
                   pp_sources=PP_FRAMEWORK + ["pp/rating.c"],
                   pp_defines=["CFW_FEATURE_RATING"], pp_views=["rating"]),
    # Now Playing's Select cycle without the album art page and the lyrics
    # (1.3: the UI script's tests, src/pp/now_playing.c).
    "nowplaying": dict(sources=None, firmwares=["1.3"],
                       pp_sources=PP_FRAMEWORK + ["pp/now_playing.c"]),
    # Everything the firmware supports in one bundle: core framework, Bluetooth
    # (CFW_EXTRA) with its status-bar icon and the BLE companion, the resampler
    # lock (BT-gated), Album Year, Clicker, the additional formats, the 24-hour idle
    # clock, the USB DAC, Simple iAP, the waveform seek bar and on 1.1.2 the LBA48 patch. Needs the high section for its
    # menu resources and the formats' decoders. On 1.3: everything its port offers,
    # the opt-ins included (compose(["albumyear", "bt", "clicker", "formats",
    # "nowplaying", "rating", "sysinfo"], "1.3"); FULL_OPT_IN).
    "full": dict(
        firmwares=FIRMWARES,
        pp_sources=PP_FRAMEWORK + ["pp/album_year.c", "pp/ser0.c", "pp/database.c", "pp/sleep.c",
                                   "pp/clicker.c", "pp/flac_hooks.c", "pp/rating.c",
                                   "pp/now_playing.c", "pp/resampler.c", "features/sysinfo.c"],
        pp_defines=["CFW_FEATURE_BT", "CFW_FEATURE_CLICKER", "CFW_FEATURE_FLAC",
                    "CFW_FEATURE_RATING", "CFW_FEATURE_SYSINFO", "CFW_FEATURE_RESAMPLER_LOCK",
                    "CFW_FEATURE_RESAMPLER_LOCK_BT_GATED"],
        pp_ui=["bluetooth.ui"],
        pp_views=["rating"],
        pp_extra=PP_EXTRA + ["core/irq.c", "pp/osos13.c", "pp/uart.c", "bt/bt.c",
                             "bt/bt_menu.c", "bt/bt_devices.c", "bt/bt_power.c",
                             "bt/bt_debug.c", "pp/flac_media.c", "pp/flac_forward.S",
                             "flac/flac.c", "flac/flac_decoder.c", "flac/flac_arm.S"],
        sources=FRAMEWORK + ["bt/deep_sleep.c", "bt/disk_mode.c", "core/statusbar.c", "core/ui.c",
                             "features/album_year.c", "features/clicker.c",
                             "features/now_playing_year.c", "features/resampler_lock.c",
                             "features/simple_iap.c"],
        high_sources=[*FORMATS_SOURCES, "features/usb_dac.c", "features/waveform.c", "features/wavelearn.c"],
        dsp_programs=FORMATS_PROGRAMS,
        ui=["bluetooth.ui", "usb_dac.ui", "usb_dac_screen.ui"],
        hooks=["bt/bt_hooks.c", "features/album_year_hooks.c", "formats/formats_hooks.c",
               "features/usb_dac_hooks.c", "features/waveform_hooks.c"],
        defines=["CFW_HEAP_PUSH_ONLY", "CFW_LOAD_EXTRA", "CFW_FEATURE_RESAMPLER_LOCK",
                 "CFW_FEATURE_RESAMPLER_LOCK_BT_GATED", "CFW_FEATURE_CLICKER",
                 "CFW_FEATURE_BT_STATUSBAR", "CFW_FEATURE_BT_DEEP_SLEEP",
                 "CFW_FEATURE_USBDAC", "CFW_FEATURE_SIMPLEIAP", "CFW_FEATURE_FORMATS",
                 "CFW_FEATURE_WAVEFORM"],
        extra=["bt/extra_entry.S", "bt/extra_main.c", "bt/bt.c", "bt/bt_menu.c",
               "bt/bt_devices.c", "bt/bt_power.c", "bt/bt_debug.c",
               "bt/bt_uart.c", "core/ui.c", "core/irq.c"],
        firmware_addons={"1.1.2": ["lba48"]},
        firmware_sources={"2.0.4": ["features/clock24.c"], "2.0.5": ["features/clock24.c"],
                          "1.1.2": ["features/clock24.c"]},
        ble=list(CLASSIC),  # the BLE companion, as in `ble`
        high=True,
    ),
}

# bt plus the BLE companion (companion_ble.py),
# also in full:
# Bluetooth > Settings > Enable BLE turns on the module's GATT server (profile
# 322) for a phone: Now Playing, playback and volume control, status. Off by
# default; anyone in range can connect while it is on. Both Classic firmwares
# (the player bindings; 1.1.2's since 2026-11-09): `ble` lists the firmwares
# that get it.
PROFILES["ble"] = dict(PROFILES["bt"], firmwares=list(CLASSIC), ble=list(CLASSIC))
ADDONS = {"lba48": "1.1.2"}

# What each profile gives the user, one line each, for installers that let
# them choose (wheelhouse shows it; --emit-recipe writes it to recipe.json).
DESCRIPTIONS = {
    "core": "The custom-firmware framework alone, with no features: a base to check the "
            "iPod boots custom firmware.",
    "base": "The base for plugins: the custom-firmware framework and the loader of the features "
            "kept as files on the iPod (plugins), none built in.",
    "bt": "Bluetooth audio through an FSC-BT1036 module fitted to the dock connector, with a "
          "status-bar icon; on the iPod Classic also the 44.1 kHz resampler lock while connected "
          "and quicker deep sleep.",
    "ble": "Bluetooth (as bt) plus the BLE companion: a phone can show Now Playing and control "
           "playback and volume.",
    "albumyear": "Album lists read \"{Year} - {Album}\" and Now Playing \"{Album} ({Year})\".",
    "clicker": "Settings > Clicker: the click wheel's click on the speaker, the headphones, "
               "both, or off.",
    "resampler": "Every track plays out at 44.1 kHz through the iPod's own resampler.",
    "clock24": "The Now Playing idle clock follows Settings > Date & Time > 24 Hour Clock.",
    "rating": "Now Playing shows the track's rating under the album, as on the iPod Classic "
              "(iPod Video).",
    "nowplaying": "Select on Now Playing cycles the scrubber, seeking and the rating, without "
                  "the album art page and the lyrics (iPod Video).",
    "full": "Everything for this firmware: Bluetooth with the BLE companion, Album "
            "Year, Clicker, the resampler lock, the additional formats (FLAC, Opus, Vorbis), the 24-hour idle clock, the USB DAC, "
            "Simple iAP, the waveform seek bar and disks above 128 GiB (1.1.2); on the iPod Video (1.3): Bluetooth with the resampler lock, Album "
            "Year, Clicker, FLAC, the rating on Now Playing, a simpler Now Playing and the "
            "build name for the computer.",
    "default": "A lean build for the Classic: Bluetooth (no BLE companion), Clicker, the "
               "24-hour idle clock and, on 1.1.2, disks above 128 GiB -- `full` without the "
               "BLE companion, Album Year, the USB DAC, the additional formats, Simple iAP or the waveform "
               "seek bar.",
    "lba": "Stock firmware plus support for disks above 128 GiB (1.1.2).",
    "usbdac": "Settings > USB Mode, Audio: the iPod is a USB sound card for a computer, which "
              "plays through its headphone output, with the volume shared both ways, mute, and "
              "Play/Pause, Next and Previous as the computer's media keys.",
    "sysinfo": "The iPod tells a connected computer which build it runs: its device-info "
               "plist (SysInfoExtended) gets a Bluewheel key with the build's version and "
               "features, so an installer can tell whether an update is available.",
    "formats": "FLAC, Ogg Opus and Ogg Vorbis tracks play like the formats the iPod "
               "already knows, decoded on its audio DSP. On the iPod Video: FLAC.",
    "waveform": "Now Playing's position bar shows a music track's waveform, blue up to the playhead, when the track "
                "has a waveform in the iPod's WaveformDB (written by the tools that fill the iPod); "
                "a music track without one learns it from its own playback and has it from the next time on. "
                "Other tracks keep the stock bar.",
    "simpleiap": "The iPod answers iAP Extended Interface commands (library browse and Now "
                 "Playing) for any host or accessory, not only ones that complete the iAP "
                 "identification handshake. Over USB the host must select the accessory "
                 "configuration.",
}
# What --debug / --bt-log / --demo add to a profile's description.
VARIANT_NOTES = {
    "debug": "Developer build: adds Settings > CFW Info and the Bluetooth Debug and Log pages.",
    "btlog": "Also saves the Bluetooth log to the iPod's disk every few seconds.",
    "demo": "Demo: a pretend Bluetooth module stands in for the real one, so the whole "
            "Bluetooth workflow works with no module fitted (nothing is sent over the dock "
            "connector).",
}


def describe(base, args):
    """A profile's description (base) plus a note per variant flag."""
    notes = [base]
    notes += [VARIANT_NOTES[flag] for flag, on in
              (("debug", args.debug), ("btlog", args.bt_log),
               ("demo", args.demo)) if on]
    return " ".join(notes)


missing = sorted(set(PROFILES) - set(DESCRIPTIONS))
if missing:
    raise SystemExit(f"build.py: no DESCRIPTIONS entry for {missing}")

# Features an installer combines freely on the Classic firmwares. Each one
# is the profile of the same name (lba48: the --with addon); a set of them
# merges into one profile (compose): the union of their sources, menus,
# hooks and defines. `full` is the union of them all, so every set fits.
# A set is named by its features in alphabetical order joined by "+"
# ("albumyear+bt+clicker"); the empty set is core.
FEATURES = ("bt", "ble", "formats", "albumyear", "clicker", "clock24", "resampler", "lba48",
            "sysinfo", "rating", "nowplaying", "usbdac", "simpleiap", "waveform")
FEATURE_TITLES = {
    "bt": "Bluetooth audio",
    "ble": "Bluetooth audio + phone companion",
    "formats": "FLAC, Opus, Vorbis",
    "albumyear": "Album Year",
    "clicker": "Clicker",
    "clock24": "24-hour idle clock",
    "resampler": "Resampler lock",
    "lba48": "Disks above 128 GiB",
    "sysinfo": "Build name for the computer",
    "rating": "Rating on Now Playing",
    "nowplaying": "Simpler Now Playing",
    "usbdac": "USB DAC",
    "simpleiap": "Simple iAP",
    "waveform": "Waveform seek bar",
}
FEATURE_DESCRIPTIONS = dict(
    {f: DESCRIPTIONS[f] for f in FEATURES if f in DESCRIPTIONS},
    lba48="Disks above 128 GiB (an iFlash or SSD upgrade): 1.1.2's disk driver gets 2.0.4's "
          "48-bit addressing.",
)
# At most one feature of a group.
FEATURE_GROUPS = {"bluetooth": ("bt", "ble")}
# Left out when any of these is chosen: Bluetooth carries the resampler
# lock itself, gated on an active link.
FEATURE_EXCLUDES = {"resampler": ("bt", "ble")}
# Opt-in: never part of full (the presets), only chosen on their own.
FEATURE_OPT_IN = ("sysinfo", "rating")
# ...except where full is everything the firmware offers: on 1.3 (the iPod
# Video port), full is every feature of PP_FEATURES.
FULL_OPT_IN = {"1.3": ("sysinfo", "rating")}
# Build variants an installer offers, and the features they need.
FEATURE_VARIANTS = {"demo": ("bt", "ble")}
# What else a build's name can carry after its features (--high, --debug,
# --bt-log; demo is a variant above), in the name's order.
NAME_FLAGS = ("high", "debug", "btlog")

# sysinfo's Bluewheel key carries the build's name as a bitmask, one bit per
# part of the name: its features, then the variant and flags. Installers
# decode it with features.json, which lists each one's bit. The table is
# append-only: a bit is never reused or renumbered, even when its feature
# goes away (an iPod may still run a build that reports it); a new feature
# takes the next free bit. The bit number, not the list order, is the
# contract.
PROFILE_BITS = {
    "bt": 0, "ble": 1, "formats": 2, "albumyear": 3, "clicker": 4, "clock24": 5,
    "resampler": 6, "lba48": 7, "sysinfo": 8,
    "high": 9, "debug": 10, "btlog": 11, "demo": 12, "rating": 13,
    "nowplaying": 14, "usbdac": 15, "simpleiap": 16, "waveform": 17, "plugins": 18,
    "remote": 19, "usbmode": 20, "statusbar": 21, "battery": 22, "badge": 23,
}
# Bits of plugins that are no feature of the old builds (PLUGINS): installers
# decode them like the flags.
PLUGIN_NOTES = {
    "badge": "Now Playing shows what the track is, under its place in the list: its format, and the "
             "bits and sample rate of a lossless track or the bit rate of another.",
    "battery": "The status bar's battery has its percent in it, as on iOS, in the stock colours, with "
               "a bolt on external power.",
    "plugins": "Settings > Plugins: the plugins on the iPod, each switched on or off for the "
               "next start. It always loads, also after a start a plugin broke.",
    "remote": "The iPod's screen and buttons for a connected computer (remote.py), over a USB "
              "interface of its own in place of the disk: the Screen Sharing mode of Settings > "
              "USB Mode.",
    "statusbar": "The plugins' icons in the status bar (Bluetooth, Screen Sharing). On the iPod "
                 "with those plugins.",
    "usbmode": "Settings > USB Mode: what the iPod is for a computer, Disk or a mode of a loaded "
               "plugin (Audio: usbdac, Screen Sharing: remote). On the iPod with those plugins.",
}
# Bits 0..30, so the mask stays a positive 32-bit int.
missing = sorted({*FEATURES, *FEATURE_VARIANTS, *NAME_FLAGS} - set(PROFILE_BITS))
if (missing or len(set(PROFILE_BITS.values())) != len(PROFILE_BITS)
        or not all(0 <= bit <= 30 for bit in PROFILE_BITS.values())):
    raise SystemExit(f"build.py: PROFILE_BITS needs one distinct bit of 0..30 each "
                     f"(missing {missing})")
FLAG_NOTES = dict({f: VARIANT_NOTES[f] for f in NAME_FLAGS if f in VARIANT_NOTES},
                  high="The high section and the heap push (--high), with no feature of its "
                       "own that needs them.")


def profile_mask(name):
    """A build name ("clicker+sysinfo", "bt+sysinfo+debug+demo") as
    the bitmask of sysinfo's Bluewheel key; None when a part has no bit."""
    parts = name.split("+")
    if not all(part in PROFILE_BITS for part in parts):
        return None
    return sum(1 << PROFILE_BITS[part] for part in set(parts))


def profile_name(mask):
    """profile_mask's inverse, as installers decode it: the features in
    alphabetical order, then the flags and variants in bit order ("core" for
    no feature); None when a bit is not in PROFILE_BITS (a newer build)."""
    names = {bit: name for name, bit in PROFILE_BITS.items()}
    bits = [bit for bit in range(mask.bit_length()) if mask >> bit & 1]
    if not all(bit in names for bit in bits):
        return None
    features = sorted(names[b] for b in bits if names[b] in FEATURES)
    rest = [names[b] for b in bits if names[b] not in FEATURES]
    return "+".join([*features, *rest] if features else ["core", *rest])


# The features the iPod Video port has as on the Classic, per firmware: installers offer these there. 1.3's `bt` is the
# Classic's Bluetooth (worker and menu); `ble` stays the Classic's. `full` there is
# everything listed here, the opt-ins (FULL_OPT_IN) included. `formats` (FLAC there) decodes in
# CFW_EXTRA behind the file reads of a WAV track, a feature to choose as on the Classic.
PP_FEATURES = {"1.3": ("albumyear", "bt", "clicker", "formats", "sysinfo", "rating", "nowplaying")}
# Every firmware installers combine features on.
FEATURE_FIRMWARES = (*CLASSIC, *PP_FEATURES)


def feature_firmwares(feature):
    if feature == "lba48":
        return (ADDONS["lba48"],)
    return (tuple(fw for fw in PROFILES[feature].get("firmwares", CLASSIC) if fw in CLASSIC)
            + tuple(fw for fw, features in PP_FEATURES.items() if feature in features))


def valid_features(features, fw):
    """Why a set of features can't be built for fw, or None."""
    for f in features:
        if f not in FEATURES:
            return f"unknown feature {f}"
        if fw not in feature_firmwares(f):
            return f"{f} is not available on {fw}"
    for group, members in FEATURE_GROUPS.items():
        if len(set(members) & set(features)) > 1:
            return f"at most one of {', '.join(members)}"
    for f, others in FEATURE_EXCLUDES.items():
        if f in features and set(others) & set(features):
            return f"{f} comes with {' / '.join(others)} already"
    return None


def feature_set_name(features):
    return "+".join(sorted(features)) or "core"


def feature_sets(fw):
    """Every valid set of features on fw, smallest first."""
    from itertools import combinations
    available = [f for f in FEATURES if fw in feature_firmwares(f)]
    for size in range(len(available) + 1):
        for combo in combinations(available, size):
            if valid_features(combo, fw) is None:
                yield tuple(sorted(combo))


def release_sets():
    """What a release builds and pins, and installers offer, as <fw>/<name>
    (--list-sets): on the Classic the plugins' base, alone and with each addon
    of its firmware (its recipe lists every plugin); on the iPod Video, which
    has no plugins, every feature set. Each with its +demo variant."""
    names = []
    for fw in PROFILES["base"]["firmwares"]:
        for addons in ([], *([a] for a, only in ADDONS.items() if only == fw)):
            name = "+".join(["base", *addons])
            names += [f"{fw}/{name}", f"{fw}/{name}+demo"]
    for fw in PP_FEATURES:
        for features in feature_sets(fw):
            name = feature_set_name(features)
            names.append(f"{fw}/{name}")
            if any(set(needs) & set(features) for needs in FEATURE_VARIANTS.values()):
                names.append(f"{fw}/{name}+demo")
    return names


def compose(features, fw):
    """The profile for a set of features on fw: the union of the features'
    own profiles, in full's order where order matters (hooks)."""
    features = set(features)
    parts = [PROFILES[f] for f in sorted(features - {"lba48"})]
    if fw not in CLASSIC:
        return compose_pp(parts, fw)
    if not parts:
        profile = {k: v for k, v in PROFILES["core"].items() if not k.startswith("pp_")}
    else:
        full = PROFILES["full"]

        def union(key, order=()):
            items = []
            for part in parts:
                for item in part.get(key) or []:
                    if item not in items:
                        items.append(item)
            rank = {item: i for i, item in enumerate(order)}
            return sorted(items, key=lambda item: rank.get(item, len(rank)))

        profile = {
            "sources": union("sources", full["sources"] + full["firmware_sources"].get(fw, [])),
            "ui": union("ui", full["ui"]),
            "hooks": union("hooks", full["hooks"]),
            "defines": union("defines", full["defines"]),
            "high_sources": union("high_sources", full["high_sources"]),
            "high": any(part.get("high") for part in parts),
            "ble": [fw] if "ble" in features else [],
            "dsp_programs": union("dsp_programs"),
        }
        extra = [part["extra"] for part in parts if "extra" in part]
        if extra:
            profile["extra"] = extra[0]
    profile["firmwares"] = [fw]
    if "lba48" in features:
        profile["addons"] = ["lba48"]
    return profile


def compose_pp(parts, fw):
    """compose for the iPod Video: the union of the parts' pp_ keys (the
    framework first; CFW_EXTRA's sources in the parts' order, so the entry
    stub stays first), core's for none."""
    parts = parts or [PROFILES["core"]]

    def union(key):
        items = []
        for part in parts:
            for item in part.get(key) or []:
                if item not in items:
                    items.append(item)
        return items

    profile = {key: union(key) for key in ("pp_sources", "pp_defines", "pp_ui", "pp_views")}
    profile["pp_sources"] = PP_FRAMEWORK + [s for s in profile["pp_sources"]
                                            if s not in PP_FRAMEWORK]
    if union("pp_extra"):
        profile["pp_extra"] = union("pp_extra")
    profile.update(sources=PROFILES["core"]["sources"], firmwares=[fw])
    return profile


def full_preset(fw):
    """The features `full` is on fw: the largest valid set without the
    opt-ins (but those FULL_OPT_IN has for fw), ble over bt."""
    left_out = set(FEATURE_OPT_IN) - set(FULL_OPT_IN.get(fw, ()))
    return max((s for s in feature_sets(fw) if not set(s) & left_out),
               key=lambda s: (len(s), "ble" in s))


# The `default` preset (the Classic firmwares): `full` with plain Bluetooth
# instead of the BLE companion, and without Album Year, the USB DAC, the additional formats,
# Simple iAP or the waveform seek bar (only in full) -- a lean Bluetooth build. It stays a valid feature
# set (bt in, so the resampler lock stays out).
DEFAULT_DROP = ("ble", "albumyear", "usbdac", "formats", "simpleiap", "waveform")


def default_preset(fw):
    """The features the `default` preset is on fw (Classic only)."""
    if fw not in CLASSIC:
        raise ValueError(f"the 'default' preset is for the Classic firmwares, not {fw}")
    features = tuple(sorted((set(full_preset(fw)) - set(DEFAULT_DROP)) | {"bt"}))
    why = valid_features(features, fw)
    if why:
        raise SystemExit(f"build.py: the 'default' preset for {fw} is invalid: {why}")
    return features


def features_manifest():
    """What installers need to offer the features (build.py --features-json)."""
    full = {fw: full_preset(fw) for fw in FEATURE_FIRMWARES}
    return {
        "schema": "bluewheel-features-v1",
        "features": [{"name": f, "title": FEATURE_TITLES[f], "description": FEATURE_DESCRIPTIONS[f],
                      "firmwares": list(feature_firmwares(f)), "bit": PROFILE_BITS[f]}
                     for f in FEATURES],
        "groups": {g: list(m) for g, m in FEATURE_GROUPS.items()},
        "excludes": {f: list(o) for f, o in FEATURE_EXCLUDES.items()},
        "variants": {v: {"description": VARIANT_NOTES[v], "needs_any": list(n),
                         "bit": PROFILE_BITS[v]}
                     for v, n in FEATURE_VARIANTS.items()},
        # Name parts that are neither (developer builds), for decoding
        # the bitmask in sysinfo's Bluewheel key; installers don't offer them.
        "flags": {f: {"description": {**FLAG_NOTES, **PLUGIN_NOTES}[f], "bit": PROFILE_BITS[f]}
                  for f in (*NAME_FLAGS, *PLUGIN_NOTES)},
        "presets": {"full": {fw: list(s) for fw, s in full.items()},
                    "default": {fw: list(default_preset(fw)) for fw in CLASSIC}},
    }


def resolve_profile(name, fw):
    """A profile named on the command line: one of PROFILES, or a set of
    features joined by "+". Returns (canonical name, profile, description)."""
    if name in PROFILES:
        return name, PROFILES[name], DESCRIPTIONS[name]
    if name == "default":  # a preset, like full: composed from default_preset(fw)
        features = default_preset(fw)
        return name, compose(features, fw), DESCRIPTIONS["default"]
    features = tuple(sorted(name.split("+")))
    why = valid_features(features, fw)
    if why:
        raise ValueError(f"{name}: {why} (profiles: {', '.join(PROFILES)}; features: "
                         f"{', '.join(FEATURES)})")
    canonical = feature_set_name(features)
    if canonical in PROFILES:
        return canonical, PROFILES[canonical], DESCRIPTIONS[canonical]
    return canonical, compose(features, fw), " ".join(FEATURE_DESCRIPTIONS[f] for f in FEATURES
                                                      if f in features)
# Plugins: features built as files of their own (toolkit/plugin.py), which the
# `base` profile's loader reads from the rsrc volume at boot, in this order.
# One build of each per firmware, whatever else is on the iPod: `base
# --plugins a,b` puts the chosen ones into the bundle's plugins/, and so does
# --plugins-off, which also switches them off in the bundle's store (kept on
# the iPod, not loaded: src/core/plugin.h). A plugin's id is its feature's bit
# (PROFILE_BITS). Their firmwares are `base`'s.
#
# A spec's always=True makes a system plugin: loaded whenever its file is on
# the iPod, in safe mode too; it has no row in Settings > Plugins and no bit
# in the store, so nothing switches it off. An installer puts it there or
# leaves it out, and --plugins-off refuses it.
#
# Bluetooth is two plugins, as it is two features (FEATURE_GROUPS): `bt`, and
# `ble` with the phone companion, the same sources and hooks. An iPod gets
# one of them (ble's spec: instead_of="bt"): a build with both is refused, and
# --plugins all leaves ble out.
#
# A spec's sidecar (its sources and .ui files): the feature's debug code, a
# file of its own beside the feature's (plugins/<name>-debug.bwp), built
# against that very file and loaded after it while the debug plugin is
# loaded. It goes where the feature and the debug plugin both go. The feature
# is built the same with and without it.
BLUETOOTH_PLUGIN = dict(
    sources=["bt/bt_plugin.c", "bt/bt.c", "bt/bt_menu.c", "bt/bt_devices.c", "bt/bt_power.c",
             "bt/bt_debug.c", "bt/bt_uart.c", "bt/deep_sleep.c", "core/ui.c",
             "core/irq.c", "features/resampler_lock.c"],
    ui=["bluetooth.ui"], requires=["statusbar"], status_icons="bluetooth", cjk_glyphs=True,
    defines=["CFW_LOAD_EXTRA", "CFW_FEATURE_RESAMPLER_LOCK", "CFW_FEATURE_RESAMPLER_LOCK_BT_GATED",
             "CFW_FEATURE_BT_DEEP_SLEEP"],
    # Debug > Bluetooth and > Bluetooth Log; with --bt-log the log goes to a file too.
    sidecar=dict(sources=["bt/bt_sidecar.c", "bt/bt_debug.c"],
                 ui=["bt_debug_page.ui", "bt_log_page.ui"],
                 defines=["CFW_DEBUG_UI", "CFW_BT_SIDECAR"], bt_log=True))
PLUGINS = {
    # Settings > Plugins (src/features/plugins_menu.c), a system plugin: in
    # safe mode it is where the plugin that broke a start is switched off.
    # Its page is made here (plugins_menu_ui).
    "plugins": dict(sources=["features/plugins_menu.c"], menu=True, always=True,
                    title="Plugins menu", description=PLUGIN_NOTES["plugins"]),
    # A developer's: Settings > CFW Info (what this start loaded), and while
    # it is loaded each feature's debug sidecar loads after the feature. First
    # in the order, so the loader knows before it comes to the features.
    "debug": dict(sources=["core/debug.c"], ui=["debug.ui"], debug=True, title="Debug",
                  description="For developers: Settings > Debug, with CFW Info (which plugins "
                              "this start loaded) and the pages of the features' debug "
                              "sidecars, which load with it."),
    "simpleiap": dict(sources=["features/simple_iap.c"], defines=["CFW_FEATURE_SIMPLEIAP"]),
    "albumyear": dict(sources=["features/album_year.c", "features/now_playing_year.c",
                               "features/album_year_hooks.c"]),
    "clicker": dict(sources=["features/clicker.c"], defines=["CFW_FEATURE_CLICKER"],
                    sidecar=dict(sources=["features/clicker_debug.c"], ui=["clicker_debug.ui"])),
    "clock24": dict(sources=["features/clock24.c"]),
    "battery": dict(sources=["features/battery.c"], status_icons="battery", title="Battery percent",
                    description=PLUGIN_NOTES["battery"]),
    # The status bar's slots for the plugins' icons (requires=["statusbar"],
    # and status_icons: src/ui/statusbar-<that>-*.png), shared like usbmode:
    # one plugin has OSOS's templates and the hook, the others claim a slot.
    "statusbar": dict(sources=["features/status_bar.c"], shared=True, statusbar_shared=True,
                      title="Status bar icons", description=PLUGIN_NOTES["statusbar"]),
    # Bluetooth, the old builds' payload part and CFW_EXTRA in one file
    # (src/bt/bt_plugin.c), with the status-bar icon, the resampler lock
    # while a link is up and the earlier deep sleep. Before the USB DAC,
    # whose Settings row follows its row. --demo: the pretend module in
    # place of the dock UART's driver, as in the old builds.
    "bt": BLUETOOTH_PLUGIN,
    "ble": dict(BLUETOOTH_PLUGIN, ble=True, instead_of="bt",
                defines=[*BLUETOOTH_PLUGIN["defines"], "CFW_BT_COMPANION"]),
    # Settings > USB Mode, for the plugins with a mode (requires=["usbmode"]:
    # it goes on the iPod with them). shared=True: no row in Settings >
    # Plugins and never switched off, but unlike a system plugin not loaded
    # in safe mode. After Bluetooth, whose row its own follows.
    "usbmode": dict(sources=["features/usb_mode.c"], ui=["usb_mode.ui"], shared=True,
                    title="USB Mode", description=PLUGIN_NOTES["usbmode"]),
    # Its fill is the core's audio source and its Backlight-class actions come
    # through the core (src/core/plugin_shared.c, plugin_settings.c); its mode
    # is Audio in Settings > USB Mode.
    "usbdac": dict(sources=["features/usb_dac.c", "features/usb_dac_hooks.c", "core/irq.c"],
                   ui=["usb_dac_screen.ui"], defines=["CFW_FEATURE_USBDAC"],
                   requires=["usbmode"],
                   description="The Audio mode of Settings > USB Mode: the iPod is a USB sound "
                               "card for a computer, which plays through its headphone output, "
                               "with the volume shared both ways, mute, and Play/Pause, Next and "
                               "Previous as the computer's media keys.",
                   # Its screen's status bar has the Bluetooth plugin's icon too.
                   statusbar_slots=True,
                   sidecar=dict(sources=["features/usb_dac_debug.c"], ui=["usb_dac_debug.ui"])),
    # The screen and the buttons for a computer, over a USB interface of its
    # own in place of the disk's, in the Screen Sharing mode of Settings > USB Mode.
    "remote": dict(sources=["features/remote.c", "features/remote_msos.c"],
                   requires=["usbmode", "statusbar"], status_icons="screen",
                   title="Screen sharing",
                   description=PLUGIN_NOTES["remote"]),
    # The blocks it learns a waveform from and the end of disk mode come
    # from the core (src/core/plugin_shared.c).
    "waveform": dict(sources=["features/waveform.c", "features/wavelearn.c",
                              "features/waveform_hooks.c", "core/irq.c"],
                     defines=["CFW_FEATURE_WAVEFORM"]),
    # FLAC, Opus and Vorbis on the audio DSP: its programs (dsp_programs,
    # made by their generators) are in its file.
    "formats": dict(sources=[*FORMATS_SOURCES, "formats/formats_hooks.c"],
                    dsp_programs=FORMATS_PROGRAMS, defines=["CFW_FEATURE_FORMATS"],
                    title="Support for FLAC/Opus/Vorbis",
                    description="FLAC, Ogg Opus and Ogg Vorbis tracks play like the formats the "
                                "iPod already knows, decoded on its audio DSP."),
    # Asks the formats plugin what its tracks are, when it is there.
    "badge": dict(sources=["features/badge.c"], badge=True, title="Format badge",
                  description=PLUGIN_NOTES["badge"]),
    # No resampler plugin: the lock is there for Bluetooth, whose plugin
    # carries it (the old builds' `resampler` profile stays what it was).
    # A system plugin: what flash.py --identify and an installer read of the
    # iPod, in safe mode too. FEATURE_TITLES keeps the old builds' name.
    "sysinfo": dict(sources=["features/sysinfo.c"], defines=["CFW_FEATURE_SYSINFO"],
                    always=True, title="Version info over USB",
                    description="The iPod tells a connected computer which build it runs: its "
                                "device-info plist (SysInfoExtended) gets a Bluewheel key with "
                                "the version and the plugins this start loaded, and "
                                "BluewheelInstalled with the plugins on the iPod."),
}


def base_features(build_name):
    """What a base has built in, as the bits sysinfo reports with the loaded
    plugins' (src/core/plugin.h cfw_core_api.builtin): the parts of its name
    after the profile ("base+lba48+debug": lba48 and debug)."""
    parts = build_name.split("+")[1:]
    return profile_mask("+".join(parts)) if parts else 0


def plugins_menu_ui(work):
    """The Plugins menu's page, plugins.ui: a row per plugin that can be
    switched off, On or Off; and plugins_rows.h, each row's plugin id, item
    and value Str for src/features/plugins_menu.c."""
    from xml.sax.saxutils import quoteattr
    rows = [(PROFILE_BITS[name], spec.get("title") or FEATURE_TITLES[name])
            for name, spec in PLUGINS.items()
            if not spec.get("always") and not spec.get("shared")]
    # Resting on the Settings row: the Plugins tile and how many are on
    # (English, as the rest of the page is).
    icon = quoteattr(str(SRC / "ui" / "plugins-icon.png"))
    lines = ["<!-- Generated by build.py from PLUGINS. -->", "<ui>",
             '  <values id="cfw_pl_restart_states"><value number="0" label="Restart iPod"/></values>',
             '  <phrase id="CFW_PL_T_Count" text="Plugins active %d"/>',
             f'  <menu id="CFW_Plugins" title="Plugins" style="list" icon={icon} icon-value="CFW_PL_Panel">']
    lines += [f'    <toggle id="CFW_PL_{bit}" title={quoteattr(title)} style="check"/>'
              for bit, title in rows]
    lines += ['    <action id="CFW_PL_Restart" title="Restart iPod" values="cfw_pl_restart_states"/>']
    lines += ["  </menu>", '  <settings-entry menu="CFW_Plugins" after="SettingsMenu_ListItem_Legal"'
              ' open="CFW_PL_Open"/>', "</ui>", ""]
    ui = work / "plugins.ui"
    ui.write_text("\n".join(lines))
    (work / "plugins_rows.h").write_text(
        "/* Generated by build.py from PLUGINS. */\n"
        + "".join(f"{{{bit}, CFW_PL_{bit}_Item, CFW_PL_{bit}_Value}},\n" for bit, _ in rows))
    return ui


def firmware_tag(descriptor):
    """What ties a plugin to the firmware it was built for: the head of the
    stock osos.bin's sha256 (src/core/plugin.h, the header's firmware)."""
    return int(descriptor["osos"]["sha256"][:8], 16)


def plugin_names(work, version):
    """plugin_names.c: the base's version for its log, and the loader's table
    of the plugins it looks for, each with its title and its flags (a spec's always=True: loads in safe mode too and can't be
    switched off; debug=True: the features' sidecars load while it is)."""
    def flags(spec):
        return ((plugin_file.ALWAYS if spec.get("always") else 0)
                | (plugin_file.DEBUG if spec.get("debug") else 0))

    rows = ", ".join(f'{{{PROFILE_BITS[name]}, "{name}", {flags(spec)}, '
                     f'{json.dumps(spec.get("title") or FEATURE_TITLES[name])}}}'
                     for name, spec in PLUGINS.items())
    out = work / "plugin_names.c"
    out.write_text("/* Generated by build.py from PLUGINS. */\n#include \"plugin_log.h\"\n"
                   f"const char cfw_base_version[] = {json.dumps(version)};\n"
                   f"const struct cfw_plugin_name cfw_plugin_names[] = {{{rows}}};\n"
                   f"const uint32_t cfw_plugin_name_count = {len(PLUGINS)};\n")
    return out


def plugin_roots():
    """The plugins' Settings rows by their .ui root names, each row's item:
    the n-th ID of its plugin's block (toolkit/menus.py ROOT_SLOTS), in the
    order of the plugin's .ui files. For a row that goes `after` another
    plugin's when that plugin is on the iPod (usb_dac.ui: after CFW_BT). A
    name two plugins have (bt and ble: CFW_BT) has both rows' items."""
    roots = {}
    for name, spec in PLUGINS.items():
        first = menus.plugin_first_id(PROFILE_BITS[name])
        rows = []
        for ui in spec.get("ui", []):
            document = menus.parse(SRC / "ui" / ui, {"revision": "-", "hash": "-"},
                                   ble=bool(spec.get("ble")))
            if document.root.kind != "splash" and not document.host:
                rows.append(document.root.name)
        if spec.get("menu"):
            rows.append("CFW_Plugins")  # plugins_menu_ui
        for slot, row in enumerate(rows):
            roots.setdefault(row, []).append(first + slot)
    return roots


def debug_menus(fw, descriptor, bank):
    """The debug plugin's menus by name, each its (ITEM table, screen): where
    the sidecars' pages get their rows (toolkit/menus.py hosts). Its .ui
    files generated once more, for the IDs alone."""
    host = next(name for name, spec in PLUGINS.items() if spec.get("debug"))
    collected = menus.Menus(bank, descriptor["resources"],
                            menus.plugin_first_id(PROFILE_BITS[host]), splice=True)
    for ui in PLUGINS[host].get("ui", []):
        collected.compile(menus.parse(SRC / "ui" / ui, {"revision": "-", "hash": "-"}))
    return collected.tables


def build_plugin(args, fw, descriptor, name, work, bank=None, parent=None):
    """The plugin `name` for fw (toolkit/plugin.py build), or with `parent`
    (the plugin, built) its debug sidecar. `bank`: Apple's resource bank,
    from osos.bin or stock.json, for a plugin with menus (its `ui`:
    toolkit/menus.py in splice mode, IDs from the plugin's own block, a
    sidecar's from the block's second half); stock.json's when none is
    given."""
    spec = PLUGINS[name]["sidecar"] if parent else PLUGINS[name]
    fault, _, where = (getattr(args, "plugin_fault", None) or "").partition(":")
    if fault == name and not parent:  # in the feature's place, one that fails (a developer's build)
        spec = dict(sources=["core/plugin_fault.c"], defines=[f"CFW_FAULT_{where.upper()}"])
    bank = bank or stock.Stock(ROOT, fw, descriptor).bank()
    work.mkdir(parents=True, exist_ok=True)
    sources = [SRC / s for s in spec["sources"]]
    if getattr(args, "demo", False) and SRC / "bt/bt_uart.c" in sources:
        # The pretend module answers in place of the dock UART (a developer's build of it).
        sources[sources.index(SRC / "bt/bt_uart.c")] = SRC / "bt/bt_demo.c"
        demo = ["-DCFW_BT_DEMO=1"]  # and a cable in the dock connector does not hold it off
    else:
        demo = []
    if spec.get("bt_log") and getattr(args, "bt_log", False):
        demo.append("-DCFW_BT_LOG_FILE=1")  # --bt-log: the sidecar saves the log
    defines = [f"-D{descriptor['define']}=1"] + [f"-D{d}=1" for d in spec.get("defines", [])] + demo
    defines.append(f"-DCFW_PLUGIN_ID={PROFILE_BITS[name]}u")  # its own id (plugin.h publish)
    if spec.get("dsp_programs"):
        sources.append(dsp_images(spec["dsp_programs"], work))
    ui_files = [SRC / "ui" / u for u in spec.get("ui", [])]
    if spec.get("menu"):
        ui_files.append(plugins_menu_ui(work))
    status_icons = {path.stem.split("-", 2)[2]: path for path in
                    sorted((SRC / "ui").glob(f"statusbar-{spec['status_icons']}-*.png"))} \
        if spec.get("status_icons") else None
    if ui_files or status_icons or spec.get("statusbar_shared") or spec.get("badge"):
        first = menus.plugin_first_id(PROFILE_BITS[name], sidecar=bool(parent))
        sources += menus.generate(
            ui_files=ui_files, bank=bank, names=descriptor["resources"],
            out=work, segmented=True, load_offset=descriptor["load_offset"],
            # No hash: the bundle's stamp would change the file under its checksum.
            substitutions={"revision": args.revision or git_revision(), "hash": "-"},
            first_id=first, splice=True, roots=plugin_roots(), ble=bool(spec.get("ble")),
            statusbar_slots=bool(spec.get("statusbar_slots")),
            statusbar_shared=bool(spec.get("statusbar_shared")), status_icons=status_icons,
            badge=bool(spec.get("badge")),
            hosts=debug_menus(fw, descriptor, bank) if parent else None)
        defines.append(f"-DCFW_PLUGIN_FIRST_ID={first:#x}u")
    if name == "sysinfo" and not parent:
        # The Bluewheel key's version; the plugin adds the loaded plugins' bits.
        version = args.revision or git_version()
        if not re.fullmatch(r"[A-Za-z0-9._+-]{1,64}", version):
            raise SystemExit(f"sysinfo: version {version!r} needs [A-Za-z0-9._+-], at most 64")
        head, _, tail = version.partition("+")
        defines += [f'-DCFW_SYSINFO_HEAD="{head}"', f'-DCFW_SYSINFO_TAIL="{tail}"']
    includes = [ROOT / "firmware" / fw, SRC / "core", SRC / "bt", SRC / "features", work]
    if parent:  # the feature's generated headers (its menus' IDs), after the sidecar's own
        includes.append(work.parent / name)
    return plugin_file.build(args.prefix, name + "-debug" if parent else name,
                             PROFILE_BITS[name], firmware_tag(descriptor), sources, defines,
                             includes, work, parent=parent)


# The Bluetooth status-bar icon (src/core/statusbar.c, toolkit/statusbar.py).
STATUSBAR_ICONS = {name: SRC / "ui" / f"statusbar-bluetooth-{name}.png"
                   for icon in ("on", "connected", "missing") for name in (icon, "dark-" + icon)}

# RAM above Apple's BSS that the heap push leaves to us, for profiles with
# high=True: the payload's high section (menu resources, payload.lds.S), then
# CFW_EXTRA's window, then the resource scratch; Apple's heap starts after.
# With an empty high section this is the fixed map the bt profile always had.
HIGH_BASE = 0x08B40000
EXTRA_WINDOW = 0xB0000
SCRATCH_BYTES = 0x10000


def memory_map(high_bytes):
    extra = HIGH_BASE + high_bytes + (-high_bytes % 0x1000)
    return {
        "CFW_HIGH_BASE": HIGH_BASE,
        "CFW_EXTRA_LOAD_ADDR": extra,
        "CFW_EXTRA_LIMIT": extra + EXTRA_WINDOW,
        "CFW_RESOURCE_SCRATCH": extra + EXTRA_WINDOW,
        "CFW_HEAP_PUSH_TO": extra + EXTRA_WINDOW + SCRATCH_BYTES,
    }


def map_defines(layout):
    return [f"-D{name}={value:#x}u" if name != "CFW_EXTRA_LOAD_ADDR" and
            name != "CFW_EXTRA_LIMIT" and name != "CFW_HIGH_BASE" else f"-D{name}={value:#x}"
            for name, value in layout.items()]


# The set's scratch trees (toolkit/cache.py: .work, or $BLUEWHEEL_WORK), and
# what this build made of them (main deletes them with BLUEWHEEL_CLEAN_WORK=1).
WORK_DIR = cache.work_dir()
_scratch = []
# Kept with the user's caches, so a scratch tree in RAM doesn't drop it.
INPUT_HASHES = (cache.root() or WORK_DIR) / "input-hashes.json"


def input_sha256(path, data):
    """sha256 of an input file, remembered by path, size and mtime: every set
    of a release reads the same ~100 MB of stock inputs, hashing them once."""
    stat = path.stat()
    key = f"{path.resolve()}:{stat.st_size}:{stat.st_mtime_ns}"
    try:
        known = json.loads(INPUT_HASHES.read_text())
    except (OSError, ValueError):
        known = {}
    if key not in known:
        known[key] = hashlib.sha256(data).hexdigest()
        try:
            INPUT_HASHES.parent.mkdir(parents=True, exist_ok=True)
            tmp = INPUT_HASHES.with_name(f"{INPUT_HASHES.name}.{os.getpid()}.tmp")
            tmp.write_text(json.dumps(known, indent=0, sort_keys=True))
            os.replace(tmp, INPUT_HASHES)
        except OSError:
            pass
    return known[key]


# pin sha256 -> bytes, most recent last: a build_every_set worker reads each
# input once. Three cover one firmware's sets (osos, MSE, lba48's donor);
# --list-sets lists them firmware by firmware.
_inputs_read = {}
_MSE_BUFFER = bytearray()


def find_input(directories, pin, what, mapped=False):
    """The input `pin` names, from --inputs. mapped: an mmap of the file, not
    a copy (the ~95 MB stock MSE, only ever read: every worker of a batch
    shares the kernel's one cached copy of it, and nothing is read in)."""
    if pin["sha256"] in _inputs_read:
        _inputs_read[pin["sha256"]] = _inputs_read.pop(pin["sha256"])
        return _inputs_read[pin["sha256"]]
    for directory in directories:
        for path in sorted(Path(directory).expanduser().iterdir()):
            if path.is_file() and path.stat().st_size == pin["bytes"]:
                if mapped:
                    import mmap
                    with open(path, "rb") as f:
                        data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
                else:
                    data = path.read_bytes()
                if input_sha256(path, data) == pin["sha256"]:
                    _inputs_read[pin["sha256"]] = data
                    while len(_inputs_read) > 3:
                        del _inputs_read[next(iter(_inputs_read))]
                    return data
    raise SystemExit(f"{what} ({pin['bytes']} B, sha256 {pin['sha256'][:16]}…) not found "
                     f"in --inputs; see prepare.py")


@functools.lru_cache(maxsize=None)  # once per process: every set of a batch asks
def git_revision():
    """What CFW Info calls the build: the release at a release commit, as
    release.py records it, otherwise the commit."""
    if bw_version.is_release(git_version()):
        return git_version()
    commit = bw_version.git(ROOT, "log", "-1", "--format=%h", "--abbrev=8") or bw_version.UNVERSIONED
    return f"{commit}-dirty" if bw_version.git(ROOT, "status", "--porcelain") else commit


@functools.lru_cache(maxsize=None)
def git_version():
    """recipe.json's bluewheel_version, in sysinfo's Bluewheel key
    (toolkit/version.py): the release tag at a release commit, "v0.2.0";
    otherwise a development build, "v0.2.1+dev-1a2b3c4" ("-dirty" with
    uncommitted changes to the build inputs)."""
    return bw_version.git_version(ROOT)


def menu_inputs(fw, descriptor, profile, debug, revision):
    """What the menu generator gets for a build, but the stock bank and the
    output directory (menus.generate)."""
    # CFW Info and Bluetooth > Debug are developer pages: --debug only.
    ui_files = [SRC / "ui" / name for name in [*(["cfw_info.ui"] if debug else []),
                                               *profile.get("ui", [])]]
    return dict(
        ui_files=ui_files,
        names=descriptor["resources"],
        substitutions={"revision": revision, "hash": menus.BUILD_HASH},
        segmented="CFW_HEAP_PUSH_ONLY" in profile.get("defines", []),
        load_offset=descriptor["load_offset"],
        statusbar_icons=(STATUSBAR_ICONS if "CFW_FEATURE_BT_STATUSBAR" in profile.get("defines", [])
                         else None),
        debug=debug,
        ble=fw in profile.get("ble", []),
    )


def heap_push(profile):
    """The profile with the high section and the heap push (--high), which
    every build with menus needs to keep the stock resources it clones out
    of its payload: they are rebuilt from the user's firmware at boot
    (src/core/resources.c)."""
    if "CFW_HEAP_PUSH_ONLY" in profile.get("defines", []):
        return profile
    return dict(profile, high=True,
                defines=sorted({*profile.get("defines", []), "CFW_HEAP_PUSH_ONLY"}))


def menu_configs(fw, descriptor):
    """menu_inputs for every recipe build of fw (every profile and feature
    set, with and without --debug), once each."""
    names = [n for n in PROFILES if fw in PROFILES[n].get("firmwares", CLASSIC)]
    names += [feature_set_name(features) for features in feature_sets(fw)]
    seen = {}
    for name in names:
        profile = resolve_profile(name, fw)[1]
        if profile["sources"] is None:
            continue
        for debug in (False, True):
            inputs = menu_inputs(fw, descriptor, heap_push(profile) if debug else profile, debug,
                                 "stock")
            key = (tuple(inputs["ui_files"]), inputs["segmented"],
                   inputs["statusbar_icons"] is not None, debug, inputs["ble"])
            seen.setdefault(key, inputs)
    # The statusbar plugin's templates: their slots read more of the stock
    # ones than the old builds' one does.
    shared = {**next(iter(seen.values())), "ui_files": [], "statusbar_icons": None,
              "segmented": True, "splice": True, "statusbar_shared": True}
    # And the format badge's Now Playing column.
    badge = {**shared, "statusbar_shared": False, "badge": True}
    return [*seen.values(), shared, badge]


def describe_stock(fw, inputs):
    """Write firmware/<fw>/stock.json from the stock firmware, then check
    that a build replaying it generates the same menus (toolkit/stock.py)."""
    import tempfile

    descriptor = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
    osos = find_input(inputs, descriptor["osos"], f"plaintext {fw} osos.bin")
    real = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                      descriptor["resource_bank"]["header"])
    recording = stock.RecordingBank(real)
    configs = menu_configs(fw, descriptor)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for i, config in enumerate(configs):
            (tmp / f"record-{i}").mkdir()
            menus.generate(bank=recording, out=tmp / f"record-{i}", **config)
        lba = None
        if ADDONS["lba48"] == fw:
            donor = json.loads((ROOT / "firmware/2.0.4/firmware.json").read_text())["osos"]
            lba = lba48.describe(find_input(inputs, donor, "plaintext 2.0.4 osos.bin (lba48 donor)"),
                                 donor)
        data = stock.write(ROOT, fw, descriptor, recording, lba)
        described = stock.Stock(ROOT, fw, descriptor).bank()
        for i, config in enumerate(configs):
            ours, theirs = tmp / f"stock-{i}", tmp / f"described-{i}"
            ours.mkdir(), theirs.mkdir()
            menus.generate(bank=real, out=ours, **config)
            menus.generate(bank=described, out=theirs, **config)
            for file in sorted(ours.iterdir()):
                if file.read_bytes() != (theirs / file.name).read_bytes():
                    raise SystemExit(f"{fw}: replaying stock.json generates another {file.name} "
                                     f"for {[p.name for p in config['ui_files']]}")
    known = sum(len(h) // 2 for r in data["resources"].values() for h in r["known"].values())
    print(f"{fw}: {stock.path(ROOT, fw).relative_to(ROOT)}: {len(data['resources'])} resources "
          f"({known} bytes read of them), {len(data['strings'])} string hashes"
          + (", lba48" if lba else "") + f"; replays the menus of {len(configs)} builds")


def sysinfo_defines(args, fw):
    """The value of src/features/sysinfo.c's Bluewheel key, a build-time
    constant: the version, the build's name (args.build_name) as its bitmask
    (PROFILE_BITS) and a development build's commit, "v0.2.0+272" /
    "v0.1.2+272+dev-1b4e264" (toolkit/version.py sysinfo_value). 1.1.2's and
    1.3's writers do not XML-escape, so the version stays plain."""
    version = args.revision or git_version()
    parts = args.build_name.split("+")
    if parts[0] == "full":  # by its features: on 1.3 full has sysinfo (FULL_OPT_IN)
        parts = [*full_preset(fw), *parts[1:]]
    if parts[0] == "default":  # a preset too, named by its features (default_preset)
        parts = [*default_preset(fw), *parts[1:]]
    mask = profile_mask("+".join(parts))
    if mask is None:
        raise SystemExit(f"sysinfo: {args.build_name!r} has a part with no bit in PROFILE_BITS")
    if not re.fullmatch(r"[A-Za-z0-9._+-]{1,64}", version):
        raise SystemExit(f"sysinfo: version {version!r} needs [A-Za-z0-9._+-], at most 64")
    return [f'-DCFW_SYSINFO_VALUE="{bw_version.sysinfo_value(version, mask)}"']


def dsp_images(programs, work):
    """The DSP programs of a profile, made by their generators (toolkit/sm1/programs; the images kept in the cache
    by the generators' sources) and held to the images checked on a device, written as a C source of word arrays
    cfw_formats_<name>_image[] in the build's directory. Returns its path."""
    import struct
    from toolkit.sm1 import listing, programs as dsp
    sources = sorted((ROOT / "toolkit/sm1").rglob("*.py")) + sorted((ROOT / "toolkit/sm1").rglob("*.json"))
    key = hashlib.sha256(b"".join(p.read_bytes() for p in sources)).hexdigest()[:16]
    lines = ["/* Generated by build.py from the DSP programs' generators (toolkit/sm1). */", "#include <stdint.h>"]
    for name in programs:
        kept = cache.root() / "dsp" / f"{name}-{key}.bin" if cache.root() else None
        data = kept.read_bytes() if kept and kept.exists() else listing.image(dsp.listing(name))
        if hashlib.sha256(data).hexdigest() != dsp.CHECKED[name]:
            raise SystemExit(f"the DSP program {name} is not the one checked on a device (toolkit/sm1/programs)")
        if kept and not kept.exists():
            cache.store(kept, data)
        words = struct.unpack(f"<{len(data) // 4}I", data)
        lines.append(f"const uint32_t cfw_formats_{name}_image[{len(words)}] = {{")
        lines += ["    " + ", ".join(f"{w:#010x}" for w in words[i:i + 8]) + "," for i in range(0, len(words), 8)]
        lines.append("};")
    out = work / "formats_programs.c"
    out.write_text("\n".join(lines) + "\n")
    return out


def build_payload(args, fw, descriptor, profile, bank, work):
    """Menus -> C, compile and link the dead-zone payload. `bank`: Apple's
    resource bank, from osos.bin or stock.json (toolkit/stock.py)."""
    generated = menus.generate(
        bank=bank, out=work,
        **menu_inputs(fw, descriptor, profile, args.debug, args.revision or git_revision()))
    defines = [f"-D{descriptor['define']}=1"] + [f"-D{d}=1" for d in profile.get("defines", [])]
    defines += ["-DCFW_DEBUG_UI=1"] if args.debug else []
    if "CFW_FEATURE_SYSINFO" in profile.get("defines", []):
        defines += sysinfo_defines(args, fw)
    high = [SRC / s for s in profile.get("high_sources", [])]
    if profile.get("dsp_programs"):
        high.append(dsp_images(profile["dsp_programs"], work))
    sources = profile["sources"] + profile.get("firmware_sources", {}).get(fw, [])
    sources = sorted([*(SRC / s for s in sources), *high], key=lambda p: p.name)
    if "CFW_PLUGINS" in profile.get("defines", []):
        sources.append(plugin_names(work, args.revision or git_version()))
        defines.append(f"-DCFW_FIRMWARE_TAG={firmware_tag(descriptor):#x}u")
        defines.append(f"-DCFW_BASE_FEATURES={base_features(args.build_name):#x}u")
    hooks = [SRC / "core/hooks.c"] + [SRC / h for h in profile.get("hooks", [])]
    includes = [ROOT / "firmware" / fw, SRC / "core", SRC / "bt", SRC / "features",
                SRC / "flac", SRC / "flac/ffmpeg", work]

    def link(layout):
        return compile.build(args.prefix, sources + generated + hooks, SRC / "core/payload.lds.S",
                             defines + map_defines(layout), includes, work, "payload", high)

    def reserved(blob):
        """High section plus its NOLOAD tail."""
        return blob.symbols["__high_bss_end"] - blob.symbols["__high_start"]

    layout = {}
    if profile.get("high"):
        # The high section's size decides where CFW_EXTRA, the scratch and the
        # heap start; those are only literals in the payload, so a relink with
        # the final map keeps every size.
        layout = memory_map(0)
        blob = link(layout)
        final = memory_map(reserved(blob))
        if final != layout:
            layout, size = final, reserved(blob)
            blob = link(layout)
            if reserved(blob) != size:
                raise SystemExit("high section changed size on relink")
    else:
        blob = link(layout)
    return blob, compile.hooks(args.prefix, blob.objects, work), generated, layout


def build_extra(args, fw, descriptor, profile, generated, layout, work, payload=None,
                includes=()):
    """CFW_EXTRA.BIN: 16-byte header ('CFWX', v1, header size, load
    address, entry offset), then the flat body src/core/settings.S loads.
    On 1.3 (iPod Video) the profile's pp_extra, with src/pp first on the
    include path, as ARM code, with the generated pages (`generated`) and
    linked against the payload's symbols (`payload`, its ELF); src/pp/loader.c
    loads it."""
    pp = descriptor.get("family") == "pp502x"
    sources = [SRC / s for s in (profile.get("pp_extra", PP_EXTRA) if pp else profile["extra"])]
    if args.demo:  # the pretend module answers in place of the dock UART
        driver = SRC / ("pp/uart.c" if pp else "bt/bt_uart.c")
        sources[sources.index(driver)] = SRC / "bt/bt_demo.c"
    if pp and args.debug:
        sources.append(SRC / "pp/info_page.c")  # CFW Info's page, by the engine
    sources += [g for g in generated if g.name.endswith("_bindings.c" if not pp else ".c")]
    includes = ([ROOT / "firmware" / fw] + ([SRC / "pp"] if pp else [])
                + [SRC / "bt", SRC / "core", work.parent / "payload", *includes]
                + ([SRC / "flac", SRC / "flac/ffmpeg"] if pp else []))
    pp_defines = ([f"-D{d}=1" for d in profile.get("pp_defines", [])] + ["-DCFW_SCREENS=1"]
                  + (["-DCFW_UI_PAGES=1"] if any(g.name.endswith("_ui13.c") for g in generated)
                     else []) if pp else [])
    blob = compile.build(args.prefix, sources, SRC / "bt/extra.lds.S",
                         [f"-D{descriptor['define']}=1"] + map_defines(layout) + pp_defines
                         + (["-DCFW_DEBUG_UI=1"] if args.debug else [])
                         + (["-DCFW_BT_LOG_FILE=1"] if args.bt_log else [])
                         + (["-DCFW_BT_COMPANION=1"] if fw in profile.get("ble", []) else []), includes,
                         work,
                         "extra", cpu=descriptor.get("cpu", compile.CLASSIC_CPU), thumb=not pp,
                         link_symbols=payload)
    load = blob.symbols["__extra_start"]
    entry = blob.symbols["cfw_extra_entry"] - load
    if entry != 0:
        raise SystemExit("cfw_extra_entry must be the first instruction of CFW_EXTRA")
    return struct.pack("<IHHII", 0x58574643, 1, 16, load, entry) + blob.code


def build_pp(args, fw, descriptor, profile, osos, inputs, base_description):
    """The iPod Video: link the payload after Apple's image end
    (firmware/1.3/layout.h), install the hooks and splice the rows the
    sources declare into a copy of the Settings menu right after it, then
    lengthen the osos image to cover both. A profile with pp_extra also gets
    CFW_EXTRA.BIN, written into the rsrc volume as on the Classic.
    build/<fw>/<name>/osos.bin (and rsrc.bin) are what flash.py --fw 1.3
    writes into the firmware partition. --emit-recipe also writes the recipe
    installers replay on Apple's own osos and rsrc (toolkit/recipe.py
    emit_pp); `osos` is None without the firmware (--without-firmware)."""
    name = args.profile + ("+debug" if args.debug else "") + ("+demo" if args.demo else "")
    out, work = args.out / fw / name, WORK_DIR / fw / name / "payload"
    _scratch.append(work.parent)
    out.mkdir(parents=True, exist_ok=True)
    # The page engine (src/pp/screens.c) and our pages (pp_ui's, --debug's CFW
    # Info) are CFW_EXTRA's; the payload keeps the hooks, the loader and the
    # Settings rows.
    pages = profile.get("pp_ui", [])
    if len(pages) > 1:
        raise SystemExit("1.3 builds take one .ui file so far")
    names = list(profile["pp_sources"])
    defines = [f"-D{descriptor['define']}=1"] + [f"-D{d}=1" for d in profile.get("pp_defines", [])]
    if "CFW_FEATURE_SYSINFO" in profile.get("pp_defines", []):
        # The same key as the Classic's (src/features/sysinfo.c).
        args.build_name = name
        defines += sysinfo_defines(args, fw)
    if args.debug:  # CFW Info: its row here, its page where the engine is
        names.append("pp/info.c")
        defines += ["-DCFW_DEBUG_UI=1", f'-DCFW_REVISION="{args.revision or git_revision()}"',
                    f'-DCFW_BUILD_HASH="{menus.BUILD_HASH}"']
    engine = bool(pages) or args.debug
    if engine:
        names += ["pp/ui_hooks.c"]
        defines.append("-DCFW_SCREENS_EXTRA=1")
    if engine or profile.get("pp_extra"):  # CFW_EXTRA, read at boot (FLAC has no pages)
        names += ["pp/loader.c"]
    sources = sorted((SRC / s for s in names), key=lambda p: p.name)
    generated = work / "ui"
    page_sources = []
    for ui in pages:
        row, tables = pp_menus.generate(SRC / "ui" / ui, generated, {}, debug=args.debug,
                                        ble=args.profile == "ble")
        sources.append(row)
        page_sources.append(tables)
        defines.append("-DCFW_UI_PAGES=1")
    if "rating" in profile.get("pp_views", []):  # the star (rating.c)
        sources.append(pp_rating.generate(generated))
    if "CFW_FEATURE_BT" in profile.get("pp_defines", []) and engine:
        # The status bar's icons, for the engine (screens.c answers the slot's lookups)
        page_sources.append(pp_statusbar.generate(SRC / "ui", generated))
    includes = [ROOT / "firmware" / fw, SRC / "pp", SRC / "core", SRC / "bt", generated]
    blob = compile.build(args.prefix, sources + [SRC / "pp/hooks.c"], SRC / "core/payload.lds.S",
                         defines, includes, work, "payload", cpu=descriptor["cpu"], thumb=False)
    records = compile.hooks(args.prefix, blob.objects, work)
    items = [r for r in records if r.kind == compile.SETTINGS_ITEM]
    hooks = [r for r in records if r.kind != compile.SETTINGS_ITEM]

    # Without the firmware (--without-firmware) the placement's checks run on
    # a stand-in, and the menu splice is only recorded for the installer,
    # which runs it on the user's osos (toolkit/recipe.py emit_pp).
    stock_osos = osos if osos is not None else pp_stand_in(descriptor, hooks)
    patched = image.Image(stock_osos, descriptor["load_offset"], descriptor["runtime_base"])
    limit = descriptor["image_limit"]
    patched.data += bytes(limit - len(patched.data))
    end = -(-blob.symbols["__payload_end"] // 16) * 16  # the menu copy follows the payload
    upto = end
    used, reserved = image.place_payload(patched, blob.code, blob.symbols, upto=end)
    image.apply_hooks(patched, hooks, blob.symbols)
    if items and osos is not None:
        end = pp502x.splice_settings_items(patched, descriptor["resource_block"],
                                           descriptor["settings_menu"], items, end, limit)
    rating = None
    if "rating" in profile.get("pp_views", []):
        # After the menu copy, or the payload. The copies are of the user's
        # Views: without the firmware only recorded for the installer.
        rating = dict(slot_ids=RATING_SLOTS,
                      star=(pp_rating.STAR_WIDTH, pp_rating.STAR_HEIGHT, pp_rating.STAR_GAP,
                            pp_rating.STAR_TOP))
        if osos is not None:  # the recipe replays it the same way (recipe.apply_pp)
            end = pp502x.splice_rating_views(patched, descriptor["resource_block"],
                                             rating["slot_ids"], rating["star"],
                                             -(-end // 4) * 4, limit)
    print(f"payload: {used:,} / {reserved:,} bytes after the image end, {len(hooks)} hooks, "
          f"{len(items)} Settings rows")
    written = []
    for stale in ("CFW_EXTRA.BIN", "rsrc.bin"):
        (out / stale).unlink(missing_ok=True)
    digest = stamped = None
    if osos is not None:
        length = -(-patched.offset(end) // pp502x.IMAGE_STEP) * pp502x.IMAGE_STEP
        del patched.data[length:]
        digest, stamped = bundle.stamp_hash(patched.data)  # CFW Info's Hash line
        if stamped:
            print(f"CFW Info hash: {digest}")
        print(f"osos: {len(patched.data):#x} bytes (stock {len(osos):#x}), "
              f"checksum {pp502x.checksum(patched.data):#010x}")
        if not args.recipe_only:
            (out / "osos.bin").write_bytes(patched.data)
            written.append(out / "osos.bin")
    extra = rsrc = None
    if profile.get("pp_extra") or engine:
        extra = build_extra(args, fw, descriptor, profile, page_sources, {}, work.parent / "extra",
                            payload=work / "payload.elf", includes=[generated])
        (out / "CFW_EXTRA.BIN").write_bytes(extra)
        written.append(out / "CFW_EXTRA.BIN")
        if osos is not None:
            rsrc = bytearray(find_input(inputs, descriptor["rsrc"], f"stock {fw} rsrc image"))
            bundle.add_rsrc_file(rsrc, "CFW_EXTRA.BIN", extra, span=(0, len(rsrc)))
            if not args.recipe_only:
                (out / "rsrc.bin").write_bytes(rsrc)
                written.append(out / "rsrc.bin")
            print(f"CFW_EXTRA.BIN: {len(extra):,} bytes, in rsrc "
                  f"(checksum {pp502x.checksum(rsrc):#010x})")
        else:
            print(f"CFW_EXTRA.BIN: {len(extra):,} bytes")
    for path in written:
        print(f"sha256 {hashlib.sha256(path.read_bytes()).hexdigest()}  {path}")
    if args.emit_recipe:
        goldens = None
        if osos is not None:
            goldens = dict(
                patched_osos_sha256=hashlib.sha256(patched.data).hexdigest(),
                patched_rsrc_sha256=(hashlib.sha256(rsrc).hexdigest() if rsrc is not None
                                     else descriptor["rsrc"]["sha256"]),
                bundle_stamp=digest if stamped else "")
        recipe_path, _ = recipe_emit.emit_pp(
            out, fw=fw, profile_name=name, descriptor=descriptor, blob=blob, hooks=hooks,
            items=items, upto=upto, extra=extra, generator=f"bluewheel {git_revision()}",
            version=args.revision or git_version(), description=describe(base_description, args),
            rating=rating)
        record_recipe_goldens(args, recipe_path, goldens)
    return 0


# The Now Playing rating's star slots, per song-line View (no cover, cover;
# pp502x.NOW_PLAYING_LINES): src/pp/pp.h CFW_RATING_CENTRED, CFW_RATING_COVER.
RATING_SLOTS = (tuple(range(0x7ed9, 0x7ede)), tuple(range(0x7ed1, 0x7ed6)))


def pp_stand_in(descriptor, hooks):
    """A zero osos image of the stock size holding only the bytes each hook
    expects at its site (src/pp, sites.h): what --without-firmware places the
    payload and the hooks on, for their checks (sizes, overlaps, branch
    reach). The result is never written out."""
    data = bytearray(descriptor["osos"]["bytes"])
    for hook in hooks:
        offset = hook.address - descriptor["runtime_base"] + descriptor["load_offset"]
        data[offset : offset + len(hook.before)] = hook.before
    return bytes(data)


def record_recipe_goldens(args, recipe_path, goldens):
    """The recipe's goldens: those the build computed with the firmware, or,
    without it, the ones firmware/goldens.json recorded for exactly this
    build (toolkit/goldens.py), or none."""
    if goldens is not None:
        recipe_emit.fill_goldens(recipe_path, **goldens)
    else:
        why = goldens_file.fill(recipe_path, args.revision or git_version())
        print("goldens: from firmware/goldens.json" if why is None else f"goldens: left empty: {why}")
    print(f"recipe:  {recipe_path}")


def main(argv=None):
    """build.py: one set, or a batch (_main). With BLUEWHEEL_CLEAN_WORK=1 a
    set's scratch tree goes once the build succeeded; a failed one keeps it."""
    _scratch.clear()
    result = _main(argv)
    if result in (0, None) and cache.clean_work():
        import shutil
        for path in _scratch:
            shutil.rmtree(path, ignore_errors=True)
    _scratch.clear()
    return result


def _main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("profile", nargs="?",
                        help=f"one of {', '.join(PROFILES)}, or features joined by + "
                             f"({', '.join(FEATURES)})")
    parser.add_argument("--fw", choices=FIRMWARES)
    parser.add_argument("--version", action="store_true",
                        help="print the build version (in sysinfo's Bluewheel key): the "
                             "release tag at a release commit (v0.2.0), else a development "
                             "build (v0.2.1+dev-1a2b3c4); then exit")
    parser.add_argument("--features-json", action="store_true",
                        help="print the features installers combine (and their rules), then exit")
    parser.add_argument("--list-sets", action="store_true",
                        help="print what a release builds, as <fw>/<name>: the Classic's plugin "
                             "bases and the iPod Video's feature sets, with the +demo variants; "
                             "then exit")
    parser.add_argument("--recipe-only", action="store_true",
                        help="with --emit-recipe: don't write osos.bin and the firmware bundles "
                             "(installers build those from the recipe; saves ~180 MB a build)")
    parser.add_argument("--inputs", action="append", default=[], type=Path,
                        help="directory holding the stock MSE and plaintext osos.bin "
                             "(repeatable; default: every directory under inputs/)")
    parser.add_argument("--with", dest="addons", action="append", default=[], choices=ADDONS,
                        help="lba48: disks above 128 GiB on 1.1.2 (needs the 2.0.4 osos.bin "
                             "in --inputs)")
    parser.add_argument("--plugins", default="",
                        help=f"with the base profile: the plugins to put on the iPod, loaded at "
                             f"boot (plugins/ on the rsrc volume), joined by commas, or 'all' "
                             f"({', '.join(PLUGINS)})")
    parser.add_argument("--plugins-off", dest="plugins_off", default="",
                        help="with the base profile: plugins to put on the iPod switched off "
                             "(there, but not loaded)")
    parser.add_argument("--cross-prefix", dest="prefix", default="arm-none-eabi-")
    parser.add_argument("--high", action="store_true",
                        help="force the high section and heap push on a profile that has "
                             "neither (a device check of the mechanism; output <profile>+high)")
    parser.add_argument("--debug", action="store_true",
                        help="add the developer pages: Settings > CFW Info, "
                             "Bluetooth > Debug and Log (output <profile>+debug); on the "
                             "Classic it has the heap push of --high, so the stock resources "
                             "the pages clone stay out of the payload")
    parser.add_argument("--bt-log", action="store_true",
                        help="2.0.4: also save the Bluetooth Log to iPod_Control\\Device\\"
                             "CFWBTnn.TXT every few seconds (writes the data partition; implies "
                             "--debug; output <profile>+debug+btlog)")
    parser.add_argument("--plugin-fault", dest="plugin_fault", metavar="NAME:HOW",
                        help="for testing the loader, with the base profile and --plugins: NAME's file "
                             "is a plugin that fails (src/core/plugin_fault.c); HOW is init or ready "
                             "(it crashes there) or refuse. Never in a recipe; needs its own --out")
    parser.add_argument("--demo", action="store_true",
                        help="a pretend Bluetooth module (src/bt/bt_demo.c) in place of the "
                             "dock UART: the whole Bluetooth workflow with none wired "
                             "(output <profile>+demo)")
    parser.add_argument("--revision", help="text for CFW Info's Build line and the version "
                                           "(sysinfo's Bluewheel key, recipe.json; default: "
                                           "git)")
    parser.add_argument("--out", type=Path, default=ROOT / "build")
    parser.add_argument("--emit-recipe", dest="emit_recipe", action="store_true",
                        help="also emit recipe.json + payload blobs into the build dir, "
                             "the input wheelhouse's OSOS applier reads (no Apple bytes)")
    parser.add_argument("--without-firmware", dest="without_firmware", action="store_true",
                        help="build the recipe (implies --emit-recipe --recipe-only) without the "
                             "stock firmware, from firmware/<fw>/stock.json; its goldens stay "
                             "empty, as only a build with the firmware can compute them")
    parser.add_argument("--record-goldens", dest="record_goldens", action="store_true",
                        help="build every --list-sets set with the stock firmware and record "
                             "their goldens in firmware/goldens.json, so builds without the "
                             "firmware can pin their recipes; release builds only "
                             "(release.py runs it)")
    parser.add_argument("--verify-goldens", dest="verify_goldens", action="store_true",
                        help="build every --list-sets set (with the stock firmware, or "
                             "--without-firmware) and fail unless "
                             "each output is the one firmware/goldens.json recorded, at this "
                             "version")
    parser.add_argument("--sets", metavar="FILE",
                        help="build the sets FILE lists, one <fw>/<name> per line as "
                             "--list-sets prints them ('-': standard input), into --out, in "
                             "--jobs long-lived workers: the recipes only, with the stock "
                             "firmware (--inputs) or --without-firmware. An installer's batch: "
                             "the toolkit, the inputs and the caches are loaded once per worker, "
                             "not once per set")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2,
                        help="--sets / --record-goldens / --verify-goldens: builds at a time")
    parser.add_argument("--describe-stock", dest="describe_stock", action="store_true",
                        help="write firmware/<fw>/stock.json (every Classic firmware without "
                             "--fw) from the stock firmware in --inputs, then exit")
    args = parser.parse_args(argv)
    args.debug = args.debug or args.bt_log  # the Log page
    if args.version:
        print(args.revision or git_version())
        return 0
    if args.features_json:
        print(json.dumps(features_manifest(), indent=2))
        return 0
    if args.list_sets:
        print("\n".join(release_sets()))
        return 0
    inputs = args.inputs or sorted(p for p in (ROOT / "inputs").glob("*") if p.is_dir())
    if args.sets:
        lines = (sys.stdin if args.sets == "-" else open(args.sets)).read().split()
        targets = [line.split("/", 1) for line in lines if "/" in line]
        mode = ["--without-firmware"] if args.without_firmware else ["--emit-recipe", "--recipe-only"]
        build_every_set(args, args.out, mode, targets)
        return 0
    if args.record_goldens:
        return record_goldens(args)
    if args.verify_goldens:
        return verify_goldens(args)
    if args.describe_stock:
        if args.fw and args.fw not in CLASSIC:
            parser.error("--describe-stock is for the Classic firmwares")
        for fw in [args.fw] if args.fw else CLASSIC:
            describe_stock(fw, inputs)
        return 0
    if not args.profile or not args.fw:
        parser.error("a profile and --fw are needed")
    if args.without_firmware:
        args.emit_recipe = args.recipe_only = True
    if args.recipe_only and not args.emit_recipe:
        parser.error("--recipe-only goes with --emit-recipe")

    fw = args.fw
    try:
        args.profile, profile, base_description = resolve_profile(args.profile, fw)
    except ValueError as e:
        parser.error(str(e))
    if fw not in profile.get("firmwares", CLASSIC):
        parser.error(f"{args.profile} is not available on {fw}")
    if fw not in CLASSIC and (args.addons or args.high or args.bt_log):
        parser.error("--with, --high and --bt-log are for the Classic firmwares")
    chosen = {}  # plugin -> loaded at boot (False: on the iPod, switched off)
    for names, loaded in ((args.plugins, True), (args.plugins_off, False)):
        everything = [p for p in PLUGINS if "instead_of" not in PLUGINS[p]]
        for plugin_name in (everything if names == "all" else filter(None, names.split(","))):
            if plugin_name not in PLUGINS:
                parser.error(f"unknown plugin {plugin_name} (plugins: {', '.join(PLUGINS)})")
            if plugin_name in chosen:
                parser.error(f"{plugin_name} is in both --plugins and --plugins-off")
            if not loaded and PLUGINS[plugin_name].get("always"):
                parser.error(f"{plugin_name} is a system plugin: on the iPod it always loads, "
                             "so it is in --plugins or left out")
            if not loaded and PLUGINS[plugin_name].get("shared"):
                parser.error(f"{plugin_name} is there for the plugins that need it and is never "
                             "switched off: it is in --plugins or left out")
            chosen[plugin_name] = loaded
    if args.plugin_fault:
        fault, _, where = args.plugin_fault.partition(":")
        if not chosen.get(fault) or where not in ("init", "ready", "refuse"):
            parser.error("--plugin-fault takes a plugin in --plugins and init, ready or refuse: clicker:init")
        if args.emit_recipe or args.without_firmware or args.out == parser.get_default("out"):
            parser.error("--plugin-fault is for a test build: no recipe, and an --out of its own")
    # What a plugin needs (its spec's requires) goes on the iPod with it.
    for plugin_name in list(chosen):
        for needed in PLUGINS[plugin_name].get("requires", []):
            chosen.setdefault(needed, True)
    for plugin_name in chosen:
        other = PLUGINS[plugin_name].get("instead_of")
        if other in chosen:
            parser.error(f"{plugin_name} is {other} and more: an iPod gets one of the two")
    if chosen and "CFW_PLUGINS" not in (profile.get("defines") or []):
        parser.error(f"--plugins needs a profile with the plugin loader (base), not {args.profile}")
    if chosen and (args.emit_recipe or args.without_firmware):
        parser.error("a base's recipe lists every plugin for the installer to choose from; "
                     "--plugins and --plugins-off are for a bundle built here")
    # A base's plugins: the ones chosen, or for its recipe every one.
    base_plugins = (chosen or PLUGINS) if "CFW_PLUGINS" in (profile.get("defines") or []) else ()
    drivers = {"bt/bt_uart.c", "pp/uart.c"} & {*(profile.get("extra") or []),
                                                *(profile.get("pp_extra") or []),
                                                *(s for p in base_plugins for s in PLUGINS[p]["sources"])}
    if args.demo and not drivers:
        parser.error(f"--demo: {args.profile} has no Bluetooth worker")
    baked_in = (profile.get("addons", []) +
                profile.get("firmware_addons", {}).get(fw, []))
    addons = sorted(set(baked_in + args.addons))
    for addon in addons:
        if ADDONS[addon] != fw:
            parser.error(f"--with {addon} is for {ADDONS[addon]} only")
    if profile.get("high_sources") and not profile.get("high"):
        parser.error(f"{args.profile} has high_sources but no high section")
    if args.high:
        if profile["sources"] is None or profile.get("high"):
            parser.error(f"--high needs a payload profile without a high section")
        profile = heap_push(profile)
    if args.debug and fw in CLASSIC and profile["sources"] is not None:
        # CFW Info's page clones stock resources, so every debug build has
        # menus: heap push keeps their bytes out of the payload.
        profile = heap_push(profile)
    args.prefix = compile.find_toolchain(args.prefix)
    descriptor = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
    if descriptor.get("family") == "pp502x":
        osos = (None if args.without_firmware else
                find_input(inputs, descriptor["osos"], f"stock {fw} osos image"))
        return build_pp(args, fw, descriptor, profile, osos, inputs, base_description)
    if args.without_firmware:
        if profile["sources"] is None:
            print("emit-recipe: skipped (profile has no payload)")
            return 0
        known = stock.Stock(ROOT, fw, descriptor)
        osos = stock_mse = None
        bank = known.bank()
    else:
        osos = find_input(inputs, descriptor["osos"], f"plaintext {fw} osos.bin")
        stock_mse = find_input(inputs, descriptor["mse"], f"stock MSE {descriptor['mse']['name']}",
                               mapped=True)
        bank = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                          descriptor["resource_bank"]["header"])

    name = "+".join([args.profile, *(a for a in addons if a not in baked_in),
                     *(["high"] if args.high else []), *(["debug"] if args.debug else []),
                     *(["btlog"] if args.bt_log else []), *(["demo"] if args.demo else [])])
    args.build_name = name  # sysinfo's plist value
    out = args.out / fw / name
    work = WORK_DIR / fw / name
    _scratch.append(work)
    (work / "payload").mkdir(parents=True, exist_ok=True)
    out.mkdir(parents=True, exist_ok=True)

    extra = None
    if profile["sources"] is not None:
        blob, hooks, generated, layout = build_payload(args, fw, descriptor, profile, bank,
                                                       work / "payload")
        # Without the firmware, the placement's checks run on a stand-in.
        patched = image.Image(osos if osos is not None else stock.stand_in(descriptor, hooks),
                              descriptor["load_offset"])
        used, reserved = image.place_payload(patched, blob.code, blob.symbols)
        image.apply_hooks(patched, hooks, blob.symbols)
        print(f"payload: {used:,} / {reserved:,} bytes of the dead zone, {len(hooks)} hooks")
        if blob.high:
            body = image.place_high(patched, blob.high, blob.symbols,
                                    descriptor["relocator_tail"], descriptor["bss_end"])
            tail = blob.symbols["__high_bss_end"] - blob.symbols["__high_end"]
            print(f"high: {len(blob.high):,} bytes" + (f" + {tail:,} NOLOAD" if tail else "") +
                  f" at {layout['CFW_HIGH_BASE']:#x}; "
                  f"CFW_EXTRA at {layout['CFW_EXTRA_LOAD_ADDR']:#x}, heap from "
                  f"{layout['CFW_HEAP_PUSH_TO']:#x}; OSOS body {body / 0x100000:.0f} MiB")
        if "extra" in profile:
            extra = build_extra(args, fw, descriptor, profile, generated, layout,
                                work / "extra")
            (out / "CFW_EXTRA.BIN").write_bytes(extra)
            print(f"CFW_EXTRA.BIN: {len(extra):,} bytes")
    else:
        patched = image.Image(osos, descriptor["load_offset"])
    # The bundle gets the chosen plugins; a base's recipe lists every plugin,
    # each a blob beside it, for the installer to choose from (recipe.py).
    listed = "CFW_PLUGINS" in (profile.get("defines") or []) and args.emit_recipe
    # A feature's debug sidecar goes with it when the debug plugin goes too.
    with_debug = any(PLUGINS[p].get("debug") for p in chosen)
    plugins, files = [], {}  # files: what goes into the bundle's plugins/
    for plugin_name in (p for p in PLUGINS if listed or p in chosen):  # in load order
        built = build_plugin(args, fw, descriptor, plugin_name, work / "plugins" / plugin_name,
                             bank)
        both = [built]
        if "sidecar" in PLUGINS[plugin_name] and (listed or with_debug):
            built.sidecar = build_plugin(args, fw, descriptor, plugin_name,
                                         work / "plugins" / (plugin_name + "-debug"), bank,
                                         parent=built)
            both.append(built.sidecar)
        plugins.append(built)
        for one in both:
            if osos is not None:
                plugin_file.check_sites(one, osos, descriptor["load_offset"], image.RUNTIME_BASE)
            plugin_file.check_overlaps([("the base", hooks), (one.name, one.hooks)])
            where = "for the recipe"
            if plugin_name in chosen:
                where = "loaded at boot" if chosen[plugin_name] else "switched off"
                files[one.name + plugin_file.SUFFIX] = one.data
            print(f"plugin {one.name}: {len(one.data):,} bytes ({len(one.image):,} image, "
                  f"{one.bss_size:,} BSS, {len(one.relocs)} relocations, {len(one.hooks)} "
                  f"hooks), {where}")
    # Plugins loaded together may not patch the same word: the loader would
    # refuse the second.
    plugin_file.check_overlaps([(one.name, one.hooks) for p in plugins if chosen.get(p.name)
                                for one in (p, p.sidecar) if one])
    if files:
        (out / plugin_file.DIRECTORY).mkdir(exist_ok=True)
    for stale in (out / plugin_file.DIRECTORY).glob("*" + plugin_file.SUFFIX):
        if stale.name not in files:  # of an earlier build
            stale.unlink()
    for file_name, data in files.items():
        (out / plugin_file.DIRECTORY / file_name).write_bytes(data)
    lba48_op = None
    if "lba48" in addons and args.without_firmware:
        lba48_op = known.lba48()
        print("lba48: from stock.json (the installer copies the 2.0.4 bodies)")
    elif "lba48" in addons:
        donor = json.loads((ROOT / "firmware/2.0.4/firmware.json").read_text())["osos"]
        donor_bytes = find_input(inputs, donor, "plaintext 2.0.4 osos.bin (lba48 donor)")
        lba48.apply(patched, donor_bytes)
        lba48_op = lba48.describe(donor_bytes, donor)
        print("lba48: 2.0.4 PATA read/write bodies and IDENTIFY thunk applied")
    if not args.recipe_only:
        (out / "osos.bin").write_bytes(patched.data)
    if args.without_firmware:
        emit_recipe(args, fw, name, out, descriptor, profile, blob, hooks, extra, lba48_op,
                    base_description, goldens=None, plugins=plugins if listed else ())
        return 0

    # Into this process's one bundle buffer (bundle.assemble): a batch worker
    # builds set after set without faulting in a fresh ~100 MB each time.
    try:
        mse = bundle.assemble(stock_mse, patched.data, into=_MSE_BUFFER)
    except BufferError:  # still viewed from an earlier set: a fresh one
        mse = bundle.assemble(stock_mse, patched.data)
    if extra is not None:
        bundle.add_rsrc_file(mse, "CFW_EXTRA.BIN", extra)
    for file_name, data in files.items():
        bundle.add_rsrc_path(mse, f"{plugin_file.DIRECTORY}/{file_name}", data)
    if "CFW_PLUGINS" in (profile.get("defines") or []):
        # The store the iPod starts with: the plugins put there switched off.
        plugin_file.seed_store(mse, sum(1 << PROFILE_BITS[p] for p, on in chosen.items() if not on))
    if (("bluetooth.ui" in profile.get("ui", []) or any(PLUGINS[p].get("cjk_glyphs") for p in chosen))
            and fw in SIGNAL_METER_FIRMWARES):
        # The signal meter (Devices rows, right panel), baked by the font
        # preflight hook (cfw_next_screen). With the Bluetooth plugin too.
        for ppem in (16, 11):
            bundle.patch_rsrc_file(mse, f"Resources/Fonts/CJK{ppem}.ttf",
                                   lambda font, ppem=ppem: glyphs.patch_cjk(font, ppem))
    digest, stamped, bundle_hash = bundle.stamp_bundle(mse)
    target = out / f"firmware-{name}.mse"
    if not args.recipe_only:
        target.write_bytes(mse)
        current = out / f"firmware-{name}-{digest}.mse"
        current.write_bytes(mse)
        # Keep only this build's hash-named copy (each is ~90 MB).
        for old in out.glob(f"firmware-{name}-*.mse"):
            if old != current and re.fullmatch(rf"firmware-{re.escape(name)}-[0-9a-f]{{16}}\.mse", old.name):
                old.unlink()
    for component, start, length in bundle.components(mse):
        print(f"  {component}: offset {start:#09x} length {length:#09x}")
    print(f"CFW Info hash: {digest}" + ("" if stamped else " (no CFW Info page in this build)"))
    if not args.recipe_only:
        for path in [target] + ([out / "CFW_EXTRA.BIN"] if extra else []):
            print(f"sha256 {hashlib.sha256(path.read_bytes()).hexdigest()}  {path}")

    if args.emit_recipe:
        if profile["sources"] is None:
            print("emit-recipe: skipped (profile has no payload)")
        else:
            emit_recipe(args, fw, name, out, descriptor, profile, blob, hooks, extra, lba48_op,
                        base_description,
                        goldens=dict(patched_osos_sha256=hashlib.sha256(patched.data).hexdigest(),
                                     bundle_sha512_256=bundle_hash,
                                     bundle_stamp=digest if stamped else ""),
                        plugins=plugins if listed else ())


def plugins_manifest(plugins, out):
    """A base recipe's `plugins`: each plugin of the firmware as a blob beside
    recipe.json and what an installer shows and checks of it. The installer
    puts the ones the user wants into the rsrc volume,
    <directory>/<name><suffix>; those to keep there switched off get their
    bit set in the store's record, which it writes at the store's offset of
    the bundle (toolkit/plugin.py pack_store; no record: none switched off).
    The goldens are the base's alone, each plugin answering for itself with
    its sha256. A plugin's `sidecar` is its debug code, a file of its own
    (<name>-debug<suffix>) to put beside it when the debug plugin goes on the
    iPod too."""
    def blob_of(built):
        blob = f"plugin-{built.name}{plugin_file.SUFFIX}"
        (out / blob).write_bytes(built.data)
        return {"blob": blob, "size": len(built.data),
                "sha256": hashlib.sha256(built.data).hexdigest(),
                # What it takes of OSOS's heap while loaded.
                "ram": len(built.image) + built.bss_size + plugin_file.HOOK.size * len(built.hooks)}

    files = []
    for built in plugins:
        files.append({
            "name": built.name, "bit": PROFILE_BITS[built.name],
            "title": PLUGINS[built.name].get("title") or FEATURE_TITLES[built.name],
            "description": (PLUGINS[built.name].get("description")
                            or FEATURE_DESCRIPTIONS[built.name]),
            # A system plugin: put there or left out, never switched off.
            "always": bool(PLUGINS[built.name].get("always")),
            # The plugins this one needs on the iPod with it, and whether it
            # is one that is only there for others: put there with them, with
            # no switch of its own.
            **({"requires": PLUGINS[built.name]["requires"]}
               if "requires" in PLUGINS[built.name] else {}),
            **({"shared": True} if PLUGINS[built.name].get("shared") else {}),
            # The plugin while it is loaded its sidecars are: an installer's debug switch.
            "debug": bool(PLUGINS[built.name].get("debug")),
            # The plugin this one stands in for: an iPod gets one of the two.
            **({"instead_of": PLUGINS[built.name]["instead_of"]}
               if "instead_of" in PLUGINS[built.name] else {}),
            # What the bundle needs beside the plugin's file when it goes on
            # the iPod: the signal meter's glyphs in the CJK fonts, the op a
            # Bluetooth build's recipe has (mse_ops cjk_glyphs).
            **({"cjk_glyphs": {"font": "Resources/Fonts/CJK{ppem}.ttf", "ppems": [16, 11]}}
               if PLUGINS[built.name].get("cjk_glyphs") else {}),
            **blob_of(built),
            **({"sidecar": blob_of(built.sidecar)} if built.sidecar else {}),
        })
    return {"schema": "bluewheel-plugins-v1", "directory": plugin_file.DIRECTORY,
            "suffix": plugin_file.SUFFIX,
            "store": {"offset": plugin_file.STORE_OFFSET, "version": plugin_file.STORE_VERSION},
            "safe_file": plugin_file.SAFE_FILE, "files": files}


def emit_recipe(args, fw, name, out, descriptor, profile, blob, hooks, extra, lba48_op,
                base_description, goldens, plugins=()):
    """recipe.json + blobs for wheelhouse. `goldens`: the patched osos.bin's
    and the bundle's sha256, or None without the firmware (left empty).
    `plugins`: a base's plugins, each built (plugins_manifest)."""
    # Describe the MSE-level transform the Classic path runs (bundle.assemble
    # + optional add_rsrc_file + optional patch_rsrc_file over bluetooth.ui's
    # CJK sizes + stamp_hash). wheelhouse replays this list in Go.
    mse_ops = {
        "drop": ["aupd"],
        "osos_format": 4,
        "stamp_hash": True,
    }
    if extra is not None:
        mse_ops["rsrc_add"] = {"name": "CFW_EXTRA.BIN", "blob": "CFW_EXTRA.BIN"}
    if "bluetooth.ui" in profile.get("ui", []) and fw in SIGNAL_METER_FIRMWARES:
        mse_ops["cjk_glyphs"] = {
            "font": "Resources/Fonts/CJK{ppem}.ttf",
            "ppems": [16, 11],
        }
    recipe_path, _ = recipe_emit.emit(
        out,
        fw=fw,
        profile_name=name,
        descriptor=descriptor,
        blob=blob,
        hooks=hooks,
        extra=extra,
        mse_ops=mse_ops,
        generator=f"bluewheel {git_revision()}",
        version=args.revision or git_version(),
        lba48=lba48_op,
        description=describe(base_description, args),
        plugins=plugins_manifest(plugins, out) if plugins else None,
    )
    record_recipe_goldens(args, recipe_path, goldens)


def _build_one(argv):
    """One build_every_set target, in a worker process: build.py's main with
    `argv`, its output captured. Returns (ok, output)."""
    import contextlib
    import io
    out = io.StringIO()
    try:
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = main(argv)
    except SystemExit as e:  # parser errors and the toolkit's SystemExit("...")
        if isinstance(e.code, str):
            out.write(e.code + "\n")
            code = 1
        else:
            code = e.code or 0
    except Exception:  # noqa: BLE001 - reported with the target's name
        import traceback
        out.write(traceback.format_exc())
        code = 1
    return code in (0, None), out.getvalue()


# A set name's parts that are build.py flags (--demo, ...), not features.
SET_FLAGS = {"demo": "--demo", "high": "--high", "debug": "--debug", "btlog": "--bt-log"}


def build_every_set(args, work, mode, targets=None):
    """Every --list-sets set (or `targets`, [fw, name] pairs) into
    work/<fw>/<name>, `mode` the build.py flags for each (--emit-recipe
    --recipe-only, or --without-firmware). `jobs` long-lived worker
    processes run main() in-process, one set after another: each reads the
    stock inputs and imports the toolkit once, where a process per set did
    that 400 times, and reuses its bundle buffer (bundle.assemble)."""
    import concurrent.futures
    import multiprocessing
    if targets is None:
        targets = [line.split("/", 1) for line in subprocess.run(
            [sys.executable, str(ROOT / "build.py"), "--list-sets"], text=True,
            capture_output=True, check=True).stdout.split()]
    passthrough = [] if "--without-firmware" in mode else [
        a for i in args.inputs for a in ("--inputs", str(i))]
    passthrough += ["--revision", args.revision] if args.revision else []

    def argv(target):
        fw, name = target
        parts = name.split("+")
        flags = [SET_FLAGS[p] for p in parts if p in SET_FLAGS]
        if parts[0] == "base":  # the plugins' base: no feature set, its addons are --with
            flags += [a for p in parts[1:] if p in ADDONS for a in ("--with", p)]
            return ["base", "--fw", fw, *flags, *mode, "--out", str(work), *passthrough]
        base = "+".join(p for p in parts if p not in SET_FLAGS) or "core"
        return [base, "--fw", fw, *flags, *mode, "--out", str(work), *passthrough]

    # fork: the workers start from this process, toolkit already imported.
    # Each worker's share of the CPUs for one set's compiles (toolkit/compile.py).
    os.environ.setdefault("BLUEWHEEL_COMPILE_THREADS",
                          str(max(1, (os.cpu_count() or 1) // max(1, args.jobs))))
    context = multiprocessing.get_context("fork")
    with concurrent.futures.ProcessPoolExecutor(max(1, args.jobs), mp_context=context) as pool:
        for done, (target, (ok, output)) in enumerate(
                zip(targets, pool.map(_build_one, map(argv, targets))), 1):
            if not ok:
                raise SystemExit(f"{target[0]}/{target[1]}:\n{output}")
            print(f"[{done}/{len(targets)}] {target[0]}/{target[1]}", flush=True)


def record_goldens(args):
    """--record-goldens: every set, built with the firmware, into a scratch
    tree; then firmware/goldens.json from it. Only for a release: release.py
    runs it with --revision <the release>, before tagging."""
    import shutil
    import tempfile
    version = args.revision or git_version()
    if not bw_version.is_release(version):
        raise SystemExit(f"--record-goldens: {version} is not a release; goldens are recorded "
                         "only at a release: python3 release.py vMAJOR.MINOR.PATCH")
    work = Path(tempfile.mkdtemp(prefix="bluewheel-goldens-"))
    try:
        build_every_set(args, work, ["--emit-recipe", "--recipe-only"])
        count = goldens_file.collect(work, version)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print(f"{goldens_file.PATH.relative_to(ROOT)}: {count} recipes at {version}")
    return 0


def verify_goldens(args):
    """--verify-goldens: every set rebuilt into a scratch tree, each checked
    against firmware/goldens.json (toolkit/goldens.py verify). With
    --without-firmware, the recipes' fingerprints and
    the goldens they took; with the firmware, the goldens too."""
    import shutil
    import tempfile
    version = args.revision or git_version()
    recorded = goldens_file.recorded_version()
    if recorded != version:
        raise SystemExit(f"--verify-goldens: {goldens_file.PATH.relative_to(ROOT)} is for "
                         f"{recorded}, this build is {version}")
    with_firmware = not args.without_firmware
    work = Path(tempfile.mkdtemp(prefix="bluewheel-verify-"))
    try:
        build_every_set(args, work, ["--emit-recipe", "--recipe-only"] if with_firmware
                        else ["--without-firmware"])
        problems, count = goldens_file.verify(work, version, with_firmware)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    how = "with the firmware" if with_firmware else "without the firmware"
    if problems:
        print(f"--verify-goldens: {len(problems)} of the recorded builds differ ({how}):",
              file=sys.stderr)
        for problem in problems:
            print(f"  {problem}", file=sys.stderr)
        return 1
    print(f"{goldens_file.PATH.relative_to(ROOT)}: all {count} recipes reproduce at {version} "
          f"({how})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
