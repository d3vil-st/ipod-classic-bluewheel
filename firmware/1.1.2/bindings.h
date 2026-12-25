/* SPDX-License-Identifier: GPL-3.0-or-later */
/* OSOS 1.1.2 (build 24.1.1.2) native function bindings.
 *
 * Ported from 2.0.4 by signature match and
 * verified against the 1.1.2 image in the disassembly; unresolved symbols are tagged OSOS_1_1_2_UNRESOLVED so a
 * build that pulls one in fails loudly instead of patching the wrong bytes.
 *
 * File-offset <-> runtime address mapping on 1.1.2:
 *     address = file_offset + 0x07ff49b8
 *     file_offset = address + OSOS_LOAD_OFFSET - OSOS_RUNTIME_BASE
 */

#pragma once

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-macros"

/* --- Image layout ------------------------------------------------------- */

#define OSOS_LOAD_OFFSET 0x0000b648

/* --- Core framework (ported, build-verified) ---------------------------- */

/* Resource bank */
#define OSOS_RESOURCE_BANK_INIT_OVERRIDES 0x080f6560u /* ResourceBank_InitOverrides */
#define OSOS_RESOURCE_SET                 0x080f6480u /* ResourceBank_SetResource */
#define OSOS_RESOURCE_NEXT                0x080f6660u /* ResourceBank_NextResource */
#define OSOS_RESOURCE_BANK                0x08173f68u /* 0x08194ed8 in 2.0.4 */
#define OSOS_RESOURCE_GET                 0x080f63d4u /* ResourceBank_GetResource */
#define OSOS_RESOURCE_NAME_SLOT           0x08366074u /* via ResourceName_GetId BL */
#define OSOS_RESOURCE_NAME_MAP            0x08a72aecu /* literal pool of same fn */

/* Strings (libstdc++ wrappers) */
#define OSOS_STRING_INIT    0x083637d0u
#define OSOS_STRING_DESTROY 0x08363778u

/* Menus and Settings */
#define OSOS_MENU_ITEM_CHANGED             0x08236298u
#define OSOS_MENU_ITEMS_REGISTER_TYPE      0x0817364cu /* MenuItems_RegisterResourceType */
#define OSOS_SETTINGS_PROPERTY             0x081bb8e0u /* SettingsModel_GetProperty */
#define OSOS_SETTINGS_ACTION               0x081f2d70u /* Settings_HandleAction */
#define OSOS_PREFERENCES_LOAD              0x080833f0u /* Preferences_LoadFile */
/* The Preferences record: the hook's r0,
 * ctl+4 (Preferences_MigrateVersion runtime 0x08040e58), 0xb88 bytes; offsets
 * from its start = file offsets. Version 0x3c at +0. CFW_BYTE is ctl+0xb8b,
 * the record's last byte, after the u8 fields at ctl+0xb88..0xb8a: no 1.1.2
 * instruction reaches it (immediate scan, 2026-11-12), the same byte as
 * 2.0.4's. DIRTY is ctl+0xb8c, right after the record: Preferences_MarkDirty
 * (runtime 0x0803c2d0) sets it, Preferences_Save (0x0804c02c) writes the file
 * only while it is set, from System_SaveStateForSuspend (0x0804c1a4; disk-mode
 * entry among its callers). Found in the disassembly, not run on a device. */
#define OSOS_PREFS_VERSION                 0x3c
#define OSOS_PREFS_CFW_BYTE                0xb87
#define OSOS_PREFS_DIRTY                   0xb88

/* Files */
#define OSOS_FILE_OPEN  0x080379b4u /* File_OpenLegacyPath */
#define OSOS_FILE_READ  0x08037a68u /* File_ReadLegacyHandle */
#define OSOS_FILE_CLOSE 0x08037914u /* File_CloseLegacyHandle */
#define OSOS_FILE_WRITE 0x08038198u /* File_WriteLegacyHandle: (handle, buf, size, flags, &written), as 2.0.4's */
/* Files by path on the data volume (a C string from the volume's root, '/' between its parts; the last argument is the
 * volume, 0): delete a file (0, or 7 when there was none), rename one (the old path, then the new name alone: it stays
 * in its folder; fails when a file of that name exists), whether a path exists (1), and a folder made with its parents
 * (0, or 0xd when it was there). Task context: they wait for the volume. */
#define OSOS_FS_DELETE_FILE 0x08061848u
#define OSOS_FS_RENAME      0x080cf6ecu
#define OSOS_FS_EXISTS      0x080cf678u
#define OSOS_FS_MAKE_DIRS   0x080778d4u
#define OSOS_FILE_GETSIZE 0x08037934u /* File_GetSizeLegacyHandle */

/* Task services (RTXC kernel wrappers). Entry words are verified at assembly
 * against the real 1.1.2 image, same as 2.0.5. */
#define OSOS_TASK_SPAWN              0x080c4c54u
#define OSOS_SCHEDULER_DELAY         0x08033cd0u /* Scheduler_YieldOrDelay */

/* --- Deferred: full-profile symbols ------------------------------------ */

/* Native structure offsets copied from 2.0.4. Only the albums vector is
 * verified on 1.1.2 (0xca4, not 2.0.4's 0xeb0); treat the browser offsets
 * as unverified until a feature re-derives them. */
#define OSOS_BROWSER_ALBUMS_OFFSET         0x00000ca4 /* verified, see album year */

/* --- Bluetooth (CFW_EXTRA) ---------------------------------------------- */
/* Ported from bindings-2.0.4.h (2026-10-24). Each one is a whole-function
 * masked-signature match, re-read side by side
 * with the 2.0.4 disassembly: same instructions, same struct offsets, only
 * branch targets and literal pools differ. */

/* Task message loop: context getter (returns ctx, port at +0x1c, handler
 * registry at +0x20, both offsets identical in the 1.1.2 loop 0x081055a4),
 * handler registration and async post. */
#define OSOS_TASK_CONTEXT             0x080a6814u /* 0x080c0950 in 2.0.4 */
#define OSOS_TASK_CONTEXT_PORT        0x1c
#define OSOS_MESSAGE_ADD_HANDLER      0x08105a58u /* 0x081215a8 in 2.0.4 */
#define OSOS_MESSAGE_POST             0x08105c00u /* 0x08121750 in 2.0.4 */
/* S5L8702 timer E count, 1 MHz (hardware; same SoC as 2.0.4's 0x083600a8). */
#define OSOS_USEC_TIMER               0x3c7000b4u
/* "controller.<name>" event poster: same body as 2.0.4 0x08129c20 (only BL
 * offsets and the event type 0x27 vs 0x2a differ; its first BL is
 * String_Init 0x083637d0). */
#define OSOS_CONTROLLER_POST_EVENT    0x0810d7e4u

/* MenuItem_SetVisible (0x124-byte match with 2.0.4 0x0819472c). */
#define OSOS_MENU_ITEM_SET_VISIBLE    0x0817384cu

/* Volume controller singleton. Volume_GetInstance 0x08137f48 caches it at
 * 0x08911978; Volume_InitController 0x08138334 stores vtable 0x088d2e10,
 * whose +0x54 / +0x5c / +0x64 slots hold SetVolume 0x08138240, GetVolume
 * 0x0813817c and MaxVolume 0x081380e4: the 2.0.4 layout. */
#define OSOS_VOLUME_INSTANCE          0x08911978u
#define OSOS_VOLUME_GET_LEVEL         0x5c
/* Same vtable layout as 2.0.4: Volume_Set 0x08138240 at +0x54,
 * Volume_GetCurrent +0x5c, Volume_GetMax +0x64 (vtable 0x088d2e10). */
#define OSOS_VOLUME_GET_MAX           0x64
#define OSOS_VOLUME_SET               0x54

/* System power mode byte (see bindings-2.0.4.h). The 1.1.2 handler has the
 * same code-to-mode mapping instruction for instruction; its literal pool
 * points here. */
#define OSOS_POWER_MODE               0x08911ac4u
/* Power_BoostAtLeast(n) (ARM, in IRAM0: run-time address = 0x22000000 + its file offset 0x4bc8 - 0x800 - the
 * power code is part of the IRAM0 block copied at boot, NOT at file_offset + 0x07ff49b8; one literal points here):
 * Power_RequestFlags (0x2200ae2c) word 3 = max(it, n), then the level is evaluated again; a non-zero word 3 holds
 * OSOS's power level at 0 (full speed), and the profile thread takes 50 from it every 100 ms. Same bytes as 2.0.4's.
 * The additional formats' 36 MHz for the DSP (src/formats/pace.h). */
#define OSOS_POWER_BOOST              0x220043c8u

/* Minutes from light sleep to deep sleep (see firmware/2.0.4/bindings.h):
 * PowerUI_EnterLightSleep 0x08178c60 loads it through
 * its literal at 0x08178d9c. Debug only. */
#define OSOS_DEEP_SLEEP_MINUTES       0x08912104u

/* LanguageProvider (see firmware/2.0.4/bindings.h): Activate 0x081068c4 is 2.0.4's 0x08122bf8
 * instruction for instruction (the 24-hour byte +0x4c8, format 0x11 at
 * +0x477), FormatById (vt+0x84, 0x0825c9e8) is 2.0.4's word for word, and
 * the idle clock's FormatDateTime call with format 0x12 is at 0x081c749c,
 * as 2.0.4's at 0x081ece50. src/features/clock24.c. */
#define OSOS_LANGUAGE_ACTIVATE        0x081068c4u
#define OSOS_LANGUAGE_24_HOUR         0x4c8
#define OSOS_LANGUAGE_IDLE_TIME_FORMAT 0x487

/* Dock accessory ID: signed byte the accessory
 * task 0x080a4b88 stores the pin-21 ID resistor class in (PMU ADC channel 1;
 * 100 = none, else 0..15). It opens UART0 for iAP only on a later event.
 * State struct literal at 0x080a4b8c, byte +1. */
#define OSOS_ACCESSORY_ID             0x089120a1u

/* Headphone jack (see firmware/2.0.4/bindings.h): the same S5L8702 pin,
 * PDAT10 bit 6. Hardware, so not looked up in 1.1.2's code. */
#define OSOS_HEADPHONE_GPIO           0x3cf00144u
#define OSOS_HEADPHONE_BIT            0x40u

/* The iPod's name (see firmware/2.0.4/bindings.h). DiskMode_ExitIfBrowserReady
 * 0x0818ab64 has the same holder chain with literal 0x089117e8;
 * DiskMode_Exit 0x08045ad8 keeps the database at browser + 0xd44.
 * Database_FindMasterPlaylist 0x08047eec and ImportStringCache_Read
 * 0x0808fc30; the playlist title cache is
 * at +0xcc / +0x124 as on 2.0.4 (iTunesDB_ImportPlaylists 0x08070b50). */
#define OSOS_MEDIA_BROWSER_HOLDER     0x089117e8u
#define OSOS_BROWSER_DATABASE         0xd44
#define OSOS_DATABASE_MASTER_PLAYLIST 0x08047eecu
#define OSOS_IMPORT_STRING_CACHE_READ 0x0808fc30u

/* Localization (see firmware/2.0.4/bindings.h): manager global from
 * ResourceBank_Get (0x08173f68, literal 0x08173f88); the same map walk in
 * 0x0825cf7c. Resource_GetString 0x082362f8. */
#define OSOS_RESOURCE_MANAGER         0x08949370u
#define OSOS_RESOURCE_GET_STRING      0x082362f8u
/* The image `id` as the UI draws it, bitmap(resources, id), beside the string
 * getter; and the UI's selection, whose vtable +0x168 gives the row the
 * shown list rests on: as Settings > Main Menu draws its check marks. */
#define OSOS_RESOURCE_GET_BITMAP      0x082362e8u
#define OSOS_UI_SELECTION             0x0815db50u

/* UART0 interrupt (see firmware/2.0.4/bindings.h): Irq_RegisterBootHandlers
 * 0x08035734 registers IRQ 24 with UART_IrqStub (literal 0x080358ac);
 * IrqObject_SetHandler 0x0813e688 calls the two veneers
 * (0x080159b0 / 0x080159c0); IrqObject_InstallAndEnable then enables the line
 * through 0x080159d0 (IrqObject_Enable 0x0813e6e0).
 * The IRAM kernel targets differ from 2.0.4's. */
#define OSOS_UART_IRQ                 24u
#define OSOS_UART_IRQ_STUB            0x082742ecu
#define OSOS_KERNEL_GET_IRQ_CONTROLLER 0x080159b0u
#define OSOS_KERNEL_SET_IRQ_HANDLER   0x080159c0u
#define OSOS_KERNEL_ENABLE_IRQ        0x080159d0u

/* Counting semaphore (see firmware/2.0.4/bindings.h); matched by instruction
 * shape, 0x0806a898 (Semaphore_Init, not Mutex_Init 0x08051b78) /
 * 0x080b5efc / 0x08033cec. */
#define OSOS_SEMAPHORE_INIT           0x0806a898u
#define OSOS_SEMAPHORE_SIGNAL         0x080b5efcu
#define OSOS_SEMAPHORE_WAIT_TIMEOUT   0x08033cecu

/* Input_KeyEvent(key, down, from_isr). No signature match (1.1.2 has no
 * separate hold-timer path); found through its caller 0x082209bc, the
 * 1.1.2 copy of 2.0.4's 0x0824ed14 (key 0x30 down, then up). Posts
 * 'kDwn' / 'kUp ' to the UI task. The key-code table at 0x08375e98 and
 * the audio.* Silver bindings are the same as 2.0.4. */
#define OSOS_INPUT_KEY_EVENT          0x08170e94u

/* The click wheel as its driver leaves it for the UI: the state (a "told"
 * byte at +0, the position at +0xc in the wheel's own steps, 96 a turn, and
 * at +0x10 the position the UI last read), the routine that notes the time
 * of a move, for the speed, and the one that tells the UI (it sets "told" and
 * queues the wheel message; the driver calls it only while "told" is 0). The
 * remote plugin turns the wheel through them (src/features/remote.c). The 2.0.4 three, found by their
 * instructions. */
#define OSOS_WHEEL_STATE              0x089116d8u
#define OSOS_WHEEL_STAMP              0x08063de4u
#define OSOS_WHEEL_NOTIFY             0x08063e74u

/* The audio.* key handlers (2.0.4 bindings.h), called on the UI task so no
 * key event wakes the backlight. 1.1.2 has them as TSilverGlobalCntlr
 * virtuals (vtable 0x088d8854: +0x1c4 play/pause, +0x1c8 next,
 * +0x1d0 previous; HandleAction 0x0819f614); same bodies as 2.0.4,
 * media kind at P vt+0x1a8 (2.0.4 +0x1c0). Found 2026-11-11, untested. */
#define OSOS_HANDLE_AUDIO_NEXT        0x081a0b5cu
#define OSOS_HANDLE_AUDIO_PREVIOUS    0x081a1310u
#define OSOS_HANDLE_AUDIO_PLAYPAUSE   0x081a14b0u
#define OSOS_PLAYER_VT_MEDIA_KIND     0x1a8

/* --- Resampler lock (src/features/resampler_lock.c) ---------------------------- */
/* Whole-function matches: Audio_SetResamplerRateRatio (0x54),
 * Audio_UpdateConverterEnabled (0x38), the CS42L55 rate programmer
 * (0x128) and the track-bind setter 0x0816c18c (0x9c, = 2.0.4 0x0818c564). */
#define OSOS_AUDIO_SET_RESAMPLER_RATIO  0x081b7f70u
#define OSOS_AUDIO_RESAMPLER_RESTART    0x081b7ff4u
#define OSOS_AUDIO_CODEC_SET_RATE       0x0808e028u

/* --- Clicker 4-state cycle (src/features/clicker.c) ---------------------------- */
/* Same mechanism as 2.0.4. The pref dispatcher 0x08147694 (vtable slot
 * 0x088d40c4, the 2.0.4 slot layout) has the Clicker key's 4-state
 * branch byte-identical to 2.0.4 (state symbol at chain+0x56, pref bits
 * 0/1 -> obj+0x43/+0x42). The toggle handler 0x081bd660 is a whole-function
 * match (chain at controller+0x378) and tail-calls ShowSetting_Clicker
 * 0x081bc9c4. Bank / key / item ids are the 2.0.4 values; the Clicker
 * row is SettingsMenu_ListItem_Clicker = 0x0dad0bb3 on 1.1.2. */
#define OSOS_CLICKER_PREF_BANK   0x70724944u  /* 'DIrp' */
#define OSOS_CLICKER_PREF_KEY    0x0000608cu
#define OSOS_CLICKER_SHOW        0x081bc9c4u
#define OSOS_PREF_DISPATCH       0x08147694u
#define OSOS_CHAIN_STATE_SYM     0x56u

/* --- Album year (src/features/album_year.c, src/features/now_playing_year.c) -------- */
/* MediaItem vtable 0x088ee924 (18/18 portable slots agree with 2.0.4's
 * 0x089a5b30): +0x08 valid, +0x54 album text, +0xb4 year (record+0x7a,
 * item->record at +8, both as on 2.0.4). Album text calls
 * SongRecord_ReadAlbumUtf16 and NativeString_AssignUtf16 the 2.0.4 way.
 * Albums model vtable 0x088d0204: +0x14 title getter, which reads the
 * browser at model+0x40, the albums vector at browser+0xca4 (24-byte
 * entries) and MediaBrowser_ReadAlbumName. The group callback
 * (MediaBrowser_AccumulateAlbumGroup) matches the 2.0.4 body with
 * +0xca4 and the same record fields (+0x34 token, +0x2c, +0x15, +0x8f).
 * Alloc / free are the 8-byte heap thunks, pinned through 9 and 7 ported
 * BL sites (all agree). */
#define OSOS_MEDIA_ITEM_VALID             0x08266158u
#define OSOS_MEDIA_ITEM_ALBUM_TEXT        0x08265c50u
#define OSOS_MEDIA_ITEM_ALBUM_TEXT_SLOT   0x088ee978u
#define OSOS_RECORD_ALBUM_NAME            0x08032b0cu
#define OSOS_NATIVE_STRING_ASSIGN_UTF16   0x0823a464u
#define OSOS_MODEL_ALBUM_TITLE            0x08115600u
#define OSOS_BROWSER_ALBUM_NAME           0x0802ffccu
#define OSOS_BROWSER_ALBUM_GROUP          0x080a5360u
#define OSOS_IMPORT_ALLOC                 0x0803ac6cu
#define OSOS_IMPORT_FREE                  0x0803ab00u
/* Return-address band of list-row title reads (CoverFlow calls the same
 * model from outside it). 2.0.4's on-device band [0x08140000, 0x08170000)
 * mapped through link order: its edges sit in 0x0813ff8c (-> 0x081235d0,
 * +0x74) and just before 0x081700cc (-> 0x08150a9c, delta 0x1f630). The
 * mapping of every function in between is monotonic, so each vt+0x14 call
 * site keeps its side of the band. */
#define OSOS_ALBUM_LIST_LR_LO             0x08123644u
#define OSOS_ALBUM_LIST_LR_HI             0x081509d0u

/* Status bar: the Power getter 0x08179174's provider
 * thunk and the provider-chain lookup, as on 2.0.4. */
#define OSOS_POWER_PROPERTY_THUNK         0x0826cab4u
#define OSOS_UI_RESOURCE_LOOKUP           0x08236130u

/* SysInfoExtended's plist writer (see firmware/2.0.4/bindings.h;
 * 0x080fd0cc / 0x080fd1bc). 1.1.2's add_string formats into 0x100 bytes and
 * does not XML-escape the value. */
#define OSOS_PLIST_ADD_STRING         0x080fd0ccu
#define OSOS_PLIST_CLOSE_DICT         0x080fd1bcu
/* Clock_GetDateTime(out): the iPod's local time, 12 bytes (src/core/plugin_log.h
 * struct cfw_date). */
#define OSOS_CLOCK_GET                0x08041a0cu
/* Its other calls, all (writer, key[, value], depth); and the C++ library's
 * new[] and delete[], which the plist's block comes from (src/formats/codecs.c). */
#define OSOS_PLIST_OPEN_DICT          0x080fd00cu
#define OSOS_PLIST_ADD_BOOL           0x080fd144u
#define OSOS_PLIST_ADD_INTEGER        0x080fcf14u
#define OSOS_BLOCK_NEW                0x0826cb98u
#define OSOS_BLOCK_DELETE             0x0826cb38u

#pragma GCC diagnostic pop

/* Audio sources, ported from 2.0.4 by masked
 * signature (each a unique match; the loaders, PCM/WAV source methods and the
 * extension table are the same code). AudioSource_Create(owner, path, &out)
 * returns 1 for an unknown extension; sources open files through the buffered
 * file stream FUN(memory[0x114], path, buffer 0x400, 1). */
#define OSOS_SOURCE_FACTORY           0x081d91e0u
#define OSOS_FILE_STREAM_INIT         0x081c4b9cu
#define OSOS_CPP_NEW                  0x0826cbf8u  /* operator new(size) */
#define OSOS_CPP_DELETE               0x0826cb48u  /* operator delete(p) */

/* Now Playing for the companion (bt.c, ble profile; see firmware/2.0.4/
 * bindings.h). Found 2026-11-09 by instruction shape and vtable layout
 * against 2.0.4, each one compared. Player_Get 0x08152770 caches the
 * player at g_PlayerHolder 0x08911950 + 4, as 2.0.4 does (object 0xa68 bytes,
 * 2.0.4 0xa6c). The constructor 0x0815320c sets vtable 0x088d42a4 and the
 * second interface (+0x14) to vtable + 0x1c8. The fields are 2.0.4's: state
 * +0x93d (vt+0x178 is `ldrb r0,[r0,#0x93d]`; the ==1 / ==2 / ==0 tests and the
 * scrub byte +0x93e follow), index +0x5c (vt+0x148), mutex +0xa4c, engine
 * +0x54. The primary vtable is laid out differently: elapsed / remaining are
 * vt+0x168 / +0x16c (2.0.4 +0x17c / +0x180), current item vt+0x14c, which
 * calls the item-at-index slot +0x15c (2.0.4 +0x170). Elapsed, remaining
 * and SeekTo are exact instruction-shape matches of 2.0.4's; the lock and
 * unlock are single-branch veneers to the recursive mutex. */
#define OSOS_PLAYER_INSTANCE          0x08911954u
#define OSOS_PLAYER_STATE             0x93d
#define OSOS_PLAYER_INDEX             0x5c
#define OSOS_PLAYER_MUTEX             0xa4c
#define OSOS_PLAYER_LOCK              0x082286c0u
#define OSOS_PLAYER_UNLOCK            0x082286c4u
#define OSOS_PLAYER_ELAPSED_MS        0x0814fa40u
#define OSOS_PLAYER_REMAINING_MS      0x08150000u
#define OSOS_PLAYER_SEEK              0x08152094u
/* Player_GetCurrentItem (vt+0x14c): `ldr r3,[r0]; mov r2,r1; ldr r3,[r3,#0x15c];
 * ldr r1,[r0,#0x5c]; bx r3`. MediaItem_Init is an exact shape match and stores
 * the MediaItem vtable 0x088ee924 (OSOS_MEDIA_ITEM_ALBUM_TEXT_SLOT - 0x54). */
#define OSOS_PLAYER_CURRENT_ITEM      0x0814faccu
#define OSOS_MEDIA_ITEM_INIT          0x082343e4u
/* The title / artist readers sit next to OSOS_RECORD_ALBUM_NAME with 2.0.4's
 * string caches (+0xc0 / record[10], +0x118 / record[0xb]); MediaItem vtable
 * +0x50 / +0x58 (0x08265ad0 / 0x082661a0) call them. */
#define OSOS_RECORD_TITLE_NAME        0x08032ed0u
#define OSOS_RECORD_ARTIST_NAME       0x08032b58u

/* Hardware services: IapState_AppendPowerBattery 0x081cf684 matches
 * 2.0.4's body and gets the object from HwServices_Get 0x08220810, which
 * caches it at 0x08912d4c. Its vtable 0x088f06b8 has 2.0.4's getters:
 * +0x50 is `mov r0,#0x100; bx lr`, +0x4c the level, +0x54 the charge status. */
#define OSOS_HW_SERVICES_INSTANCE     0x08912d4cu
#define OSOS_HW_EXTERNAL_POWER        0x44
#define OSOS_HW_POWER_FLAG            0x48
#define OSOS_HW_BATTERY_LEVEL         0x4c
#define OSOS_HW_BATTERY_MAX           0x50
#define OSOS_HW_CHARGE_STATUS         0x54

/* Shuffle and repeat (see firmware/2.0.4/bindings.h). The second interface's
 * thunks at +0x3c / +0x40 / +0x44 / +0x48 (`sub r0,r0,#0x14; b`), counted
 * back from the shared `ldrb r0,[r0,#0x938]` slot +0x60. Get/SetRepeat use
 * preference 0x605e (mode + 0x605f) as on 2.0.4; GetShuffle reads the play
 * order's flags at player + 100; SetShuffle rebuilds the play order. */
#define OSOS_PLAYER_GET_SHUFFLE       0x0814effcu
#define OSOS_PLAYER_SET_SHUFFLE       0x0814f09cu
#define OSOS_PLAYER_GET_REPEAT        0x08150574u
#define OSOS_PLAYER_SET_REPEAT        0x08150858u

/* SM1 audio DSP for the additional formats (src/formats/formats.c); see the
 * 2.0.4 bindings for what each call does. Ported by masked signature
 * (B/BL offsets and pointer literals masked, one unique match each), the
 * globals from SM1_ConfigureCodec 0x0808170c's literals. 1.1.2 keeps the
 * driver's handle byte at +1 of its record (2.0.4: +0). */
#define OSOS_SM1_HANDLE_BYTE          0x0896a685u  /* driver record 0x0896a684 + 1 */
#define OSOS_SM1_CONTEXT              0x08015860u  /* the player's context: +0x58 codec id (0 = AAC) */
#define OSOS_SM1_DMA_COMMAND          0x080ba768u
#define OSOS_SM1_FIFO_DRAIN           0x080bfabcu
#define OSOS_SM1_IRQ_SETUP            0x08089808u
#define OSOS_SM1_SET_MEMMAP           0x0807d24cu
#define OSOS_SM1_LOAD_IMAGE           0x0809a74cu
#define OSOS_SM1_REG_988              0x080b2794u
#define OSOS_AUDIO_RING_WRITE         0x08015a18u  /* (ring, -, pcm, pairs, -, ms, flags, track): the mixer's ring */

/* Waveform seek bar (src/features/waveform.c; see firmware/2.0.4/bindings.h). ProgressBar_Draw, the graphics context
 * calls and the view helpers are 2.0.4's instruction for instruction (calls aside); the bar's and the context's fields
 * are the same. */
#define OSOS_PROGRESS_BAR_DRAW        0x081de364u
#define OSOS_GFX_CONTEXT_INIT         0x0822abb4u
#define OSOS_VIEW_PREPARE_CONTEXT     0x08232c78u
#define OSOS_GFX_SURFACE_LOCK         0x080b1b30u
#define OSOS_GFX_SURFACE_UNLOCK       0x080ad100u
#define OSOS_VIEW_LOCAL_BOUNDS        0x082648c4u
#define OSOS_GFX_DRAW_LINE            0x0822a664u

/* Battery percent (src/features/battery.c). TPowerStatusView, the status bars' battery (view kind 'psts'), holds 31
 * pictures; its refresh works out which for all such views and calls SHOW(view, the level's 0..22, the one over it
 * 23..30) for each. Its draw is the plain view's. READ_ADC(out) reads the battery's voltage (0: read; mV = raw * 2000 /
 * 1023 + 2250); THRESHOLDS() gives the 15 readings OSOS makes its level of. */
#define OSOS_BATTERY_SHOW             0x08172438u
#define OSOS_BATTERY_READ_ADC         0x0827a250u
#define OSOS_BATTERY_THRESHOLDS       0x08279edcu
#define OSOS_VIEW_DRAW                0x08232efcu  /* (view) */
#define OSOS_VIEW_IS_VISIBLE          0x08264a98u  /* (view) */
#define OSOS_VIEW_INVALIDATE          0x0823245cu  /* (view): all of it, without a view's own part of that */

/* Format badge (src/features/badge.c). The track loader copies the audio source's description of the track it has
 * opened with LOADER_COPY(to, from, bytes). PLAYBACK_PROPERTY(model, type, property, out) answers Now Playing's views;
 * at a new track the model tells its views of each property, and calls ROUND_END. */
#define OSOS_LOADER_COPY              0x08015720u
#define OSOS_PLAYBACK_PROPERTY        0x081c71d8u
#define OSOS_PLAYBACK_ROUND_END       0x0815db50u
#define OSOS_BAR_PROPERTY             0x44
#define OSOS_BAR_RECT                 0x80
#define OSOS_BAR_VALUE                0xa8
#define OSOS_BAR_MIN                  0xac
#define OSOS_BAR_MAX                  0xb0
#define OSOS_BAR_KNOB                 0xc0   /* the knob image's ID: not 0 on the scrubbing bar only */
#define OSOS_BAR_CHAPTERS             0xb4   /* the number of chapter marks the bar draws */
#define OSOS_BAR_CHAPTER_IMAGE        0xbc   /* the chapter mark's image, made (from its ID, +0xb8) when they are drawn */
#define OSOS_BAR_KNOB_IMAGE           0xc4   /* the knob's image, made from it by vt+0x134 (the draw runs that first) */
#define OSOS_BAR_LOAD_IMAGES          0x134
#define OSOS_BAR_EMPTY_IMAGE          0xcc   /* the unfilled bar's image (made from its ID at +0xc8 by vt+0x134) */
#define OSOS_BAR_FULL_IMAGE_ID        0xe0   /* the fill's image ID (the scrubbing bar has the unfilled bar's there) */
#define OSOS_BAR_PROVIDER             0x38   /* the resources its images come from */
/* Image(object of OSOS_IMAGE_BYTES, provider, resource ID): what the bar's image loader makes its images with. */
#define OSOS_IMAGE_CONSTRUCT          0x080fe1bcu
#define OSOS_IMAGE_BYTES              0xc8
#define OSOS_BAR_FULL_IMAGE           0xe4   /* the fill's image (from its ID at +0xe0) */
#define OSOS_IMAGE_GET_BOUNDS         0x0825bf10u  /* (rect out, image): {0, 0, height, width} */
#define OSOS_IMAGE_DRAW               0x0825bd4cu  /* (image, ctx, source rect, rect in the view, alpha) */
/* What the image draw starts with: the image's pixels loaded (flag +8), into the context (+0xc4) it draws them from. */
#define OSOS_IMAGE_LOAD               0x0825bf5cu
#define OSOS_IMAGE_LOADED             0x8
#define OSOS_IMAGE_CONTEXT            0xc4
/* A pixmap's calls around a draw into it (pixmap, rect in its rows and columns): before, its watchers told; after,
 * told again and the rect added to what changed. */
#define OSOS_PIXMAP_BEGIN             0x08086284u
#define OSOS_PIXMAP_END               0x0808e1d4u
#define OSOS_NP_POSITION_PROPERTY     0x7f0fu
/* The song record's iTunesDB id (u64): the iTunesDB import stores the mhit's dbid (+0x70) there (0x080719e0). */
#define OSOS_RECORD_DBID              0x110
/* The song record's media type (the mhit's, +0xd0): the waveform is music's only. */
#define OSOS_RECORD_MEDIA_TYPE        0xba
#define OSOS_RECORD_MEDIA_TYPE_U16    1     /* 1.1.2 keeps its low 16 bits only */
/* What else the import keeps of a track in its record (src/features/badge.c): kilobits a second (u16),
 * the file's type (u16, OSOS's own code for the mhit's +0x90) and the file's name after
 * iPod_Control/Music, "F00\ABCD.mp3", at most 35 characters and a 0. */
#define OSOS_RECORD_KILOBITS          0x78
#define OSOS_RECORD_FILE_TYPE         0x80
#define OSOS_RECORD_FILE_NAME         0xbc
/* The bar's chapter marks: ProgressBar_DrawChapterMarks(bar, ctx, rect), vt+0x138 (the stock draw's last call). */
#define OSOS_BAR_DRAW_CHAPTERS_SLOT   0x138
/* The player's item at a play-queue index (Player_GetCurrentItem calls it with the current index, player +0x5c). */
#define OSOS_PLAYER_ITEM_AT_SLOT      0x15c
/* The artwork library's queue processor; ArtworkLoadTask (0x081dfed8) calls it each time its semaphore wakes it. */
/* The artwork library as ArtworkLoadTask gets it (library(manager(), 0)), the task's starter (once: flag +0x73) and its
 * wake (vt+0x28 of the vtable its constructor stores, called directly: signals the task's semaphore, +0x4c), what
 * an artwork request does. */
#define OSOS_ARTWORK_MANAGER          0x0818bdb8u
#define OSOS_ARTWORK_LIBRARY          0x0818ba4cu
#define OSOS_ARTWORK_START_TASK       0x081e02c4u
#define OSOS_ARTWORK_WAKE             0x081e0a48u
#define OSOS_ARTWORK_PROCESS          0x081e0d9cu
/* operator new: a block of OSOS's heap (never freed by us). Plugins load into
 * one each (src/core/plugins.c). */
#define OSOS_OPERATOR_NEW             0x0826cbf8u
/* The plugins' store (src/core/plugins.c), a block of the firmware partition
 * read and written as OSOS does its `hash` component's: the disk service held
 * meanwhile (ServiceRequest_Acquire(0x33, 1) / _Release(0x33, 1000)), disk 0
 * (Disk_GetByIndex) made ready, the partition's first block from the system
 * MBR (Disk_FindFirmwarePartition(disk, &start, &length): 0 when found), and
 * a buffer the drive takes ({data, allocation}: alloc(&buffer, bytes),
 * free(&buffer)). The 2.0.4 functions, found by their instructions. */
#define OSOS_SERVICE_REQUEST_ACQUIRE  0x08025ac4u
#define OSOS_SERVICE_REQUEST_RELEASE  0x08025a04u
#define OSOS_DISK_GET_BY_INDEX        0x081c207cu
#define OSOS_DISK_ENSURE_OPEN         0x08126638u
#define OSOS_DISK_FIND_FIRMWARE_PARTITION 0x0808f8f4u
#define OSOS_IO_BUFFER_ALLOC          0x0817b4acu
#define OSOS_IO_BUFFER_FREE           0x0817b4ecu
/* OSOS's own restart, as it ends a firmware update over USB (the eject after
 * a flash): four calls in this order, none with a result: flush(), sync(0),
 * wait(10), reset(), which does not return. The names are their places in
 * that sequence; the second leads into the display driver. The Plugins
 * menu's Restart (src/core/plugins.c). The 2.0.4 calls, found by their
 * instructions. */
#define OSOS_RESTART_FLUSH            0x08025a6cu
#define OSOS_RESTART_SYNC             0x083250a8u
#define OSOS_RESTART_WAIT             0x08015718u
#define OSOS_RESTART_RESET            0x08322b10u
/* Preferences_Save(ctl): writes the Preferences file if the record is dirty;
 * ctl is the record's controller, 4 bytes before the record. OSOS calls it
 * as it goes to sleep or into disk mode, not on the restart above, so the
 * Plugins menu's Restart calls it first. */
#define OSOS_PREFERENCES_SAVE         0x0804c02cu
