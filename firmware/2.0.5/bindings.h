/* SPDX-License-Identifier: GPL-3.0-or-later */
/* OSOS 2.0.5 (build 38.2.0.5, the 2012 iPod classic) native bindings.
 *
 * The same symbols as firmware/2.0.4/bindings.h, ported from 2.0.4: each
 * function by its instruction signature (branch and literal offsets and
 * absolute pointers masked), duplicates and changed functions by their
 * callers' BLs, globals by the literals of signature-matched code, vtable
 * slots by what they hold; struct offsets checked where 2.0.5's code
 * differs (Preferences, Volume, below).
 *
 * File-offset <-> runtime address mapping on 2.0.5:
 *     address = file_offset + 0x07ff4868
 *     file_offset = address + OSOS_LOAD_OFFSET - OSOS_RUNTIME_BASE
 */

#pragma once

#define OSOS_RESOURCE_BANK_INIT_OVERRIDES 0x08111f00
#define OSOS_STRING_INIT 0x083cf82c
#define OSOS_STRING_DESTROY 0x083cf7d4
#define OSOS_RESOURCE_NAME_SLOT 0x083d242c
#define OSOS_RESOURCE_NAME_MAP 0x08ae02c4
#define OSOS_RESOURCE_SET 0x08111e20
/* MediaItem class vtable at 0x089ada34, slot 21 (byte offset 0x54): the
 * album-text getter. Disassembly at 0x0829a2d4: validity check then
 * 0x0804a814(record, &buf) + 0x0826cfa0(out, buf, units). Single
 * album_text implementation for every media item class (Song/Audiobook/
 * Podcast); vtable scan confirmed no override anywhere else. */
#define OSOS_MEDIA_ITEM_ALBUM_TEXT 0x0829a2d4
#define OSOS_MEDIA_ITEM_ALBUM_TEXT_SLOT 0x089ada88
#define OSOS_RECORD_ALBUM_NAME 0x0804a814
#define OSOS_RESOURCE_NEXT 0x08112000
#define OSOS_RESOURCE_BANK 0x0819579c
#define OSOS_RESOURCE_GET 0x08111d74
#define OSOS_MENU_ITEM_CHANGED 0x08268d34
#define OSOS_MENU_ITEMS_REGISTER_TYPE 0x08194df0
#define OSOS_SETTINGS_ACTION 0x0821daf4
#define OSOS_MEDIA_ITEM_VALID 0x0829a7dc
#define OSOS_FILE_OPEN 0x0804f784
#define OSOS_FILE_READ 0x0804f838
#define OSOS_FILE_CLOSE 0x0804f6e4
/* Files by path on the data volume (a C string from the volume's root, '/' between its parts; the last argument is the
 * volume, 0): delete a file (0, or 7 when there was none), rename one (the old path, then the new name alone: it stays
 * in its folder; fails when a file of that name exists), whether a path exists (1), and a folder made with its parents
 * (0, or 0xd when it was there). Task context: they wait for the volume. */
#define OSOS_FS_DELETE_FILE 0x08079eecu
#define OSOS_FS_RENAME      0x080e9cfcu
#define OSOS_FS_EXISTS      0x080e9c88u
#define OSOS_FS_MAKE_DIRS   0x08090840u
/* FS_Write(handle, buf, size, flags, &written): 0 on success; flags bit 0
 * flushes (Preferences_Save 0x08063760: FS_Open(&path, 'data', 2, &h),
 * FS_Write(h, buf, size, 1, &n), FS_Close(h)). */
#define OSOS_FILE_WRITE 0x0804ff68
/* FS_GetSize: handle in r0, pointer to 64-bit size out in r1 (fills [r1]=lo
 * [r1+4]=hi). Verified in the disassembly against the 1.1.2 offset
 * pattern (FS_Open - 0x80). */
#define OSOS_FILE_GETSIZE 0x0804f704
#define OSOS_PREFERENCES_LOAD 0x0809c69c
/* The Preferences record: OSOS_PREFERENCES_LOAD
 * gets it in r0; offsets from its start = file offsets. Version 0x3f at +0
 * (a loaded or default record). 2.0.5's record is 0xb90 bytes, 2.0.4's
 * plus one u8 at +0xb8c (ctl+0xb90, written by the version 0x3f migration)
 * and 3 bytes of padding; the defaults write the same fields at the same
 * offsets as 2.0.4. CFW_BYTE is alignment padding no 2.0.5 code touches
 * (ctl+0xb8b; an immediate scan finds only data decoded as code, the same
 * hits as 2.0.4's); OSOS saves the record at sleep and disk-mode entry while
 * the DIRTY byte (ctl+0xb94, right after the record; Preferences_MarkDirty
 * 0x080537bc) is set. */
#define OSOS_PREFS_VERSION 0x3f
#define OSOS_PREFS_CFW_BYTE 0xb87
#define OSOS_PREFS_DIRTY 0xb90
#define OSOS_LOAD_OFFSET 0x0000b798

#define OSOS_NATIVE_STRING_ASSIGN_UTF16 0x0826cfa0

/* Shared CFW metadata retained during stock track import. */
#define OSOS_IMPORT_ALLOC 0x0805232c
#define OSOS_IMPORT_FREE 0x080521c0

#define OSOS_BROWSER_ALBUM_GROUP 0x080bf518
#define OSOS_MODEL_ALBUM_TITLE 0x08132508
/* Return-address band of list-row title reads; CoverFlow calls the same
 * model from outside it (on-device probe). */
#define OSOS_ALBUM_LIST_LR_LO 0x08140544u
#define OSOS_ALBUM_LIST_LR_HI 0x081707fcu
/* Browser-level primitive: fetch album name by index into a UTF-16 buffer.
 * Signature: int (*)(void *browser_sub, uint32_t index, uint16_t *out, int flags)
 * `out[0]` is written with the unit count, `out[1..]` with UTF-16 chars. */
#define OSOS_BROWSER_ALBUM_NAME 0x08047a34

#define OSOS_SETTINGS_PROPERTY 0x081e11f4
#define OSOS_MENU_ITEM_SET_VISIBLE 0x08194ff0

#define OSOS_BROWSER_ALBUMS_OFFSET 0x00000eb0

/* Audio pipeline (src/features/resampler_lock.c).
 *
 * OSOS has a built-in 2-tap linear interpolator (Audio_SetResamplerRateRatio
 * at 0x081dd078) that stock wires in as an identity transform (source==output
 * on every track bind, step = 65536). The resampler_lock PoC engages it to
 * force every track to 44.1 kHz output via three surgical patches:
 *
 *   1) BL at 0x0818ce80 (inside 0x0818cdf0) -> cfw_resampler_shim: forces
 *      the output arg of Audio_SetResamplerRateRatio to 44100 so step is
 *      computed as source/44100 * 65536.
 *   2) BL at 0x0818ceac (inside 0x0818cdf0) -> NOP: skips 0x081dd0fc,
 *      the spurious second DMA-restart check that would fire on any
 *      source != output (click source).
 *   3) Codec class vtable slot at 0x089d5fbc -> cfw_codec_rate_shim: catches
 *      stock's own codec clock programming path (the only word reference to
 *      0x080a78e4 anywhere in the image) and forces the clock to 44.1 kHz,
 *      inheriting whatever soft-mute/drain code wraps the stock call.
 *
 * See docs/RESAMPLER.md for the full mechanism and on-device trace. */
#define OSOS_AUDIO_SET_RESAMPLER_RATIO  0x081dd078u  /* Audio_SetResamplerRateRatio */
/* 0x081dd0fc: the trailing DMA-restart check inside 0x0818cdf0.
 * Reads conv[+0xC/+0x10/+0x14/+0x18/+0x1c/+0x20] and tail-calls
 * `vt[+8](conv, restart)`. The standalone resampler profile NOPs
 * the caller BL to this; the BT-gated profile redirects the BL to
 * a shim that skips the call only while BT is streaming. */
#define OSOS_AUDIO_RESAMPLER_RESTART    0x081dd0fcu  /* 0x081dd0fc */
/* 0x080a78e4: the CS42L55 codec clock programmer. Reads *arg1 as
 * the sample rate (8000/11025/16000/22050/24000/32000/44100/48000) and
 * programs I2SCLKDIV (RAM 0x3ca00040 shadow + MMIO 0x22008cd0) and the
 * codec's sample-rate control register (bl 0x080a7a68(r0=5, r1=code)).
 * Writes the normalized rate back to *arg1. The only word reference
 * to this function in the image is its vtable slot at 0x089d5fbc
 * (codec class vtable[+0xC]). */
#define OSOS_AUDIO_CODEC_SET_RATE       0x080a78e4u  /* 0x080a78e4 */

/* Clicker tri-state (src/features/clicker.c). Settings TC preference chain
 * getter at 0x08167a54; chain lookup/write at 0x08268b64/0x08268c28.
 * Pref lives in bank 'DIrp' (0x70724944 LE) at key 0x608c as a 4-byte int,
 * decoded by 0x0816859c as a 2-bit bitmask (bit0 piezo, bit1 headphones). */
#define OSOS_CLICKER_PREF_BANK   0x70724944u  /* 'DIrp' */
#define OSOS_CLICKER_PREF_KEY    0x0000608cu
/* ShowSetting_Clicker handler (0x081e22f8): calls vtable[0x58] on
 * the Settings TC three times to notify the view that the row's
 * observable properties changed (image, label, state symbol). Stock
 * 0x081e300c unconditionally tail-calls into this on every toggle;
 * our PATCH_JUMP replacement must do the same so the row repaints. */
#define OSOS_CLICKER_SHOW        0x081e22f8u
/* Pref dispatcher (chain class vtable[0x68]). Signature:
 *   int 0x08166180(chain, bank, key, uint32_t *direction, uint32_t len)
 * For the Clicker key (0x608c), the branch sets chain[0x56] (state
 * symbol) from (char)*direction + 's' when *direction != 0x60BF (the
 * stock "increment" sentinel), otherwise cycles state mod 2. Then it
 * masks bits 0 and 1 of the cached pref based on the resulting state
 * (0=Both, 1=Off, 2=HP, 3=Speaker/Clicker). */
#define OSOS_PREF_DISPATCH       0x08166180u
/* State-symbol byte offset into the chain object the dispatcher reads
 * and writes. The whole 4-state resolution lives at this one byte. */
#define OSOS_CHAIN_STATE_SYM     0x56u

/* RTXC kernel entries: OSOS_TASK_SPAWN (push {r0-r11,lr}; sub sp, sp,
 * #0x13c) and OSOS_SCHEDULER_DELAY (Scheduler_YieldOrDelay), both the same
 * code as 2.0.4's. */
#define OSOS_TASK_SPAWN               0x080dee9cu
#define OSOS_SCHEDULER_DELAY          0x0804ba3cu

/* Task message loop. Each
 * task's context (OSOS_TASK_CONTEXT, per-task TLS) has its message port at
 * +0x1c and a per-type handler registry at +0x20; the loop (0x081212e8)
 * receives a 7-word message and calls every handler registered for
 * msg[0] as fn(msg, arg) (blx) until one returns non-zero.
 *   OSOS_MESSAGE_ADD_HANDLER(type, fn, arg): register in the CALLING task.
 *   OSOS_MESSAGE_POST(sender_port, target_port, msg, flags): async post;
 *     the envelope comes from the sender port's mutex-protected pool. */
#define OSOS_TASK_CONTEXT             0x080c09f4u
#define OSOS_TASK_CONTEXT_PORT        0x1c
#define OSOS_MESSAGE_ADD_HANDLER      0x081217a0u
#define OSOS_MESSAGE_POST             0x08121948u
/* S5L8702 timer E count: free-running 1 MHz up-counter (Timer_GetMicroseconds
 * 0x083619b4; OSOS's ms delays compare ms * 1000 against it). Real time. */
#define OSOS_USEC_TIMER               0x3c7000b4u
/* 0x0812a150(controller, std::string *name): posts the named event
 * "controller.<name>" to a screen controller (Event_PostCrossTask, so it
 * runs after the caller returns); the controller looks it up in its layout
 * events like a button event (stock: controller.GotoGeniusList ->
 * PushScreen). Called from 0x082101b4 with the media list controller. */
#define OSOS_CONTROLLER_POST_EVENT    0x0812a150u

/* Volume controller singleton (docs/PLAYBACK_CONTROL.md, Layer 3).
 * Volume_Get (0x081557d0) constructs it on first use; OSOS_VOLUME_INSTANCE
 * is the global it caches the pointer in, so a worker task can peek
 * without constructing. Vtable 0x0898f8a0, the slots as 2.0.4's; the object
 * grew (0x90 bytes, 2.0.4 0x8c), so callers use the vtable only:
 *   +0x54 SetVolume(v, notify) 0x08155d00  (UI task only: fires listeners;
 *                                           Volume_StepUp passes notify 1;
 *                                           2.0.5 also applies the EU cap 0xa8)
 *   +0x5c GetVolume            0x08155c3c  (ldr r0,[r0,#0x58])
 *   +0x64 MaxVolume            0x08155b0c  (0x100, 0xd8 or the user limit)
 * Volume_Get keeps it at +8 of its literal block (2.0.4: +0). */
#define OSOS_VOLUME_INSTANCE          0x089d2e40u
#define OSOS_VOLUME_GET_LEVEL         0x5c
#define OSOS_VOLUME_GET_MAX           0x64
#define OSOS_VOLUME_SET               0x54

/* System power mode byte (docs/POWER.md): 4 = running, 3 = code 5;
 * 1 / 2 (codes 7 / 8, sleep and power-off) switch the dock 3.3 V rail
 * (HCLDO) off about 100 ms after the byte changes. Written by the
 * power-mode handler 0x0815aa30 (literal 0x0815ac4c). */
#define OSOS_POWER_MODE               0x089d2f94u
/* Power_BoostAtLeast(n) (ARM, in IRAM0: run-time address = 0x22000000 + file offset 0x4c3c - 0x800; one
 * literal points here): 2.0.4's code byte for byte, on Power_RequestFlags 0x2200af7c, its branch to
 * Power_EvaluateLevel 0x220029ac (also 2.0.4's bytes). The additional formats' 36 MHz (src/formats/pace.h). */
#define OSOS_POWER_BOOST              0x2200443cu

/* Minutes from hold Play (light sleep) to deep sleep: PowerUI_EnterLightSleep
 * 0x0819b28c arms an RTC alarm (kernel signal 0x11) for this many minutes,
 * none if 0. Debug only. */
#define OSOS_DEEP_SLEEP_MINUTES       0x089d35d4u

/* Dock accessory ID: signed byte the accessory
 * task 0x080bed40 stores the pin-21 ID resistor class in (PMU ADC channel 1;
 * 100 = none, else 0..15). It opens UART0 for iAP only on a later event.
 * State struct literal at 0x080bed44, byte +1. */
#define OSOS_ACCESSORY_ID             0x089d3571u

/* Headphone jack: GPIO port 10 data (PDAT10, S5L8702), bit 6 set while a
 * plug is in. OSOS reads it as GPIO pin 0x56 (0x080c8e94, from its jack
 * task 0x08389a04); Rockbox's ipod6g headphones_inserted() reads the same. */
#define OSOS_HEADPHONE_GPIO           0x3cf00144u
#define OSOS_HEADPHONE_BIT            0x40u

/* The iPod's name: the iTunesDB master playlist title (2026-10-29 RE).
 * DiskMode_ExitIfBrowserReady 0x081aec04 reaches the media browser as
 * *(*(g_MediaBrowserHolder + 0x14) + 0x30); DiskMode_Exit 0x0805d6c8 finds the
 * database at browser + OSOS_BROWSER_DATABASE. Database_FindMasterPlaylist
 * walks the playlists for the master flag (0 unless the database's +4 tag is
 * 'tdat'). Playlist_GetTitleUtf16 0x08049624 reads the title with
 * ImportStringCache_Read(playlist + 0xcc, *(playlist + 0x124), out, &bytes,
 * max_bytes) but passes no real limit, so we call the cache directly. The UI
 * task rebuilds the database after Disk Mode: read it there only. */
#define OSOS_MEDIA_BROWSER_HOLDER     0x089d2ca0u
#define OSOS_BROWSER_DATABASE         0xf60
#define OSOS_DATABASE_MASTER_PLAYLIST 0x0805fbc8u
#define OSOS_IMPORT_STRING_CACHE_READ 0x080a94ecu

/* Localization. g_ResourceManager holds the
 * resource manager: +4 the main bank, +0x20 the header of its std::map of
 * language banks (node +0x10 locale std::string, +0x14 bank). Resource_GetString
 * looks a Str up through the UI resources chain: the current language's bank
 * first, then the main bank. */
#define OSOS_RESOURCE_MANAGER         0x089d87e0u
#define OSOS_RESOURCE_GET_STRING      0x08268d94u
/* The image `id` as the UI draws it, bitmap(resources, id), beside the string
 * getter; and the UI's selection, whose vtable +0x168 gives the row the
 * shown list rests on: as Settings > Main Menu draws its check marks. */
#define OSOS_RESOURCE_GET_BITMAP      0x08268d84u
#define OSOS_UI_SELECTION             0x0817dde4u

/* UART0 interrupt: IRQ 24 runs
 * UART_IrqStub, registered at boot by Irq_RegisterBootHandlers. Kernel veneers
 * (DRAM -> IRAM): Kernel_GetIrqController() and Kernel_SetIrqHandler(ctrl,
 * irq, fn), which also masks the line (VIC INTENCLEAR, IRAM 0x22004d40), so
 * Kernel_EnableIrq(ctrl, irq) must follow, as IrqObject_InstallAndEnable
 * does. src/bt/bt_uart.c installs its own handler while Bluetooth owns
 * the port and puts this one back. */
#define OSOS_UART_IRQ                 24u
#define OSOS_UART_IRQ_STUB            0x082a966cu
#define OSOS_KERNEL_GET_IRQ_CONTROLLER 0x0802d1b8u
#define OSOS_KERNEL_SET_IRQ_HANDLER   0x0802d1c8u
#define OSOS_KERNEL_ENABLE_IRQ        0x0802d1d8u

/* OSOS counting semaphore over a runtime-allocated kernel semaphore: handle word 0 -> object {count, kernel id}.
 * Semaphore_Init(&s) (Semaphore_AllocObject 0x0804b8b0: count 0, the kernel
 * semaphore from the kernel's free queue 2); Signal(&s, from_isr), from_isr 1
 * = the ISR veneer; WaitTimeout(object, ticks) returns 1 on timeout.
 * Not Mutex_Init 0x08069668: its 4-byte object holds a resource id from
 * queue 1, so a wait used the id as the count and the next heap word as the
 * kernel semaphore number, out of the kernel's table (2026-11-02). */
#define OSOS_SEMAPHORE_INIT           0x08083458u
#define OSOS_SEMAPHORE_SIGNAL         0x080cfefcu
#define OSOS_SEMAPHORE_WAIT_TIMEOUT   0x0804ba58u

/* Input_KeyEvent(key, down, from_isr): the funnel the front buttons, the
 * iAP Simple Remote listener (its own task, from_isr = 0) and Mikey all
 * call (docs/PLAYBACK_CONTROL.md, Layer 1). Queues an input message
 * for the UI task, which runs the bound Silver action, e.g. audio.next.up. */
#define OSOS_INPUT_KEY_EVENT          0x08192538u

/* The click wheel as its driver leaves it for the UI: the state (a "told"
 * byte at +0, the position at +0xc in the wheel's own steps, 96 a turn, and
 * at +0x10 the position the UI last read), the routine that notes the time
 * of a move, for the speed, and the one that tells the UI (it sets "told" and
 * queues the wheel message; the driver calls it only while "told" is 0). The
 * remote plugin turns the wheel through them (src/features/remote.c). The 2.0.4 three, found by their
 * instructions. */
#define OSOS_WHEEL_STATE              0x089d2b8cu
#define OSOS_WHEEL_STAMP              0x0807c964u
#define OSOS_WHEEL_NOTIFY             0x0807c9f4u

/* What the audio.* keys run (TSilverGlobalCntlr_HandleAction 0x081c3a1c),
 * called straight on the UI task so no key event is made: every key release
 * goes through PowerCtx_KeyPreHandler 0x0819b10c, which posts user activity
 * (event 0x16, PowerCtx_OnUserActivity 0x0819c450: backlight on). Mikey's
 * double / triple clicks skip that, so the inline remote leaves the screen
 * dark (2026-11-11).
 *   HandleAudioNext / HandleAudioPrevious (void): end a scrub, else
 *     Next / Previous(P, 3); nothing for video (media kind != 0).
 *   HandleAudioPlayPause(controller): audio and not stopped toggles
 *     (P vt+0xf0) without touching the controller; stopped or video opens
 *     Now Playing through it, so call it only for loaded audio.
 * OSOS_PLAYER_VT_MEDIA_KIND: P vt slot of the media kind (0 audio). */
#define OSOS_HANDLE_AUDIO_NEXT        0x081c5018u
#define OSOS_HANDLE_AUDIO_PREVIOUS    0x081c5860u
#define OSOS_HANDLE_AUDIO_PLAYPAUSE   0x081c5a18u
#define OSOS_PLAYER_VT_MEDIA_KIND     0x1c0

/* Audio sources. AudioSource_Create(owner, path,
 * &out) picks a source class by file extension (0x08087148) and returns 1
 * for an extension it doesn't know; sources open files through the buffered
 * file stream 0x081eb37c(memory[0x114], path, buffer 0x400, 1). */
#define OSOS_SOURCE_FACTORY           0x08200064u
#define OSOS_FILE_STREAM_INIT         0x081eb37cu
#define OSOS_CPP_NEW                  0x082a17e0u  /* operator new(size) */
#define OSOS_CPP_DELETE               0x082a1730u  /* operator delete(p) */

/* Status bar. The Power controller's property getter
 * 0x0819b7f0 answers ('BMap', 0x8c01/0x8c02) with the Hold padlock; the UI
 * resource service reaches it through the controller's +0x48 provider
 * sub-object, whose vtable +0x64 holds this thunk (sub r0, #0x48; b getter).
 * The lookup walks the provider chain: (service, type, id) -> object. */
#define OSOS_POWER_PROPERTY_THUNK     0x082a166cu
#define OSOS_UI_RESOURCE_LOOKUP       0x08268b64u

/* Now Playing for the companion (bt.c, ble profile, re-verified in the disassembly 2026-11-04). TPodMediaPlayer: Player_Get
 * 0x08172824 creates it on first use and caches it at OSOS_PLAYER_INSTANCE
 * (peek, never construct). Byte +0x93d is the play state (0 stopped,
 * 1 playing, 2 paused: the vt+0x18c getter is `ldrb r0,[r0,#0x93d]`, +0x190
 * tests == 1, +0x1a4 == 0); +0x5c the current queue index; +0xa4c the
 * recursive player mutex (Player_Lock/Unlock take its address).
 * Player_GetElapsedMs / Player_GetRemainingMs take the lock themselves and
 * return 0 without a playback engine (+0x54); remaining = item duration
 * (MediaItem_GetDuration, record + 0x5c, ms) - elapsed. Player_SeekTo
 * (player, ms) changes playback: UI task. */
#define OSOS_PLAYER_INSTANCE          0x089d2e10u
#define OSOS_PLAYER_STATE             0x93d
#define OSOS_PLAYER_INDEX             0x5c
#define OSOS_PLAYER_MUTEX             0xa4c
#define OSOS_PLAYER_LOCK              0x08258b34u
#define OSOS_PLAYER_UNLOCK            0x08258b38u
#define OSOS_PLAYER_ELAPSED_MS        0x0816f704u
#define OSOS_PLAYER_REMAINING_MS      0x0816fd58u
#define OSOS_PLAYER_SEEK              0x08172148u
/* Player_GetCurrentItem(player, item): copies the queue's current entry into
 * a MediaItem (24-byte value object: vtable 0x089ada34, +8 the song record;
 * the destructor does nothing), 0 without a valid queue. OSOS's own callers
 * (0x081713d8, 0x0817187c) first run MediaItem_Init(item, 0, 0). */
#define OSOS_PLAYER_CURRENT_ITEM      0x0816f790u
#define OSOS_MEDIA_ITEM_INIT          0x08266d20u
/* SongRecord_Read*Utf16(record, buf): buf[0] = UTF-16 units, buf[1..255]
 * the text (ImportStringCache_Read, max 510 bytes), as the album reader
 * OSOS_RECORD_ALBUM_NAME. MediaItem vtable +0x50 / +0x58 (title / artist
 * text) call these on the item's record after the validity check. */
#define OSOS_RECORD_TITLE_NAME        0x0804abd8u
#define OSOS_RECORD_ARTIST_NAME       0x0804a860u

/* Hardware services singleton: HwServices_Get 0x082502b4 creates it and
 * caches it at OSOS_HW_SERVICES_INSTANCE (peek, never construct). The battery
 * as iAP reports it (IapState_AppendPowerBattery 0x081f6200, on the iAP task): vt+0x44 on external power, +0x48 a flag
 * (iAP state 2), +0x4c level (Battery_GetLevel256: a fresh ADC read, 16
 * steps, 0x100 full), +0x50 its max (0x100), +0x54 charge status (1 or 2
 * charging, 3 charged), asked only on external power without the flag. */
#define OSOS_HW_SERVICES_INSTANCE     0x089d4fa0u
#define OSOS_HW_EXTERNAL_POWER        0x44
#define OSOS_HW_POWER_FLAG            0x48
#define OSOS_HW_BATTERY_LEVEL         0x4c
#define OSOS_HW_BATTERY_MAX           0x50
#define OSOS_HW_CHARGE_STATUS         0x54

/* Shuffle and repeat, in iAP's modes: shuffle 0 off, 1 songs, 2 albums;
 * repeat 0 off, 1 one, 2 all. iAP (GetiPodStateInfo 0x07/0x08 0x081f4b90 /
 * 0x081f4a98, the repeat setter 0x081f4ad0) calls them through the player's
 * second interface (player + 0x14; vtable +0x48/+0x44 shuffle get/set,
 * +0x40/+0x3c repeat get/set), each a `sub r0,r0,#0x14; b` thunk to these.
 * GetShuffle reads the play order's flags (list order + 0x18c, bit 0 on, bit 1
 * albums). SetShuffle(player, mode) rebuilds the play order, posts state
 * events and resets the audio source: UI task. Get/SetRepeat use preference
 * 0x605e (stored as mode + 0x605f); iAP sets it from its own task. */
#define OSOS_PLAYER_GET_SHUFFLE       0x0816e9d4u
#define OSOS_PLAYER_SET_SHUFFLE       0x0816ea74u
#define OSOS_PLAYER_GET_REPEAT        0x081703a0u
#define OSOS_PLAYER_SET_REPEAT        0x08170684u

/* LanguageProvider (vtable 0x0898ba50): the language bank's date-time
 * formats, by format ID (vt+0x84 0x0829085c maps each ID to a 16-byte slot).
 * Activate (vt+0x74, also re-run by the 24-hour setter 0x08122d24) reloads
 * the locale's formats, then with 24-hour on (property 0xa9, the byte at
 * +0x4c8) replaces format 0x11 (+0x477, "%-I:%M%p": status bar, menus) with
 * "%H:%M". Format 0x12 (+0x487, "%-I:%M"), which the NowPlaying_Idle clock
 * uses (playback model 0x081eda2c, property 0x7f1d), is never replaced. */
#define OSOS_LANGUAGE_ACTIVATE        0x08122df0u
#define OSOS_LANGUAGE_24_HOUR         0x4c8
#define OSOS_LANGUAGE_IDLE_TIME_FORMAT 0x487

/* SysInfoExtended's plist writer (DeviceInfo_BuildPlist 0x08145938 writes the
 * device-info plist of INQUIRY VPD 0xC2.. through it):
 * add_string(writer, key, C string, depth), which XML-escapes the value, and
 * close_dict(writer, depth). src/features/sysinfo.c. */
#define OSOS_PLIST_ADD_STRING         0x08118b50u
#define OSOS_PLIST_CLOSE_DICT         0x08118cf0u
/* Clock_GetDateTime(out): the iPod's local time, 12 bytes (src/core/plugin_log.h
 * struct cfw_date). */
#define OSOS_CLOCK_GET                0x08059408u
/* Its other calls, all (writer, key[, value], depth); and the C++ library's
 * new[] and delete[], which the plist's block comes from (src/formats/codecs.c). */
#define OSOS_PLIST_OPEN_DICT          0x08118a14u
#define OSOS_PLIST_ADD_BOOL           0x08118c78u
#define OSOS_PLIST_ADD_INTEGER        0x0811891cu
#define OSOS_BLOCK_NEW                0x082a1780u
#define OSOS_BLOCK_DELETE             0x082a1720u

/* SM1, the audio DSP, for the additional formats (src/formats/formats.c);
 * ported from 2.0.4 by code signature, the data addresses by the literals of
 * matched code. OSOS uses the driver's handle 0 (the byte at
 * OSOS_SM1_HANDLE_BYTE). SM1_ConfigureCodec 0x0809a898 is the only stock user of
 * the calls below. */
#define OSOS_SM1_CONTEXT              0x0802d080u  /* () -> the player's context: +0x58 codec id (0 = AAC) */
#define OSOS_SM1_HANDLE_BYTE          0x08a172b4u  /* driver record +0; +8 param block ptr */
#define OSOS_SM1_DMA_COMMAND          0x080d476cu  /* (h, channel, command) */
#define OSOS_SM1_FIFO_DRAIN           0x080d9ce4u  /* (h, buf, max, &n): reg +0x15c */
#define OSOS_SM1_IRQ_SETUP            0x080a30bcu  /* (h, v): +0x99c, pending handlers */
#define OSOS_SM1_SET_MEMMAP           0x080963dcu  /* (h, table): regs +0x938.. */
#define OSOS_SM1_LOAD_IMAGE           0x080b480cu  /* (h, image, table, &{addr, key, wide}) */
#define OSOS_SM1_REG_988              0x080cc780u  /* (h, v): +0x988 */
#define OSOS_AUDIO_RING_WRITE         0x0802d220u  /* (ring, -, pcm, pairs, -, ms, flags, track): the mixer's ring */

/* Waveform seek bar (src/features/waveform.c; see firmware/2.0.4/bindings.h). 2.0.5's ProgressBar_Draw is 2.0.4's
 * with a larger frame and an animation timer (bar +0x114, +0x140) after the images; the waveform replaces all of it,
 * the bar's source, rect and range fields are 2.0.4's. The graphics context calls, the view helpers are 2.0.4's instruction for instruction (calls aside). */
#define OSOS_PROGRESS_BAR_DRAW        0x08205530u
#define OSOS_GFX_CONTEXT_INIT         0x0825b008u
#define OSOS_VIEW_PREPARE_CONTEXT     0x082654e8u
#define OSOS_GFX_SURFACE_LOCK         0x080cbce0u
#define OSOS_GFX_SURFACE_UNLOCK       0x080c72e4u
#define OSOS_VIEW_LOCAL_BOUNDS        0x08298f04u
#define OSOS_GFX_DRAW_LINE            0x0825aab8u

/* Battery percent (src/features/battery.c). TPowerStatusView, the status bars' battery (view kind 'psts'), holds 31
 * pictures; its refresh works out which for all such views and calls SHOW(view, the level's 0..22, the one over it
 * 23..30) for each. Its draw is the plain view's. READ_ADC(out) reads the battery's voltage (0: read; mV = raw * 2000 /
 * 1023 + 2250); THRESHOLDS() gives the 15 readings OSOS makes its level of. */
#define OSOS_BATTERY_SHOW             0x08193b74u
#define OSOS_BATTERY_READ_ADC         0x082b33c0u
#define OSOS_BATTERY_THRESHOLDS       0x082b3030u
#define OSOS_VIEW_DRAW                0x0826576cu  /* (view) */
#define OSOS_VIEW_IS_VISIBLE          0x082990d8u  /* (view) */
#define OSOS_VIEW_INVALIDATE          0x08264cccu  /* (view): all of it, without a view's own part of that */

/* Format badge (src/features/badge.c). The track loader copies the audio source's description of the track it has
 * opened with LOADER_COPY(to, from, bytes). PLAYBACK_PROPERTY(model, type, property, out) answers Now Playing's views;
 * at a new track the model tells its views of each property, and calls ROUND_END. */
#define OSOS_LOADER_COPY              0x0802cf20u
#define OSOS_PLAYBACK_PROPERTY        0x081eda2cu
#define OSOS_PLAYBACK_ROUND_END       0x0817dde4u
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
#define OSOS_IMAGE_CONSTRUCT          0x08119d54u
#define OSOS_IMAGE_BYTES              0xc8
#define OSOS_BAR_FULL_IMAGE           0xe4   /* the fill's image (from its ID at +0xe0) */
#define OSOS_IMAGE_GET_BOUNDS         0x0828fd74u  /* (rect out, image): {0, 0, height, width} */
#define OSOS_IMAGE_DRAW               0x0828fbb0u  /* (image, ctx, source rect, rect in the view, alpha) */
/* What the image draw starts with: the image's pixels loaded (flag +8), into the context (+0xc4) it draws them from. */
#define OSOS_IMAGE_LOAD               0x0828fdc0u
#define OSOS_IMAGE_LOADED             0x8
#define OSOS_IMAGE_CONTEXT            0xc4
/* A pixmap's calls around a draw into it (pixmap, rect in its rows and columns): before, its watchers told; after,
 * told again and the rect added to what changed. */
#define OSOS_PIXMAP_BEGIN             0x0809f57cu
#define OSOS_PIXMAP_END               0x080a7a90u
#define OSOS_NP_POSITION_PROPERTY     0x7f0fu
/* The song record's iTunesDB id (u64): the iTunesDB import stores the mhit's dbid (+0x70) there (0x0808a7ac). */
#define OSOS_RECORD_DBID              0x110
/* The song record's media type (the mhit's, +0xd0): the waveform is music's only. */
#define OSOS_RECORD_MEDIA_TYPE        0xbc
/* What else the import keeps of a track in its record (src/features/badge.c): kilobits a second (u16),
 * the file's type (u16, OSOS's own code for the mhit's +0x90) and the file's name after
 * iPod_Control/Music, "F00\ABCD.mp3", at most 35 characters and a 0. */
#define OSOS_RECORD_KILOBITS          0x78
#define OSOS_RECORD_FILE_TYPE         0x80
#define OSOS_RECORD_FILE_NAME         0xc0
/* The bar's chapter marks: ProgressBar_DrawChapterMarks(bar, ctx, rect), vt+0x138 (the stock draw's last call). */
#define OSOS_BAR_DRAW_CHAPTERS_SLOT   0x138
/* The player's item at a play-queue index (Player_GetCurrentItem calls it with the current index, player +0x5c). */
#define OSOS_PLAYER_ITEM_AT_SLOT      0x170
/* The artwork library's queue processor; ArtworkLoadTask (0x082073c0) calls it each time its semaphore wakes it. */
/* The artwork library as ArtworkLoadTask gets it (library(manager(), 0)), the task's starter (once: flag +0x73) and its
 * wake (vt+0x28 of the vtable its constructor stores, called directly: signals the task's semaphore, +0x4c), what
 * an artwork request does. */
#define OSOS_ARTWORK_MANAGER          0x081afe58u
#define OSOS_ARTWORK_LIBRARY          0x081afaecu
#define OSOS_ARTWORK_START_TASK       0x082077acu
#define OSOS_ARTWORK_WAKE             0x08207f30u
#define OSOS_ARTWORK_PROCESS          0x08208284u
/* operator new: a block of OSOS's heap (never freed by us). Plugins load into
 * one each (src/core/plugins.c). */
#define OSOS_OPERATOR_NEW             0x082a17e0u
/* The plugins' store (src/core/plugins.c), a block of the firmware partition
 * read and written as OSOS does its `hash` component's: the disk service held
 * meanwhile (ServiceRequest_Acquire(0x33, 1) / _Release(0x33, 1000)), disk 0
 * (Disk_GetByIndex) made ready, the partition's first block from the system
 * MBR (Disk_FindFirmwarePartition(disk, &start, &length): 0 when found), and
 * a buffer the drive takes ({data, allocation}: alloc(&buffer, bytes),
 * free(&buffer)). The 2.0.4 functions, found by their instructions. */
#define OSOS_SERVICE_REQUEST_ACQUIRE  0x0803d124u
#define OSOS_SERVICE_REQUEST_RELEASE  0x0803d064u
#define OSOS_DISK_GET_BY_INDEX        0x081e7a7cu
#define OSOS_DISK_ENSURE_OPEN         0x08143548u
#define OSOS_DISK_FIND_FIRMWARE_PARTITION 0x080a91b0u
#define OSOS_IO_BUFFER_ALLOC          0x0819dbb0u
#define OSOS_IO_BUFFER_FREE           0x0819dbf0u
/* OSOS's own restart, as it ends a firmware update over USB (the eject after
 * a flash): four calls in this order, none with a result: flush(), sync(0),
 * wait(10), reset(), which does not return. The names are their places in
 * that sequence; the second leads into the display driver. The Plugins
 * menu's Restart (src/core/plugins.c). The 2.0.4 calls, found by their
 * instructions. */
#define OSOS_RESTART_FLUSH            0x0803d0ccu
#define OSOS_RESTART_SYNC             0x08361c24u
#define OSOS_RESTART_WAIT             0x0802cf18u
#define OSOS_RESTART_RESET            0x0835e934u
/* Preferences_Save(ctl): writes the Preferences file if the record is dirty;
 * ctl is the record's controller, 4 bytes before the record. OSOS calls it
 * as it goes to sleep or into disk mode, not on the restart above, so the
 * Plugins menu's Restart calls it first. */
#define OSOS_PREFERENCES_SAVE         0x08063760u
