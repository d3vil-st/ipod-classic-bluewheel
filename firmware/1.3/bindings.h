/* SPDX-License-Identifier: GPL-3.0-or-later */
/* OSOS 1.3 (iPod Video 5G/5.5G, iPod_25.1.3) native function bindings.
 *
 * Addresses are where OSOS runs the code: the image offset (it runs its
 * image at 0). From iPodFirm (GPL-2.0-or-later), whose
 * shipped patches call them on this exact image (osos sha256 784ae3d5...).
 * No `u` suffixes: src/pp/lookup.S includes this file. */

#pragma once

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-macros"

/* --- Image layout ------------------------------------------------------- */

#define OSOS_LOAD_OFFSET 0x00000000

/* --- Resources ---------------------------------------------------------- */

/* The general resource lookup (provider, type, id) -> data; begins
 * `push {r3, r4, r5, r6, r7, lr}` (sites.h OSOS_RESOURCE_LOOKUP_ENTRY). */
#define OSOS_RESOURCE_LOOKUP 0x0021f254
/* The lookup from the global context's provider (0x101800() + 0x30), then as
 * OSOS_RESOURCE_LOOKUP: (type, id). */
#define OSOS_RESOURCE_GLOBAL 0x0021f3dc
/* The string table and its lookup: str_lookup(str_table(), id). */
#define OSOS_STRING_TABLE    0x0021f3b8
#define OSOS_STRING_LOOKUP   0x0021f418
/* Stock 'Str ' IDs of the On / Off value texts. */
#define OSOS_STR_ON          0x602e
#define OSOS_STR_OFF         0x602f

/* --- Settings ----------------------------------------------------------- */

/* The settings object's get and set methods (sites.h has their vtable
 * slots): get(self, op, key, out), set(self, op, key, value), key = the low
 * 16 bits of the Menu item key. */
#define OSOS_SETTINGS_GET 0x00190b00
#define OSOS_SETTINGS_SET 0x001919d8
/* The settings object's vtable +0x54: notify(self, 'Bool', key) after a
 * change, so the row shows the new value (iPodFirm up-next). */
#define OSOS_SETTINGS_NOTIFY_SLOT 0x54

/* --- Menus -------------------------------- */

/* A menu list's activate(list, row): sends the row's 'MnuC' to the UI
 * script (0x239f7c), which runs the row's action. The list's Menu object is
 * at +0x144; menu_item_at(menu, row) gives the row's item object, whose
 * +0x10 is the item's data from +4 on (label at data +0x14). Menus load by
 * ID through the resource lookup (0x218258 -> OSOS_RESOURCE_LOOKUP). */
#define OSOS_MENU_ACTIVATE  0x0023ca4c
/* select(list, row): the cursor to `row`, then the row's 'MnuS' to the
 * script; every cursor move comes here (the wheel, 0x239d50, by + 0x174 /
 * + 0x178 or directly; a key's row), on the UI task. */
#define OSOS_MENU_SELECT    0x0023ca58
#define OSOS_MENU_ITEM_AT   0x002183ec
/* The UI task's event handler(ui, event): it sees
 * every key event before the focused list, and the only one to see type 6, a
 * key held 0.5 s (On-The-Go's hold of Select). Event + 4 is the type (4 down,
 * 5 repeat, 6 held, 7 up), byte 2 of + 0x10 the key; a menu list activates its
 * row on the up of Select (0x23cd9c). */
#define OSOS_UI_HANDLER     0x001d81cc
#define OSOS_EVENT_KEY_DOWN 4
#define OSOS_EVENT_KEY_HELD 6
#define OSOS_KEY_SELECT     0x6f
/* A key's hold mode (the key repeat task 0x1abfb0, table 0x10883510): 0
 * repeats ('kAut', type 5), 1 holds ('kP&H', type 6, after the hold delay
 * 0x1ac0a4 arms instead of the repeat's), 2 holds and drops the key's
 * release. Screens set it through their key bindings (the app's + 0xfc,
 * 0x1d27f8: a hold handler gives 1) or their focus list (0x13b234 / 0x13b1e0);
 * Settings' lists set none, so Select repeats there. set(key, mode), get(key). */
#define OSOS_KEY_MODE_SET   0x001ac094
#define OSOS_KEY_MODE_GET   0x001abfa0
#define OSOS_KEY_MODE_HOLD  1
/* Menu, as the UI handler's own remote key 0x49 sends it through
 * OSOS_KEY_EVENT (0x1d8aa4): an action's back="true" presses it. */
#define OSOS_KEY_MENU       0x6e
#define OSOS_MENU_LIST_MENU 0x144
/* show(list, Menu ID): unless the list shows that ID (+0x1c) already, loads
 * the Menu through the lookup (0x218258) and redraws. reload(list): loads
 * the Menu at +0x1c again; it is how each screen's list gets its Menu at
 * start-up (the screens are built then and only pushed later). */
#define OSOS_MENU_SHOW      0x0023ca98
#define OSOS_MENU_RELOAD    0x0023cb0c
#define OSOS_MENU_LIST_ID   0x1c
/* The list's row object (+ 0xa8): its + 0x138 is the row the cursor is on
 * (the list's Select button activates that one, 0x23cf5c); reload puts the
 * cursor on row 0 through it (0x23958c, + 0x12c) without the list's select,
 * so the highlight stays off until the cursor moves. */
/* invalidate(view): its rectangle into the display's region to paint (49
 * callers; reload ends with the same). */
#define OSOS_VIEW_INVALIDATE  0x0021ac04
#define OSOS_MENU_LIST_ROWS   0xa8
/* A View's flags (list[8]): & 0x1800 == 0x800 while it shows (0x23cd9c). */
#define OSOS_LIST_FLAGS       0x20
#define OSOS_MENU_ROWS_CURSOR 0x138

/* find(service, root, id): the view with that ID under root, which the
 * display service (0x5e00) searches when the script opens a screen by its
 * View ID. */
#define OSOS_VIEW_FIND      0x0019d2ac
/* The display service (0x5e00) and its find(service, id) slot, which searches
 * the screens (root + 0x18) and ends in OSOS_VIEW_FIND. */
#define OSOS_DISPLAY        0x0019ec64
#define OSOS_DISPLAY_FIND   0xb8

/* --- Clicker (Settings key 0x6088) --------- */

/* The settings object's Clicker state byte (s8). The set method (0x19233c)
 * gives state 0 both bits, 1 none, 2 the headphones bit only, 3 the
 * speaker bit only; selecting the row only steps 0 <-> 1. A set value v
 * other than 0x60be makes the state v + OSOS_CLICKER_DIRECT. The get method
 * shows string OSOS_STR_CLICKER_ON + state, which names 2 and 3 the other
 * way round (Speaker, Headphones). */
#define OSOS_CLICKER_STATE   0x4a
#define OSOS_CLICKER_DIRECT  0x77
#define OSOS_STR_CLICKER_ON         0x6089
#define OSOS_STR_CLICKER_OFF        0x608a
#define OSOS_STR_CLICKER_SPEAKER    0x608b
#define OSOS_STR_CLICKER_HEADPHONES 0x608c

/* --- Dock UART ----------------------- */

#define OSOS_SER0_ISR  0x0025fbf0 /* HandleSer0Interrupt: Apple's iAP receive */
#define OSOS_SER0_PORT 0x108209f0 /* SER0's port object (RW data) */

/* --- Boot and files ------------- */

/* The settings defaults, load and migration, once per boot from the app's
 * construction, on the settings controller (later *(library + 0xca0));
 * src/pp/loader.c runs after it, as the Classic loads CFW_EXTRA after
 * Preferences_LoadFile. */
#define OSOS_SETTINGS_LOAD 0x000af698
/* The Preferences record: at
 * controller + 8, 0xb6c bytes, iPod_Control\Device\Preferences. Offsets
 * below are the record's, as the Classic's: the version the defaults write
 * (0x39), a byte of the 11 a compiled-out feature left (record
 * 0xb55..0xb5f, only handed to two empty functions), and the dirty byte
 * after the record (MarkDirty 0xa983c; the save 0xbbf1c runs at sleep and
 * at disk mode). */
#define OSOS_PREFS_RECORD   8
#define OSOS_PREFS_VERSION  0x39
#define OSOS_PREFS_CFW_BYTE 0xb5d
#define OSOS_PREFS_DIRTY    0xb6c
/* OSOS 1.3's legacy file calls (iPodFirm uses them on volume 0): open(path
 * record, handle, 0, 'data'), read(handle, &length, buffer) (-0x27 at the
 * end of the file), close(handle). The path record is 0x108 bytes: a
 * 32-bit volume (4 = rsrc, as on the Classic) then the name; the handle 0x30
 * bytes. Not the Classic's FS_* signatures. */
#define OSOS_FILE_OPEN  0x0008f38c
#define OSOS_FILE_READ  0x0008f464
#define OSOS_FILE_CLOSE 0x0008f184
#define OSOS_FILE_END   (-0x27)
#define OSOS_ALLOC 0x0025a974 /* (size) */
#define OSOS_FREE  0x0025a8e4

/* --- Services ----------------------------------------------------------- */

#define OSOS_TASK_SLEEP 0x0011c9fc /* (ms) */
/* Kernel semaphores: a word
 * each, -1 clear, 0 signalled, else the task waiting on it. A new one from
 * the kernel's free pool (0xa62e4(3, &id), as the counting semaphore class
 * gets its own), 0 if none is left; a signal from a task; a wait of at most
 * `ms`, which returns 0 when signalled and OSOS_WAIT_TIMEOUT when the time
 * ran out. An interrupt handler signals one by returning it (0x2771e8 →
 * 0xa5fa0: delivered at the interrupt's exit). */
#define OSOS_SEMAPHORE_NEW     0x000a0c64
#define OSOS_SEMAPHORE_SIGNAL  0x000a67b0
#define OSOS_SEMAPHORE_WAIT_MS 0x000a697c
#define OSOS_WAIT_TIMEOUT      5
/* Tasks and the UI task's messages: make a task (name, entry, argument string, priority, stack, a,
 * b); the current task's context, + 0x1c its message port (0: no UI loop);
 * post (event, target, async, sender port, 0) an event to the target's task
 * (port: target + 0xc → + 0xc → + 0x1c), where 0x13d368 calls the target's
 * vtable + 0x30 (target, event), then the event's + 4 (release). */
#define OSOS_TASK_SPAWN   0x0011c808
#define OSOS_TASK_CONTEXT 0x00101800
#define OSOS_CONTEXT_STRINGS 0x30 /* its string table (0x21f3b8), or 0 */
#define OSOS_EVENT_POST   0x0013d6d4
/* Loads the music database (iTunesDB) into the database object (r0): 0xa2310
 * at the start, 0x1edb9c after a USB session (iPodFirm). */
#define OSOS_DATABASE_LOAD 0x000b4a64
/* Closes it for a USB session (app): usage-log event 0xe "Enter Disk Mode". */
#define OSOS_DATABASE_CLOSE 0x000b4fe4

/* The main provider (the app the script's volume methods belong to: their
 * member pointers 0x4fcec8.., iPodFirm): a pointer at RAM 0x1081da18. Its
 * volume level, 0..100, at + 0x758; set(app, level) (0x1e9e88, as the volume
 * keys 0x1e8d10 / 0x1e9c84) also notifies its listeners (the volume bar). */
#define OSOS_APP_POINTER   0x1081da18
/* The UI's string table, whatever task asks: the app object (0x1081da80)
 * + 0x10, which 0x1d3160 makes and hands the UI task as its own (0x21f3c8,
 * context + 0x30); a lookup through it answers in the iPod's language. */
#define OSOS_UI_STRINGS    0x1081da90
/* () -> the Language setting (key 0x6062): its row's key, 0x6063 English ..
 * 0x607b, the records at 0x2a9a74 (found
 * 2026-11-14: the settings object from the global object map, no task's). */
#define OSOS_LANGUAGE_KEY  0x00192ca8
#define OSOS_VOLUME_LEVEL  0x758
#define OSOS_VOLUME_SET_13 0x001e9e88
/* The play state, as the status bar's play icon reads it (0x9ba00, whose
 * refresh call 0xbb0f4 writes, so not called here): the player is
 * *(settings controller + 4), the controller *(library + 0xca0), the library
 * *(main provider + 0x1c) (iPodFirm cover-flow.md). Its state word is
 * + 0x29f4 while the byte + 0x29f0 is set, else + 0x2768: 1 playing, 2
 * paused, 0 stopped (paused if + 0x2a4 is set). */
#define OSOS_PROVIDER_LIBRARY  0x1c
#define OSOS_LIBRARY_SETTINGS  0xca0
#define OSOS_SETTINGS_PLAYER   4
#define OSOS_PLAYER_ALTERNATE  0x29f0
#define OSOS_PLAYER_STATE_ALT  0x29f4
#define OSOS_PLAYER_STATE_13   0x2768
#define OSOS_PLAYER_HELD       0x2a4
/* The name of the library's playlist `index` (iPodFirm playlist-folders.md):
 * (the library reference, main provider + 0x1c; index; out): out[0] the
 * UTF-16 units, then up to 255 of them; 0, or -50 past the playlists.
 * Entry 0 is the master playlist, whose name is the iPod's (iTunes sets
 * it), once the database is loaded. The Playlists screen and iAP use it. */
#define OSOS_PLAYLIST_NAME     0x0009cf90
/* A key push or release to the UI task (code, down, from_isr): the front
 * buttons and the Simple Remote (its table 0x63ef30, iPodFirm). */
#define OSOS_KEY_EVENT     0x001ac198
/* The power controller's sleep method (self, flag): display off, power mode
 * 2 or 3 (0xb43dc), returns after the wake. */
#define OSOS_SLEEP_METHOD  0x001dfdd4
/* The dock accessory's ID, as the resistor accessory manager (RsistrAccsryMgr,
 * task 0xfebf8) reads it (0x266034): 100 none (its start value), else 0, 1 or
 * 3: the Classic's OSOS_ACCESSORY_ID. Its state is at RAM 0x1081ff74. */
#define OSOS_ACCESSORY_ID  0x1081ff75

/* Headphone jack: GPIOA input
 * (PP5020 0x6000d030), bit 7 set while a plug is in. The jack task 0x28564c
 * monitors pin Jack_GetPin 0x266144 = 15, which GpioPin_Init 0x2218e4 makes
 * port 0, mask 0x80, read at 0x6000d000 + 0x30 (GpioPin_ReadInput 0x2218ac);
 * state 1 = plugged (0x1e2b64). Rockbox's iPod Video headphones_inserted()
 * reads the same bit. */
#define OSOS_HEADPHONE_GPIO 0x6000d030u
#define OSOS_HEADPHONE_BIT  0x80u
#define OSOS_USEC_TIMER 0x60005010 /* PP502x microsecond counter */

/* --- Status bar --------------------- */

/* A status bar's pictures (the play state, the padlock: element + 0x10 =
 * 0x2b00) ask their screen's data object through the lookup (0x21f254) for
 * the BMap of their ID. The data object passes only the music IDs on to the
 * main provider (getter 0x1e804c, which answers the play state); for others
 * the chain is the data object, the language manager, the root (iPodFirm
 * split-clock.md). notify(object, type, ID) posts a change to an object's
 * listeners, which ask again after it (0x21f37c → 0x14a29c). */
#define OSOS_NOTIFY 0x0021f37c

/* --- Audio playback ----------- */

/* The CPU side of playback: the track's type from its extension (UTF-16 path;
 * -1 for none, and the queue drops such a track), the info filler WAV and
 * AIFF share (volume, path, the 0x30-byte track info; 0 or -1), and the
 * media file system the FSbuf task opens tracks through:
 * open(MediaFS_Instance(), volume, path, mode, &file) -> 0, the file's
 * vtable +0 open, +8 read(buf, &len), +0x10 seek(&int64, whence), +0x1c
 * close, +0x24 release, +0x30 block size, +0x38 size (int64). The decoders
 * run on the COP and see only FSbuf's ring. src/pp/flac_media.c. */
#define OSOS_AUDIO_TYPE_FROM_PATH 0x000dc8b0
#define OSOS_TRACK_INFO_FILL_WAV  0x000c7960
#define OSOS_MEDIAFS_INSTANCE     0x001286e4
#define OSOS_MEDIAFS_OPEN         0x0012873c
/* operator new / delete (pool 2): Mem_New, Mem_Delete. */
#define OSOS_MEM_NEW              0x0025a974
#define OSOS_MEM_DELETE           0x0025a8f4

/* --- Now Playing ---------------- */

/* The main provider's rating property: ('Cntl', 0x63c4) answers a
 * {value, min, max} of words, {stars, 0, 5} (MainProvider_GetRatingRange
 * 0x1eb97c; the track's u8 +0x7a / 20). The song change notifies it. */
#define OSOS_PROPERTY_RATING 0x63c4
/* MainProvider_GetRatingRange(provider): that {stars, 0, 5}, static. Asked
 * through the lookup from a song line's context, the rating gives no
 * answer; called on the main provider itself it does. */
#define OSOS_MAIN_PROVIDER_RATING 0x001eb97c

/* --- SysInfoExtended ---------- */

/* The device-info plist's writer, which the builder 0x175c74 writes
 * SysInfoExtended through (the INQUIRY VPD 0xC0 index and pages 0xC2..,
 * 0x12c1b4): add_string(writer, key, C string, depth) and close_dict(writer,
 * depth), the Classic's calls. Like 1.1.2's, add_string formats into 0x100
 * bytes (snprintf "%s<key>%s</key>\n%s<string>%s</string>\n") and does not
 * XML-escape. src/features/sysinfo.c. */
#define OSOS_PLIST_ADD_STRING 0x00148550
#define OSOS_PLIST_CLOSE_DICT 0x00148640

/* --- Album year ---------------------- */

/* Browser_GetAlbumName(browser, index, out): out[0] the UTF-16 units, then
 * up to 255 of them; 0, or -0x32 past the albums. Album `index` is the
 * library's album list: the count at browser + 0xc6c, each album's name
 * index (its first track's +0x34, the album pool's) at browser + 0xc60. */
#define OSOS_BROWSER_ALBUM_NAME   0x0009c9fc
#define OSOS_BROWSER_ALBUM_KEYS   0xc60
#define OSOS_BROWSER_ALBUM_COUNT  0xc6c
/* SortEntry_GetTrack(entry): the entry's track, or 0. A track: + 0x34 its
 * album pool index (Track_GetAlbumName 0x9f8a4 reads the name by it), + 0x76
 * the year, u16 (mhit + 0x34, the parser 0xd7888 stores it at 0xd7a88). */
#define OSOS_SORT_ENTRY_TRACK     0x0009e418
#define OSOS_TRACK_ALBUM_KEY      0x34
#define OSOS_TRACK_YEAR           0x76
#define OSOS_TRACK_ALBUM_NAME     0x0009f8a4 /* (track, out) as above */
/* TrackRef_MakeAlbumString(string, ref): makes `string` the track's album
 * (vtable + 0x4c, TrackRef_GetAlbumText 0x21d354). A TrackRef: vtable slot
 * 0 says it is valid, + 4 its track, + 0x10 its type (2: none to read). */
#define OSOS_TRACKREF_ALBUM       0x0021d3c8
#define OSOS_TRACKREF_TRACK       0x4
#define OSOS_TRACKREF_TYPE        0x10
/* String_AssignUtf16(string, units, count). */
#define OSOS_STRING_ASSIGN_UTF16  0x00223884

/* --- Output rate --------------------- */

/* AudioMixer_SetOutputRate(mixer, rate) -> the rate the codec took: sends a
 * rate control to the codec (on the 5.5G the WM8758, which takes every
 * common rate) and the input device. AudioEngine_RunDecoder (COP) calls it
 * at each track's bind; on a new rate its result is the engine's resampler
 * output, {track rate, result} (SrcRatesProp_Set 0x1f0138), identity in
 * stock. */
#define OSOS_MIXER_SET_OUTPUT_RATE 0x0023ec80
/* DRAM at 0x10000000 is the uncached view of what OSOS runs at 0 (Rockbox
 * pp5020.h NOCACHE_BASE): what the CPU and the COP both read and write. */
#define OSOS_UNCACHED              0x10000000u

/* OSOS's resampler object (the engine's, vtable 0x67709c): + 8 channels,
 * + 0xc bytes per sample, + 0x38 / + 0x3c its block's input / output frames,
 * + 0x7d its mode (0 the x2 / x4 FIR, 1 linear, 2 none). AudioSrc_Process
 * 0x234e60 (slot + 0x1c) is called (resampler, in, out, bytes) by the chunk
 * handler 0x24ab48, in place, with a decoder's whole chunk; the engine then
 * plays f2i(fmul(i2f(bytes), fdiv(i2f(+0x3c), i2f(+0x38)))) bytes of it, or
 * + 0x3c frames when the chunk is one block. The linear mode converts one
 * block only. */
#define OSOS_SRC_PROCESS     0x00234e60
#define OSOS_SRC_CHANNELS    0x08
#define OSOS_SRC_SAMPLE_BYTES 0x0c
#define OSOS_SRC_BLOCK_IN    0x38
#define OSOS_SRC_BLOCK_OUT   0x3c
#define OSOS_SRC_MODE        0x7d
#define OSOS_SRC_MODE_LINEAR 1
/* The soft-float helpers the engine sizes a chunk with (0x24ab48). */
#define OSOS_FLOAT_FROM_INT  0x002a89e8
#define OSOS_FLOAT_DIV       0x002a85c4 /* (a, b) -> a / b */
#define OSOS_FLOAT_MUL       0x002a8ac4
#define OSOS_FLOAT_TO_INT    0x002a8860

#pragma GCC diagnostic pop
