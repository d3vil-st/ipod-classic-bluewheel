/* SPDX-License-Identifier: GPL-3.0-only */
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

/* Files */
#define OSOS_FILE_OPEN  0x080379b4u /* File_OpenLegacyPath */
#define OSOS_FILE_READ  0x08037a68u /* File_ReadLegacyHandle */
#define OSOS_FILE_CLOSE 0x08037914u /* File_CloseLegacyHandle */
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
