# ipod-classic-bluewheel

Bluetooth for the iPod Classic's own firmware. The iPod's I2S audio feeds a Feasycom
FSC-BT1036 module that is controlled over the 30-pin dock UART, and the module is
driven from a new **Settings › Bluetooth** menu built from Apple's native UI. A few
small extras come along for the ride.

It patches Apple's plaintext OSOS (1.1.2 on the 6G, 2.0.4 on the late-2009 160 GB,
2.0.5 on the 2012 160 GB)
and boots it through [freeboot](https://github.com/d3vil-st/ipod-classic-freeboot)'s patched ONB, which
accepts a plaintext OSOS on the firmware partition. On the Classic every
feature is a plugin: one firmware loads them from files, and Settings › Plugins
switches each on and off.

> **To put this on your iPod, use
> [WheelHouse](https://github.com/d3vil-st/ipod-classic-wheelhouse)**, the app
> that installs it, updates it and puts Apple's firmware back. This repository
> is the firmware's source, and this page is for those who build it themselves.
>
> **At your own risk.** This replaces the firmware of a device Apple no longer
> supports, and a failed or interrupted flash can leave an iPod that does not
> start. Back up your music first. The Bluetooth board
> means soldering inside the iPod. There is no warranty of any kind (see
> [License](#license)). [If the iPod does not start](#if-the-ipod-does-not-start)
> says what to do then.

## Features

On the Classic these are plugins, and a release is one base firmware per iPod
firmware with the plugins as files ([Plugins](#plugins)). On the iPod Video
(1.3) they are compiled in, in any combination ([Feature sets](#feature-sets)).
The names are `build.py`'s profiles too: it still builds a Classic firmware
with a feature compiled in, for development and the tests; releases have none.

| Profile | What it adds |
|---|---|
| `bt` | Settings › Bluetooth: power, Devices (paired devices, a Search page that scans on entry and lists audio devices only, per-device Connect / Forget), Settings (Name: "iPod Classic" or the iPod's iTunes name; Connect to Last Device; Audio Source line-out / I2S; Forget All Devices), iPod volume → headset, headset buttons → playback, wired headphones in the jack turn Bluetooth off (Power reads "Headphones" and still turns it on; unplugging brings it back), sleep and disk-mode handling (while Bluetooth is on, deep sleep comes 10 minutes after the iPod sleeps instead of 30; the Classic). The page has a Settings-style right panel (Bluetooth icon and live state: the connected device by name, while its row just says On; also shown when you rest on the row in Settings). A Bluetooth icon in the status bar, left of Play: grey On, blue Connected, crossed Missing. Output is held at 44.1 kHz while a Bluetooth link is up. Menus come in all 20 iPod languages (`src/ui/bluetooth.l10n`). |
| `ble` | Experimental: `bt` plus Bluetooth › Settings › Enable BLE (off by default). On, the module's BLE GATT server lets a phone app (served over HTTPS; Chrome, or Bluefy on iPhone) show Now Playing (title, artist, album, position, battery, the headphones' name) and control play/pause, next, previous, seek and volume. There is no pairing on this link yet: anyone in range can connect while it is on. |
| `core` | The framework alone |
| `albumyear` | "{Year} - {Album}" in album lists, "{Album} ({Year})" on Now Playing |
| `clicker` | Settings › Clicker cycles Off / Speaker / Headphones / Both |
| `resampler` | Every track plays out at 44.1 kHz through OSOS's own resampler |
| `clock24` | The Classic: the Now Playing idle clock (big digits and battery) follows Settings › Date & Time › 24 Hour Clock |
| `lba` | 1.1.2 only: stock firmware plus the LBA48 patch for disks above 128 GiB |
| `sysinfo` | Opt-in, not in `full` (but on 1.3): the iPod names its build to a connected computer. SysInfoExtended (the device-info plist hosts read with SCSI INQUIRY, VPD pages 0xC0 and 0xC2 on) gets one key, `Bluewheel`, a `<string>` fixed at build time with its fields joined by `+`: the version (see [Versions and releases](#versions-and-releases); `--revision` overrides it), the build's name as a bitmask in decimal (one bit per feature, variant and flag, e.g. `272` = `clicker+sysinfo`, `318` = `albumyear+ble+clicker+clock24+formats+sysinfo`; see `--features-json`) and, on a development build only, `dev-<commit>` (`dev-<commit>-dirty` with uncommitted changes to the build inputs): `v0.2.0+318` for a release, `v0.1.2+318+dev-1b4e264` for a development build. So a release build's bytes change only from one release to the next. `flash.py` prints it, the bitmask decoded to its name. |
| `usbdac` | Settings › USB Mode, Disk or Audio (after Bluetooth, else after About; resting on it shows a USB panel; in all 20 iPod languages, `src/ui/usb_dac.l10n`). Audio: the iPod connects to a computer as a USB sound card instead of a disk: 16-bit stereo up to 48 kHz to the headphone output; the computer's volume and the wheel share the iPod volume both ways (Windows, which doesn't re-read a sound card's volume, gets volume keys from the wheel and sets the iPod's by them); Select or the computer mutes; Play/Pause, Next and Previous are the computer's media keys. A screen like disk mode's (status, format, a volume bar) holds the iPod while connected; Menu does nothing until the cable comes out; the iPod's own playback pauses on connect, and the screen's status bar shows the Bluetooth icon. With Bluetooth on when the cable goes in, the DAC offers 44.1 kHz alone, the rate the module takes over I2S (decided per connect: replug after turning Bluetooth on or off). Disk (or switched back and the cable replugged): disk mode as usual. The DAC connects at USB full speed (Audio Class 1 as the class defines it) as 05ac:1361 (provisional ID). Tested on 2.0.4 with Linux and macOS, and on 1.1.2 as a plugin with Linux and Windows. |
| `full` | Everything compiled into one bundle (the Classic: for development): `bt`, `albumyear`, `clicker`, the resampler lock (only while a Bluetooth link is up), `formats`, `ble`'s companion, `clock24`, `usbdac` and `waveform`; on 1.1.2 also the LBA48 patch |
| `formats` | FLAC, Opus, Vorbis. On the Classic, FLAC, Ogg Opus and Ogg Vorbis tracks play like the formats the iPod already knows, seeking included, decoded by programs of ours on the iPod's audio DSP (see [FLAC, Opus, Vorbis](#flac-opus-vorbis) for what each takes). On 1.3, FLAC: Rockbox's decoder behind a WAV track's file reads, up to 48 kHz / 24-bit. Copy the tracks with `gpod-cp -L`. |
| `rating` | 1.3 only, opt-in (in `full` there, which has everything): Now Playing shows the track's rating as blue stars under the album, as the Classic shows it (none for an unrated track). |
| `nowplaying` | 1.3 only: Select on Now Playing cycles the scrubber, seeking and the rating, without the album art page and the lyrics. |
| `waveform` | The Classic, in `full` (not in `default`): Now Playing's position bar shows a music track's loudness waveform, drawn from the stock bar's own images (the fill up to the playhead, the unfilled bar after it), when the track has one in the iPod's WaveformDB: `iPod_Control/Waveforms/WaveformDB`, an index by iTunesDB id and NTWV v1 records in one file (`src/features/waveform.h`). Seeking fades the waveform and puts the stock seek knob at the playhead; chapter marks stay. Podcasts, audiobooks, videos and other tracks keep the stock bar. The waveforms load the way the artwork does, on OSOS's artwork task at a track change: the playing track's and its neighbours' in the play queue, so Next and Previous rarely wait for the disk. A music track without a waveform learns one from its own playback: as it plays, the waveform heard so far takes the stock bar's place, and a track heard to its end gets its record added to the WaveformDB (a new file written beside it, then put in its place), so it shows its waveform from then on. A seek, fast-forward or rewind teaches it nothing: after a jump, playback counts again once it has run on for 0.8 s (fast-forward plays bits of the track shorter than that between its jumps). |

On 1.1.2, `--with lba48` adds that disk patch to any profile, the plugins' base included.

### FLAC, Opus, Vorbis

On the Classic (1.1.2, 2.0.4, 2.0.5) `formats` gives three kinds of track an
audio source of their own; the decoding runs on the iPod's audio DSP, in place
of its AAC decoder, by programs written for it here (`toolkit/sm1/`: the
build makes them and takes only the images that were checked on a device).
The ARM reads the file and hands the DSP whole frames or packets (and, for
Vorbis, the stream's setup table, made of its headers).

| Format | What plays | Not taken (the track does not open) |
|---|---|---|
| FLAC (`.flac`) | 8 to 24 bits (16 come out), mono or stereo, blocks up to 4,096 samples | more than two channels, larger blocks |
| Ogg Opus | CELT-only streams of one 20 ms frame a packet, mono or stereo (what encoders make for music by default), any bit rate | SILK and hybrid frames (speech modes, low bitrates), other frame lengths, several frames a packet, more than two channels |
| Ogg Vorbis | mono or stereo, blocks of 256 / 2,048 samples (every encoder's choice at 44.1 and 48 kHz), floor 1 | floor 0 (encoders before 2001), other block sizes, more than two channels |

All three: sample rates 8, 11.025, 12, 16, 22.05, 24, 32, 44.1 and 48 kHz (the
iPod's codec has a clock for these; Opus is always 48 kHz); a track at any
other rate, 88.2 / 96 kHz included, does not open. The tools that fill the
iPod's database take `.flac` files only, so an Ogg file may carry that name:
the content decides. Tags and artwork are the database's, as for any track,
and so are FLAC's gapless joins. Opus and Vorbis tracks follow each other
without a gap by what the file itself says, to the sample.

OSOS 1.1.2 clocks the DSP at 27 MHz. A track that needs more plays with the
DSP faster, at the lower of two speeds that keeps pace: 36 MHz (divider 3) for
Opus up to 320 kb/s on average and moderate FLAC predictor orders, 54 MHz
(divider 2, what 2.0.4 and 2.0.5 themselves set on the same hardware) above
that - Opus above 176 kb/s on average and FLAC frames whose predictor order is
above 18 (more than 16 bits at 48 kHz), 21 (at 44.1 kHz) or 30 (16 bits at
48 kHz) need either. OSOS's own request keeps its fastest power level while
such a track plays, and the DSP's divider is set before each of its packets
(where 2.0.4 and 2.0.5 already run it as fast, it is left alone). Every other
track runs at OSOS's clock, as before.

On the iPod Video (1.3) `formats` is FLAC alone, decoded on the ARM; Opus and
Vorbis are planned there.

On 1.3 (the iPod Video 5G/5.5G, `--fw 1.3`) the profiles so far are `core`,
`albumyear`, `bt`, `clicker`, `formats`, `nowplaying`, `sysinfo`, `rating` and `full`
(all seven); see
[Feature sets](#feature-sets) for what `bt` does
there so far.

### Feature sets

On the iPod Video (1.3) installers let users pick features, and any valid set
of them builds by name, features joined by `+`:

```sh
python3 build.py bt+clicker+formats --fw 1.3 --emit-recipe
```

On the Classic installers pick plugins instead. Its feature sets build the same
way for development, and are in no release since v1.0.0.

`build.py` merges the features' own profiles: the union of their sources,
menus, hooks and defines (`compose`). One feature alone is exactly its
profile. The set of everything but the opt-in `sysinfo` is byte-identical to `full`
on the Classic; on 1.3 `full` is the set of all seven features
(`tests/test_features.py`, plus `tests/golden.json`).

The rules:
- at most one of `bt` / `ble`;
- `resampler` only without Bluetooth, since Bluetooth carries the lock
  itself;
- `+demo` only with Bluetooth.

On 1.3 (the iPod Video 5.5G) the sets are what its
port offers (`PP_FEATURES`): `albumyear`, `bt`, `clicker`, `formats`, `nowplaying`,
`sysinfo` and `rating`, so 128 sets from `core` to
`albumyear+bt+clicker+formats+nowplaying+rating+sysinfo`, plus `+demo` for the `bt`
sets; `full` there is all seven, the opt-ins included (`FULL_OPT_IN`), and
names itself in sysinfo by those features. `formats` on 1.3 is FLAC, decoded in CFW_EXTRA
behind the file reads of a WAV track. `rating` is
1.3's own (the Classic shows the rating already): copies of Now Playing's
song-line Views with five star slots, which the payload fills. `bt` on 1.3 is the Classic's Bluetooth worker and
menu (`src/bt`, `bluetooth.ui` as flat pages) over a 1.3 layer (`src/pp`), in
CFW_EXTRA.BIN on the rsrc volume; `ble` stays the Classic's. `sysinfo` on 1.3 is the
Classic's own source with the same key, hooked into 1.3's plist builder. Their recipes (schema `bluewheel-pp502x-recipe-v1`;
`v2` for sets with `rating`, which also carry the View copies as an operation
on the user's osos;
`toolkit/recipe.py` `emit_pp`) are replayed on Apple's own 1.3 osos and rsrc
images, which the IPSW holds: the payload, the hooks, the Settings-menu
splice as an operation on the user's osos (the rows are copied from it, the
recipe has only their numbers), CFW_EXTRA.BIN into rsrc's FAT12 volume, and
goldens for the osos and rsrc images.
- `--list-sets` prints what a release builds and records: 1.3's sets and the
  Classic's plugin bases, 200 in all.
- `--features-json` prints the titles, descriptions and rules installers
  show. It is committed as `firmware/features.json`, which installers embed;
  a test keeps it current. Each feature, variant (`demo`) and developer flag
  (`flags`: `high`, `debug`, `btlog`) has a `bit`, its bit in the mask in
  `sysinfo`'s `Bluewheel` key: an installer decodes the mask to the name, the
  features in alphabetical order, then the variant and flags in bit order.
  The bits come from `PROFILE_BITS` in `build.py`, a fixed table, never
  from list order. They are append-only: a bit is never reused or
  renumbered, even for a feature that goes away (an iPod keeps reporting
  the build it runs), and a new feature takes the next free bit
  (`tests/test_features.py` pins them). An installer that meets a bit it
  doesn't know is looking at a newer build. A Classic with a release up to
  v0.8.1 still reports the set it was built as.
- `--recipe-only` (with `--emit-recipe`) skips the ~180 MB of firmware
  files a build otherwise writes.
- `recipe.json` carries `bluewheel_version`, the version a `sysinfo` build
  reports in its `Bluewheel` key (`--revision` overrides both). An
  installer compares it and the features with the key to tell whether an
  iPod runs the build it would install, or an older one. `--version` prints the version
  ([Versions and releases](#versions-and-releases)).
- `--record-goldens` builds each of those with the stock firmware and records
  their goldens in `firmware/goldens.json`: hashes only, no Apple bytes.
  Only for a release: `release.py` runs it. A `--without-firmware` build
  then takes its goldens from that file, but only for the same version and
  byte-identical output. A development build, a different compiler, or a
  change since, leaves them empty, and installers refuse the recipe.
- `--verify-goldens` rebuilds them and fails unless each one is the
  build `firmware/goldens.json` recorded, at this version: with the stock
  firmware, the goldens too; with `--without-firmware`, the recipes and the
  goldens they take from the file.
- `--sets FILE` builds many sets at once (one `<fw>/<name>` per line, as
  `--list-sets` prints them; `-` for standard input) into `--out`, in
  `--jobs` long-lived workers that load the toolkit, the inputs and the
  caches once: recipes only, with the firmware or `--without-firmware`.
  Installers build their recipes this way.
- `--without-firmware` builds the recipe (implying both flags above) with no
  Apple input at all. What the build needs to know about the stock
  firmware is committed as `firmware/<fw>/stock.json`: where the stock
  resources the menus clone sit and the few words of each the generator
  reads (counts, sizes, kinds, IDs), a hash of each stock string with its
  ID, and the hashes of lba48's 2.0.4 code. Their bytes stay out of the
  payload anyway: a heap-push build copies them from the user's firmware at
  runtime. The recipe's goldens (the patched osos.bin's and the bundle's
  hash) stay empty, as only a build with the firmware can compute them; so
  do the checks on Apple's bytes (dead zone, hook sites), which the
  installer runs on the user's firmware. Every build with menus is
  heap-push (debug builds too), which is what keeps stock bytes out of its
  payload.
- `--describe-stock` writes `stock.json` from the firmware in `--inputs`
  and checks that a build replaying it generates the same menus; a test
  keeps it current. Run it after a menu change that clones another stock
  resource, which a `--without-firmware` build reports.

Developer builds (output directory `<profile>+debug`, `<profile>+debug+btlog`,
`<profile>+demo`):

- `--debug` adds Settings › CFW Info (build, bundle hash, loader status) and
  Bluetooth › Debug (live module state, UART counters) and › Log (the last AT
  lines). Release builds have none of these rows. On the Classic a debug
  build always has the heap push (as `--high` gives it): CFW Info's page
  clones stock resources, and the heap push is what rebuilds them from the
  firmware at boot rather than carrying their bytes in the payload.
- `--bt-log` (implies `--debug`, 2.0.4) also saves the Bluetooth Log to
  `iPod_Control\Device\CFWBTnn.TXT`, one file per boot, every few seconds while
  it grows; it writes the data partition, so only for device investigations.
- `--demo` (profiles with Bluetooth, every firmware) answers the worker from a
  pretend module (`src/bt/bt_demo.c`) instead of the dock UART, so the whole
  Bluetooth workflow runs with nothing wired: Bluetooth on, Search (three demo
  devices, one out of range), connect and pair, the Device page, Disconnect,
  Forget, the Settings rows. Pairings last until the iPod restarts. Flash with
  the same flags: `python3 flash.py full --debug --demo`.

## Plugins

How the features get onto a Classic. One firmware per iPod firmware, the `base`:
the framework and a loader, with no feature of its own. Each feature is a file
of its own, a plugin (`.bwp`), kept in `plugins/` on the firmware's rsrc volume
and loaded at boot when it is there and not switched off. A plugin that is not
loaded costs nothing but its file. So there is one build per plugin and
firmware, not one per set of features, and an installer manages a firmware as
a base plus files.

```sh
python3 build.py base --fw 2.0.4 --plugins all
python3 build.py base --fw 1.1.2 --with lba48 --plugins plugins,sysinfo,bt,formats --plugins-off clicker
python3 flash.py --path build/2.0.4/base/firmware-base.mse
python3 flash.py --identify              # what the connected iPod runs; writes nothing
```

`--plugins` lists what goes onto the iPod and is loaded (`all`: every plugin
but `ble`); `--plugins-off` what goes there switched off. `lba48` stays an
addon of the base: a disk driver patch has to be there before any file is
read. Classic only (2.0.4, 2.0.5, 1.1.2).

| Plugin | What it is |
|---|---|
| `plugins` | Settings › Plugins (after Legal; resting on it shows the Plugins tile and how many are on, "Plugins active 10"): a row with a check mark per plugin on the iPod, and Restart iPod, which is when a change takes effect (it saves the iPod's settings first, as sleep would: a setting changed since the last sleep or disk mode is otherwise only in memory). A system plugin |
| `sysinfo` | The `Bluewheel` key a computer reads over USB: the version, what is loaded, and in `BluewheelInstalled` what is on the iPod. `flash.py --identify` prints both. A system plugin |
| `debug` | For developers: Settings › Debug, with CFW Info (what this start loaded) and the pages of the other plugins' debug sidecars |
| `bt` | Bluetooth, as the `bt` profile: the menu, the status-bar icon, the resampler lock while a link is up, the earlier deep sleep |
| `ble` | `bt` with the phone companion, as the `ble` profile. An iPod gets `bt` or `ble`, not both |
| `usbdac` | The USB DAC, as the `usbdac` profile: the Audio mode of Settings › USB Mode |
| `usbmode` | Settings › USB Mode, the row itself: Disk, and the modes of the plugins that are loaded (Audio: `usbdac`, Screen Sharing: `remote`), so a switch of two or of three; with neither loaded there is nothing to choose and the row is hidden. It goes on the iPod with a plugin that needs it and has no switch of its own |
| `statusbar` | The status bar's places for the plugins' icons, left of Play: Bluetooth's, then Screen Sharing's. One plugin has OSOS's status-bar templates and the others claim a place in them (`src/core/plugin_interfaces.h`). As `usbmode`, it goes on the iPod with a plugin that needs it and has no switch of its own |
| `formats` | FLAC, Opus and Vorbis, as the `formats` profile; the three DSP programs are in its file. While it is loaded, the iPod names the three to a computer among the formats it plays (SysInfoExtended's `AudioCodecs`: `FLAC`, `Opus`, `Vorbis`) |
| `battery` | The status bar's battery with the percent in it, as on iOS, in the stock battery's colours (green, yellow to red from 20 % down; flat light grey on the dark bar, as in disk mode), with a bolt on external power. The iPod has no gauge, only the battery's voltage, which OSOS turns into 16 steps; the number is interpolated between them and averaged, falls only on battery and rises only on external power, so it is an estimate. The full-screen battery pictures (charging, the idle clock) stay Apple's |
| `waveform` | The waveform seek bar, as the `waveform` profile |
| `badge` | Under "1 of 13" on Now Playing, what the track is: its format, in the format's colour, and a lossless track's bits and sample rate or another's bit rate (FLAC 16-bit 44.1 kHz, MP3 320 kb/s). It comes with the title, from the library; the details of a lossless track once its file is open. A VBR track's bit rate is its average. FLAC, Opus and Vorbis need the `formats` plugin, as they do to play |
| `albumyear`, `clicker`, `clock24`, `simpleiap` | As their profiles |
| `remote` | The iPod's screen and buttons on a computer over USB (below): the Screen Sharing mode of Settings › USB Mode |

There is no `resampler` plugin: the lock is there for Bluetooth, whose plugins
carry it.

### The screen and the buttons over USB (`remote`)

With the `remote` plugin Settings › USB Mode has a third value, Screen
Sharing ("Screen" in the row, the whole name in the panel beside it). In it
(from the next time the iPod is plugged in) the iPod is no disk: it stays in
its menus, and `remote.py` shows its screen in a window and works its buttons:

    python3 build.py base --fw 2.0.4 --plugins all
    python3 remote.py view            # arrows: Menu, Play/Pause, Previous, Next;
                                      # Enter: the centre button; mouse wheel: the wheel
    python3 remote.py shot screen.png
    python3 remote.py record film.mp4 --seconds 20

Syncing and `flash.py` need the disk: set USB Mode back to Disk and plug the
iPod in again. The status bar shows a small monitor while a computer has the
iPod this way, grey, and blue while the screen is being watched or worked.
`remote.py` needs libusb and SDL 2, and ffmpeg for `record`. On Linux your
user needs access to the device, as for `flash.py`: a udev rule for
05ac:1362 beside the one for 05ac:1261. Run on the 1.1.2 iPod with Linux so
far; 2.0.4 and 2.0.5 build and have not been run.

In Screen Sharing the iPod is another USB device, 05ac:1362 (provisional, as
the DAC's 05ac:1361), with one interface: vendor class 0xFF, subclass 'B',
protocol 'W', bulk endpoints 0x81 in and 0x04 out, in the place of the disk's
in Apple's disk configuration. A device of its own because Apple's iPod
driver on Windows (iTunes' "iPod Support") takes 05ac:1261 whole and does not
start when the iPod has an interface it doesn't know (Code 10). In Disk mode
the descriptors are Apple's. Audio and Screen Sharing do not go together: as a
sound card the iPod uses both of its "in" endpoints and runs at full speed.

On Windows (8.1 and later) the device gets Microsoft's own WinUSB driver
by itself, with nothing installed: in Screen Sharing the device descriptor says
USB 2.01, so Windows asks for the BOS descriptor, whose Microsoft OS 2.0
platform capability names the vendor request (bmRequestType 0xC0, bRequest
0x42, wIndex 7) that answers with the Microsoft OS 2.0 descriptor set:
compatible ID `WINUSB` for the device and its `DeviceInterfaceGUIDs`,
`{6B7E832C-96F2-4B1C-95F8-9227524D464D}`, which a client (libusb's Windows
backend among them) opens it by (`src/features/remote_msos.c`). In Disk and
Audio mode none of this is there. `python3 remote.py windows` reads what
Windows reads and says whether it would bind the driver (on the 1.1.2 iPod
from Linux it does; not yet tried on Windows itself).

For another client (an installer's own viewer): a request is 16 bytes out,
the answer 16 bytes in and then, as a transfer of its own, the bytes it
announces; little-endian. A control request (a descriptor) that comes right
after another is refused by OSOS now and then: ask again.

    request  "BWRQ", u16 what, u16 tag, u32 a, u32 b
    answer   "BWRP", u16 what, u16 tag, u32 status, u32 length

| `what` | Request | Answer |
|---|---|---|
| 1 info | | u32 version (1), columns, rows, state, the iPod's clock in microseconds; 32 bytes |
| 2 frame | | u32 state, background 0x00RRGGBB, layer count, 0; then 36 bytes a layer, the lowest first |
| 3 layer | a = the layer's place in the frame's list, + plane << 8; b = that frame's state | the layer's bytes, or status 3 when the iPod has shown another frame since |
| 4 input | a = 0 press and release, 1 down, 2 up, with b the key (0x6e Menu, 0x6f centre, 0x10 Play/Pause, 0x5a Next, 0x59 Previous); a = 3: the wheel turned by b steps, signed, 96 a turn | |

Status 0 is done, 1 an unknown request, 2 a bad argument, 3 stale. The
iPod's display blends layers in hardware, so a picture is the background and
then each layer drawn over it. A layer (`struct remote_layer` in
src/features/remote.c): u8 kind (1 pixels, 2 video), u8 format (the pixels:
3 = 16 bits 5-6-5, 6 = 32 bits, 7 = 32 bits with alpha; blue first), u8 blend
(1 as it is, 5 by each pixel's alpha, 9 by the next byte for all of it), u8
alpha, i16 x, y, u16 columns, rows on the screen, u16 a row's bytes and the
first pixel's offset, u32 the bytes to ask for; for video the part of its
planes shown (left, top, right, bottom), the chroma planes' row bytes and
bytes (plane 0 luma, 1 and 2 chroma, half the size each way). `state` changes
when the iPod shows a new frame, which it draws out of sight first: read the
layers when it changes, and again if it changed meanwhile.

**System plugins** (`plugins`, `sysinfo`) load whenever their file is on the
iPod and are not switched off anywhere; an installer puts them there or leaves
them out.

**What a plugin needs** is another plugin's file on the iPod with it: `usbdac`
and `remote` need `usbmode`, which has their row; `bt`, `ble` and `remote`
need `statusbar`, which has their icons' places. `build.py` adds it by
itself, an installer does the same from the recipe's `requires`. Such a
shared plugin has no row in Settings › Plugins and is never switched off, but
unlike a system plugin it is not loaded after a start that failed. There is
no more of a dependency system than that: plugins find each other when they
are loaded, and one whose partner is missing does without (the DAC and the
screen then stay off: the iPod is a disk).

**What is switched off** is a bitmask in a block of the firmware partition
that every stock bundle leaves empty (bundle offset 0x2000), not a file: the
rsrc volume is read-only to OSOS, and nothing on the music partition decides
what code the iPod runs. The same block is the watchdog. The loader marks it
before loading and clears the mark after half a minute of running; a start
that finds the mark loads the system plugins alone, so Settings › Plugins is
there to switch the culprit off; if that start fails too, the next loads
nothing. A file `iPod_Control/Device/NoPlugins` on the music partition also
makes the iPod start with no plugin at all, for an iPod that only the
bootloader's disk mode still reaches.

**Which plugin it was** the loader notes in RAM as it goes, before each
plugin's code runs (`src/core/plugin.h`, `struct cfw_trace`): a restart does
not clear it. The next start puts it in a log on the music partition,
`iPod_Control/Device/Bluewheel.log` (`src/core/plugin_log.c`):

```
2026-12-25 21:32  Clicker failed as it started (v1.2.3)
```

A plugin that the loader refused, for a damaged file or another firmware's,
gets a line too, once. "Unknown plugin" is a start that failed with all of them
loaded, or after a power loss. The file is 2 KB and keeps the latest lines (in
one made longer by hand, only the first 2 KB are used); it is written only
while the iPod itself has the disk, so with the cable in the line waits for the
end of disk mode. With the `debug` plugin on the iPod, Settings › Debug ›
Plugin Errors shows the last five, after a failed start too. A computer reads
about the last start in sysinfo's `BluewheelFailed` key, which is only there
when there is something to say: `4:init` (the plugin's bit in
`firmware/features.json`, and what it was at: `load`, `init`, `hooks` or
`ready`; `4d` is its debug sidecar), `9:refused-12` (the loader's reason),
`unknown`; separated by commas, the failed start first. `flash.py --identify`
says it in words. It only reports: switching a plugin off stays with you.
`build.py --plugin-fault clicker:init` makes a test build with a plugin that
fails.

**Debug** does not change how a plugin is built. A feature's debug code is a
second file, its sidecar (`plugins/<name>-debug.bwp`), built against the
feature's own file and loaded after it only while the `debug` plugin is
loaded; a bundle gets a feature's sidecar when it gets `debug`. The clicker,
Bluetooth and the USB DAC have one: Debug › Clicker, › Bluetooth and
› Bluetooth Log, › USB DAC. `--bt-log` with the base makes Bluetooth's sidecar
save its log to `iPod_Control\Device\CFWBTnn.TXT`; `--demo` builds the
Bluetooth plugins with the pretend module (the base's name and its bits say
`demo`), and there a cable in the dock connector does not hold Bluetooth off,
so the workflow runs on the USB cable.

**For installers.** `build.py base --fw <fw> --emit-recipe` (with the
firmware or `--without-firmware`) writes the base's recipe with a `plugins`
entry (schema `bluewheel-plugins-v1`) and every plugin as a blob beside it:

- `directory`, `suffix`: a chosen plugin's blob goes to
  `<directory>/<name><suffix>` on the rsrc volume (FAT16, long names).
- `files[]`: `name`, `bit` (its bit in the masks below and in sysinfo's keys),
  `title`, `description`, `blob`, `size`, `sha256`, `ram` (what it takes of
  the iPod's heap while loaded), and
  - `always`: a system plugin, with no switched-off state;
  - `debug`: the plugin that is the debug switch;
  - `sidecar` (`blob`, `size`, `sha256`, `ram`): its debug file, to put at
    `<directory>/<name>-debug<suffix>` when the debug plugin goes too;
  - `instead_of`: the plugin it stands in for (`ble` for `bt`): one of the two;
  - `requires`: the plugins to put on the iPod with it (`usbmode` for `usbdac`
    and `remote`, `statusbar` for `bt`, `ble` and `remote`);
  - `shared`: a plugin that is there for others (`usbmode`, `statusbar`): put there when
    one that requires it is, with no switch of its own;
  - `cjk_glyphs`: the bundle's CJK fonts get the signal meter's glyphs when
    this plugin goes onto the iPod (the `cjk_glyphs` op of a Bluetooth
    recipe).
- `store` (`offset`, `version`): to put plugins there switched off, write at
  that offset of the bundle 20 bytes: `'BWST'`, the version and the size 20
  (two u16), the mask of the switched-off plugins' bits, 0 (the watchdog's
  flags), and the CRC-32 (zlib's) of the 16 bytes before it, all
  little-endian (`toolkit/plugin.py` `pack_store`). All zero, as the bundle has it, means
  none switched off.
- `safe_file`: the `NoPlugins` path.

The recipe's goldens are the base's alone; a plugin answers for itself with
its `sha256`. A release records and verifies the recipes of the bases
(`<fw>/base`, `1.1.2/base+lba48`, and each of them `+demo`), plugin blobs
included. A
`+demo` base's recipe has the demo builds of `bt` and `ble` and their sidecars;
its other plugins are the same files as the plain base's. The files are tied
to the firmware (a plugin names the stock `osos.bin` it was built for, and the
loader refuses another's) and to the base's version of the plugin interface.

**State.** Checked on a 1.1.2 iPod: loading, the store, a failed start
followed by a safe one and two by a start with nothing loaded, `NoPlugins`,
Settings › Plugins (a switch taking effect at Restart iPod, the settings kept
over it), the debug menu and the three sidecars, Album Year, the clicker,
Bluetooth's menus against the pretend module (on, search, connect, the
status-bar icon, through disk mode and a sleep, off), the formats' playback
(every test file: time kept against the clock, seeking, pause, a FLAC album
played through, joins without a gap within each format), the waveform bar
(drawn, seeking, learnt from playback, kept over disk mode), Settings › USB
Mode (Disk; Audio enumerating as the sound card and playing, at 44.1 kHz alone
with Bluetooth linked, its volume in step with Linux and Windows), the 24-hour
idle clock, and `remote` in Screen Sharing (the screen, the keys and the
wheel, no disk, a replug; Windows binding WinUSB by itself), with both
status-bar icons, the battery percent (both bars, on battery and on the cable,
switched off and on), and the format badge (FLAC, ALAC, AAC, MP3, Opus and
Vorbis, also as songs change by themselves). The starts of FLAC, Opus and
Vorbis tracks and their joins were checked on a recording of the headphone
output. Between tracks of different sample rates (Opus is always 48 kHz) there
are about 0.4 s of silence. Not yet run on a device: Bluetooth with the module
and its audio, the BLE companion and Simple iAP. This list is the 1.1.2 iPod's:
the plugins run on 2.0.4 too, where it was not gone through; nothing of it ran
on 2.0.5.

## Requirements

- Python 3.11+ and an `arm-none-eabi-` GCC (`--cross-prefix` for another one).
- libusb-1.0, for `flash.py`, `prepare.py` and `remote.py`; SDL 2 for
  `remote.py`'s window and pictures.
- An iPod already running freeboot's ONB.
- An FSC-BT1036C board wired into the iPod: the I2S board (digital tap on the DAC,
  power, dock UART) or the Line-Out board (the dock's analog line out; not yet tried
  on a device). Wiring: [hardware/WIRING.md](hardware/WIRING.md); Gerbers for both:
  [hardware/gerber/](hardware/gerber/).

![The I2S board (left) and the Line-Out board (right)](hardware/images/boards_top.jpg)

## Inputs

Builds need the stock firmware bundle (MSE) and the plaintext `osos.bin` for the
firmware, pinned by hash in `firmware/<fw>/firmware.json`. Neither is in the repo.
`prepare.py` puts both in `inputs/<fw>/`:

```sh
python3 prepare.py --fw 2.0.4                    # downloads the MSE, reads the osos on the iPod
python3 prepare.py --fw 2.0.5                    # the same, from Apple's iPod_38.2.0.5 IPSW
python3 prepare.py --fw 1.1.2 --mse Firmware-24.9.1.2   # MSE from the 1.1.2 IPSW
```

The osos step reads the plaintext back from the iPod itself, so it must be connected
in DFU mode.
`build.py` finds the files by hash in any directory under `inputs/`, or in the
directories you pass with `--inputs`. Symlinks to copies you already have are
fine; otherwise run `prepare.py` (the directory is git-ignored).

## Build and flash

```sh
python3 build.py base --fw 2.0.4 --plugins all   # the base and its plugins (see Plugins)
python3 build.py base --fw 1.1.2 --with lba48 --plugins all    # lba48 also needs inputs/2.0.4
python3 flash.py --path build/2.0.4/base/firmware-base.mse     # iPod connected, OSOS running
python3 build.py full --fw 2.0.4 --debug         # development: everything compiled in, + CFW Info,
python3 flash.py full --debug                    # Bluetooth › Debug / Log
```

`build/<fw>/<profile>/` gets `firmware-<profile>.mse`, a copy named after its hash
(the same hash Settings › CFW Info shows in `--debug` builds), the patched `osos.bin`, for the base its `plugins/` and, for
a profile with `bt` compiled in, `CFW_EXTRA.BIN`. The bundle leaves out Apple's updater (aupd). Otherwise it would
re-flash the stock bootloader on the next boot.

## How it works

- **Payload.** `src/` is compiled to a blob linked into a zero-filled gap inside
  Apple's own code (`firmware/<fw>/layout.h`). freeboot loads the OSOS image flat at
  0x08000000, so the gap is RAM nothing else uses.
- **Hooks.** C files declare their own hooks next to the code (`PATCH_CALL`,
  `PATCH_POINTER`, `PATCH_WORD`, `PATCH_JUMP` in `src/core/patch.h`). Each hook
  names the stock bytes it expects, so a wrong address fails the build instead of
  the iPod.
- **Menus.** `src/ui/*.ui` describes menus; `toolkit/menus.py` builds them as clones
  of stock Settings resources read straight from your `osos.bin`. Split pages are
  Settings › Backlight clones, `style="list"` pages use Extras › Notes' full-width
  layout on the same screen class, and `icon=` puts a PNG (converted by
  `toolkit/bitmap.py` into a BGRA bitmap tile) in the right panel and in the
  Settings hover preview. At boot, `src/core/resources.c` installs them into
  Apple's resource bank.
- **High section.** Profiles that need room (`bt`, `full`, `formats`) also link a
  `.high` section above Apple's BSS; OSOS's own self-relocator copies it there at
  boot, and the heap start moves up past it.
- **CFW_EXTRA.** The Bluetooth stack is too big for the 17 KiB gap. It is built
  separately, stored on the firmware's own rsrc volume (invisible in disk mode) and
  loaded at boot by `src/core/settings.S` into RAM that a heap-base patch keeps free.
- **Bluetooth.** `src/bt/bt.c` is a worker task (the other `bt_*.c` files: menu,
  device list, sleep/dock holds, debug pages; see `bt_internal.h`) driving the module's AT
  protocol over UART0 (115200 8N1): receive is interrupt driven (our handler on
  IRQ 24 fills a ring; Apple's iAP handler is put back when we release the
  port) and the worker sleeps longer the quieter the link is. It hands UART0 to
  iAP while a dock accessory is attached, and pauses in disk mode (hooks on
  `DiskMode_Enter` / `DiskMode_Exit`). Strings outside the menus are `<phrase>`
  entries, translated like the menus.
- **Bundle.** `toolkit/bundle.py` puts the patched OSOS into the stock MSE layout,
  drops aupd, writes `CFW_EXTRA.BIN` into rsrc and stamps the hash.
- **Plugins.** The `base` profile's payload is the framework and a loader
  (`src/core/plugins.c`), hooked where OSOS mounts the rsrc volume at boot. A
  plugin (`src/core/plugin.h`, `toolkit/plugin.py`) is a feature's own sources
  linked at 0, with the words to relocate (the build links it at two bases and
  proves them) and its hook records. The loader checks the file (the firmware
  it is for, its CRC), loads it into a block of OSOS's heap, relocates it and
  installs its hooks only when every site holds what the plugin expects; calls
  and branches go through trampolines in the base. Its menus come from a
  block of resource IDs of its own and are spliced into the stock lists as
  they are when it loads (`src/core/plugin_ui.c`), so a plugin file holds
  nothing of Apple's; the clear pixels of a plugin's own
  pictures are stored as runs, as the rsrc volume is small. What several plugins want of OSOS is the base's and
  asked of it (`struct cfw_core_api`): the Settings actions and property
  reads, the audio output's fill, disk mode's enter and exit; what they want
  of each other they publish (`src/core/plugin_interfaces.h`).

```
build.py, prepare.py   entry points; flash.py writes a bundle, remote.py is the remote plugin's
                       other end
release.py             a release commit: the goldens at the new version
toolkit/               menus (.ui → resources: ui_file, resource, menus), bitmap (PNG → BMap),
                       compile, image patching, bundle, lba48, libusb (flash.py)
src/core/              framework: hooks, resource install, Settings dispatch, loader; the base's
                       plugin loader, its API and shared hooks (plugin*.c/.h), the debug plugin
src/bt/                Bluetooth: worker (bt*.c), UART driver, CFW_EXTRA entry and link script; as a
                       plugin bt_plugin.c, its debug sidecar bt_sidecar.c
src/features/          album year, clicker, resampler lock, 24-hour idle clock, USB DAC, waveform
                       seek bar, the Plugins menu, the features' debug sidecars (*_debug.c)
src/formats/           FLAC, Opus, Vorbis on the Classic: the DSP driver's hooks, the audio sources, Vorbis's
                       setup headers read into the DSP program's table
src/flac/              FLAC on the ARM (1.3): libffmpegFLAC (ffmpeg/, LGPL-2.1+; its arm.S GPL-2.0+), stream wrapper
toolkit/sm1/           the audio DSP's assembler and the generators of the three programs
src/ui/                menus, their text pages and icons
tests/                 host scenarios for the BT worker, golden image hashes, bitmap
firmware/<fw>/         pinned hashes, native addresses (bindings.h), hook sites (sites.h)
hardware/              wiring guide, Gerbers and previews for the FSC-BT1036C boards
```

## Status

| Firmware | iPod | State |
|---|---|---|
| 1.1.2 | Classic, 2007 | Runs; most of the testing is on it: the end of [Plugins](#plugins) says what was checked |
| 2.0.4 | Classic, late 2009 | Runs, since v1.2.1 with the plugins; not checked item by item as 1.1.2 |
| 2.0.5 | Classic, 2012 | Builds, but has **not run on a device**: its addresses are ported from 2.0.4 by signature, and freeboot's ONB patch applies to its bootloader unchanged |
| 1.3 | Video, 5G and 5.5G | Its own port, with [fewer features](#feature-sets) |

## Flash

```sh
python3 flash.py bt                          # firmware detected from the iPod
python3 flash.py bt --fw 1.1.2 --with lba48
python3 flash.py bt --sync-clock             # also set the iPod's clock first
```

The firmware is read from the iPod (its updater family ID), and an explicit
`--fw` that doesn't match the device is refused. It runs the firmware-update
dialog in Python over libusb (`toolkit/libusb.py`, ctypes, no extra
packages): it picks the bundle
`build.py` wrote for that profile/firmware, prints its sha256, waits for the
iPod over USB (OSOS running: its own disk mode; not the button-combo Disk
Mode), writes the bundle with Apple's 0xC6 updater commands and
ejects it, so it reboots. There is no DFU step, so freeboot's ONB must already
be installed. `--dry-run` only prints the bundle and its hash. `--path <mse>`
skips the lookup. `--identify` only reads the iPod: its firmware, and from sysinfo's keys the build, its
loaded plugins and the plugins on it. `--sync-clock` first sets the iPod's clock to this
computer's local time (SCSI WRITE BUFFER, as libgpod's ipod-time-sync does) and
reads it back. Not tested across a flash yet: OSOS may restore the old time on
the reboot that follows.

### If the iPod does not start

- Restart it first: hold Menu and Select for about 8 seconds. A plugin that
  crashes the start leaves the iPod in its bootloader's disk mode, which looks
  like Apple's and stays until then.
- The next start is a safe one, without the features' plugins. WheelHouse and
  `flash.py --identify` say which one failed, and so does
  `iPod_Control/Device/Bluewheel.log` once the iPod has written it: switch it
  off in Settings › Plugins, then Restart iPod.
- Flashing from that disk mode works too, but the iPod then no longer knows
  which plugins were switched off, nor perhaps what failed.
- If only disk mode works, a file `iPod_Control/Device/NoPlugins` on the iPod's
  disk keeps all plugins out.
- Otherwise put Apple's firmware back from DFU mode, which is in the iPod's ROM
  and does not depend on what was flashed: hold Menu and Select until the screen
  goes blank, then run WheelHouse's Restore (or `wheelhouse restore --dfu`). It
  keeps the music when it can, and asks before it has to erase it.

## Tests

```sh
python3 -m unittest discover -s tests -v
```

- `tests/test_bt_host.py` compiles the Bluetooth worker (`src/bt/bt*.c`) for the host with gcc. It
  runs against fake OSOS, UART and menu layers and a scripted FSC-BT1036
  (`tests/host/`). The scenarios cover power-on, profile and name setup,
  connecting, switching devices, pause on a dropped link, headset keys,
  reconnect, sleep and dock-accessory holds, pairing, the Devices and Search
  lists, the signal meter (Devices rows, the right panel), the name, disk mode
  and the Log page. Each scenario runs in its own process. A second
  class builds with `--debug`'s defines (the Debug and Log pages). `--demo`'s
  pretend module is checked on its own (its lines and their times) and with
  the worker through the whole workflow. This needs only gcc.
- `tests/test_usb_dac.py` checks the USB DAC: its media keys' HID report
  descriptor (Consumer Control, one byte), `full` having it on both Classic
  firmwares, and, from the user's osos.bin of each, the generated UI: the Settings row's place (after
  Bluetooth, else About) and preview, and the DAC screen (no transition, the
  grey bar without the title/clock swapper, both pictures of the connected
  icon, the button events, font seeds that cover every line, the debug line
  only with `--debug`, and every element an instance's bindings name present
  in its View).
- `tests/test_flac_host.py` decodes FLAC test streams with the ARM's FLAC
  decoder built for the host and compares the PCM.
- `tests/test_dsp_programs.py` holds each DSP program's generator to the
  image that was checked on a device (its SHA-256) and to the headers the ARM
  is built with; `tests/test_dsp_compiler.py` checks the programs' compiler.
- `tests/test_flac_dsp_host.py`, `tests/test_opus_host.py` and
  `tests/test_vorbis_host.py` run the formats' audio sources on the host
  against the streams, and the DSP's Vorbis decoder (its model against
  ffmpeg's decode, the compiled code in a simulator against its model).
- `tests/test_flac_arm.py` runs that decoder as the iPod builds it (ARM, with
  Rockbox's `arm.S` kernels) in an ARM926 emulator: each stream must pass its
  STREAMINFO MD5 and match the host build's output byte for byte. Needs unicorn
  (`pip install unicorn`), the toolchain, gcc and ffmpeg.
- `tests/test_glyphs.py` checks the signal meter drawn into the CJK fonts'
  bitmap strikes (in place, within each strike's width) and the in-place rsrc
  file patch that carries it; the font checks need the stock 2.0.4 MSE.
- `tests/test_core_host.py` runs the framework's resource bank code, the menu
  rows it changes and album year's table on the host, over a bank of the
  test's own. Needs gcc.
- `tests/test_bitmap.py` checks the PNG decoder and the bitmaps it writes (header,
  B,G,R,A order, aspect, the Settings-tile reflection).
- `tests/test_battery_host.py` checks the battery percent's OSOS-free half: the
  percent over the voltage, how it may move, the picture's shape. Needs only gcc.
- `tests/test_badge_host.py` checks the format badge's: a track's details in
  words, and every format's badge inside its picture. Needs only gcc.
- `tests/test_flash.py` checks `flash.py`'s clock bytes against ipod-time-sync's,
  and where `--sync-clock` runs in the flash, against a fake iPod.
- `tests/test_waveform_host.py` and `tests/test_wavelearn_host.py` compile the
  waveform seek bar's OSOS-free parts for the host: NTWV records and
  WaveformDB parsed (and refused), the bars mapped onto the screen's columns,
  and a waveform learnt from playback (levels, bars, the record, a seek,
  fast-forward and rewind).
  Need only gcc.
- `tests/test_images.py` builds every profile on the Classic firmwares, and
  the plugins' base, and checks the
  `osos.bin` and `CFW_EXTRA.BIN` hashes against `tests/golden.json`. It also
  runs the LBA48 transplant check. It skips without the ARM toolchain and the
  inputs. Its hashes are re-recorded only at a release (`release.py`), so
  after a change to the images it fails until the next release records
  them; review the change before releasing.
- `tests/test_plugins.py`: the loader's OSOS-free half on the host (checksum,
  header refusals, relocation, hooks through trampolines, the store's record
  and the safe starts); the file format against the C header; every plugin and
  sidecar built for the three firmwares with no Apple inputs (ids, relocations,
  hook targets, no hook on a site the base shares out); the base's recipe and
  its plugin list; the menus' splices against the generator's own lists; what
  `--identify` reads; that `remote.py` and the remote plugin agree on the
  protocol. `tests/test_rsrc_volume.py`: files written into the rsrc
  volume's directories, checked with fsck.fat and mtools.
- `tests/test_pp_recipe.py` builds the 1.3 recipes with and without the
  firmware (core, each 1.3 feature on its own, `full`, and the `--demo` /
  `--debug` builds; every set is covered by a release's goldens steps),
  replays them on the stock osos and rsrc (`toolkit/recipe.py` `apply_pp`, the
  reference for installers) and checks the result is the build's own
  `osos.bin` / `rsrc.bin`, that both recipes are the same, and that no recipe
  file carries a run of Apple's bytes (through an index of the stock images).
  Needs the toolchain and `inputs/1.3`.
- `tests/test_formats_codecs.py` runs the Classic's code that writes
  SysInfoExtended's `AudioCodecs` in an ARM emulator, stock and with the
  `formats` feature's three entries. Needs unicorn, the toolchain and `inputs/`.
- `tests/test_pp_sysinfo.py` runs the end of 1.3's SysInfoExtended builder in
  an ARM emulator on the stock osos and on `sysinfo` builds, and checks the
  plist text they write: our `Bluewheel` key, with the version and the
  profile's bitmask. Needs unicorn
  (`pip install unicorn`), the toolchain and `inputs/1.3`.

## Versions and releases

A build's version (`build.py --version`, recipe.json's `bluewheel_version`,
in sysinfo's `Bluewheel` key; `toolkit/version.py`) comes from release tags
only:

| Build | Version |
|---|---|
| at a commit tagged `vMAJOR.MINOR.PATCH`, no uncommitted change to the build inputs (`src/`, `firmware/`, `toolkit/`, `build.py`) | the tag: `v0.2.0` |
| anything else (a development build) | the patch after the newest release the commit contains, `+dev-`, the commit: `v0.2.1+dev-1a2b3c4` (`v0.0.1+dev-…` before any release) |
| the same with uncommitted changes to the build inputs | `v0.2.1+dev-1a2b3c4-dirty` |

Other tags (`v0.1`, `v0.2.0-rc1`) are not releases. A release build's bytes
change only from one release to the next. Installers embed release builds
only, and show an iPod running a development build as running a different
build.

The goldens, `firmware/goldens.json` (what installers pin) and
`tests/golden.json` (what `tests/test_images.py` pins), are recorded only at
a release, never in an ordinary commit. Between releases a change to the
images makes `test_images_match_golden` fail for the sets it changed until
the next release records them.

To release, on a clean checkout of the branch to release (`main`), with the
toolchain and `inputs/`:

```sh
python3 release.py v0.2.0     # a few minutes on 8 cores
```

It records every set's goldens with the firmware at `v0.2.0`, re-records
`tests/golden.json`, rebuilds every set without the firmware to check they
take their goldens, runs the test suite (all but
`tests/test_images.py`, which the second step ran), and makes one commit,
`release v0.2.0`. Objects and the menus' icons come from the build caches
(`toolkit/cache.py`: `~/.cache/bluewheel`, or `$BLUEWHEEL_CACHE`), which every
checkout on the machine shares, an installer's submodule included. It tags and pushes nothing; it prints the
command that does, e.g.:

```sh
git tag -a v0.2.0 -m "bluewheel v0.2.0" 1a2b3c4 && git push --atomic origin main v0.2.0
```

Anyone can rebuild every set without the firmware
(`build.py --verify-goldens --without-firmware`) and check that none differs
from the committed goldens. Installers move their bluewheel submodule to the tag.

## Project scope

bluewheel recombines ideas and techniques from
[osos-lab](https://github.com/lgreitis/osos-lab) and its RepriseOS firmware
into a clean, separate add-on for the iPod's own firmware (OSOS): it extends
what the original firmware can do with features such as Bluetooth audio, FLAC,
Opus and Vorbis playback and a USB DAC mode, while keeping Apple's user interface and
behaviour. It is a hobbyist project; it ships no Apple code, firmware or
artwork, and the stock firmware it patches is staged by the user from their
own device or Apple's public update server.

## License

GPL-3.0-or-later (`COPYING`). This grew out of work in
[lgreitis/osos-lab](https://github.com/lgreitis/osos-lab) (RepriseOS,
GPL-3.0-only) and is separate from it: the framework, the menu generator and
the features here are this project's own code.

Third-party code and assets:

- `src/flac/ffmpeg/` — Rockbox's libffmpegFLAC: the FFmpeg FLAC decoder by
  Alex Beregszaszi and Michael Niedermayer (LGPL-2.1-or-later, see
  `src/flac/ffmpeg/COPYING`) with Rockbox's ARM routines (`arm.S`, Thom
  Johansen, GPL-2.0-or-later), adapted for a freestanding build.
- `toolkit/sm1/programs/opus/` — the Opus program's parser follows libopus's
  CELT decoder (Xiph.Org Foundation, Skype, Octasic, Jean-Marc Valin, Timothy
  B. Terriberry, CSIRO, Gregory Maxwell; BSD-3-Clause, see
  `toolkit/sm1/programs/opus/COPYING.libopus`) and carries its tables.
- `toolkit/osos_export.py` — a Python port of the DFU-mode OSOS-export
  routines from [freemyipod/wInd3x](https://github.com/freemyipod/wInd3x),
  by Serge "q3k" Bazanski, user890104, zizzy and d42 (GPL-2.0-or-later),
  including that project's device-side payloads. `prepare.py` uses it to
  stage Apple's firmware over HTTPS and produce the plaintext OSOS on-device,
  with no external tool required. Full attribution lives in the file header.
- iPod Video (firmware 1.3) addresses and formats draw on
  [iPodFirm](https://github.com/TheFauxDreamer/iPod5.5Firm) by TheFauxDreamer
  (GPL-2.0-or-later) and Rockbox's `ipodpatcher`.
- The board photos in `hardware/images/` are CC BY-SA 4.0 (Raimond Spekking,
  via Wikimedia Commons); see
  [hardware/WIRING.md](hardware/WIRING.md#photo-credits).
- The USB icon of Settings › USB Mode (`src/ui/usb-icon.png`, drawn by
  `src/ui/make_usb_icon.py`) is the USB glyph from Font Awesome Free 5.15.4
  (Fonticons, Inc., https://fontawesome.com), CC BY 4.0, and so is the
  Plugins tile's puzzle piece (`src/ui/plugins-icon.png`,
  `src/ui/make_plugins_icon.py`). The Bluetooth tile
  (`src/ui/make_bluetooth_icon.py`) is drawn from the rune in Wikimedia
  Commons' `File:Bluetooth.svg`.
- `src/features/badge_font.h` — the format badge's letters, drawn from Liberation Sans
  Bold (SIL Open Font License 1.1).

## Acknowledgements

- **osos-lab / RepriseOS** — the original OSOS hook and resource framework
  and much of the groundwork this project builds on.
- **Rockbox** and its contributors — the FLAC decoder and `ipodpatcher`.
- **Xiph.Org** — Opus and Vorbis, and their reference decoders.
- **freemyipod** and **wInd3x** (Serge "q3k" Bazanski and contributors) — the
  DFU tooling and years of public iPod documentation.
- **[iPodFirm](https://github.com/TheFauxDreamer/iPod5.5Firm)**
  (TheFauxDreamer) — the iPod Video firmware notes and patch addresses.
- **freeboot** — the companion installer that lets the Classic boot a
  patched OSOS.

## AI disclosure

Parts of this project (code, scripts and documentation) were written with
the help of an AI coding assistant, Anthropic's Claude (Claude Code), under
the direction and review of the human maintainer; features are tested on real
iPods before release. Commits with AI-assisted work carry a
`Co-Authored-By: Claude` trailer.

## Trademark notice

iPod, iPod Classic and iPod Video are trademarks of Apple Inc. Bluetooth® is
a registered trademark of Bluetooth SIG, Inc. These names are used only to
describe the hardware and features this project works with; the project is
not affiliated with, endorsed by, or sponsored by Apple Inc. or Bluetooth
SIG, Inc.
