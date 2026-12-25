/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

#define OSOS_RESOURCE_BANK_INIT_OVERRIDES 0x08111d0c
#define OSOS_STRING_INIT 0x083cdc84
#define OSOS_STRING_DESTROY 0x083cdc2c
#define OSOS_RESOURCE_NAME_SLOT 0x083d0884
#define OSOS_RESOURCE_NAME_MAP 0x08ad7c6c
#define OSOS_RESOURCE_SET 0x08111c2c
/* MediaItem class vtable at 0x089a5b30, slot 21 (byte offset 0x54): the
 * album-text getter. Disassembly at 0x082989ec: validity check then
 * 0x0804a7f4(record, &buf) + 0x0826b6d0(out, buf, units). Single
 * album_text implementation for every media item class (Song/Audiobook/
 * Podcast); vtable scan confirmed no override anywhere else. */
#define OSOS_MEDIA_ITEM_ALBUM_TEXT 0x082989ec
#define OSOS_MEDIA_ITEM_ALBUM_TEXT_SLOT 0x089a5b84
#define OSOS_RECORD_ALBUM_NAME 0x0804a7f4
#define OSOS_RESOURCE_NEXT 0x08111e0c
#define OSOS_RESOURCE_BANK 0x08194ed8
#define OSOS_RESOURCE_GET 0x08111b80
#define OSOS_MENU_ITEM_CHANGED 0x08267464
#define OSOS_MENU_ITEMS_REGISTER_TYPE 0x0819452c
#define OSOS_SETTINGS_ACTION 0x0821c690
#define OSOS_MEDIA_ITEM_VALID 0x08298ef4
#define OSOS_FILE_OPEN 0x0804f75c
#define OSOS_FILE_READ 0x0804f810
#define OSOS_FILE_CLOSE 0x0804f6bc
/* Files by path on the data volume (a C string from the volume's root, '/' between its parts; the last argument is the
 * volume, 0): delete a file (0, or 7 when there was none), rename one (the old path, then the new name alone: it stays
 * in its folder; fails when a file of that name exists), whether a path exists (1), and a folder made with its parents
 * (0, or 0xd when it was there). Task context: they wait for the volume. */
#define OSOS_FS_DELETE_FILE 0x08079e50u
#define OSOS_FS_RENAME      0x080e9c44u
#define OSOS_FS_EXISTS      0x080e9bd0u
#define OSOS_FS_MAKE_DIRS   0x080907a0u
/* FS_Write(handle, buf, size, flags, &written): 0 on success; flags bit 0
 * flushes (Preferences_Save 0x080636cc: FS_Open(&path, 'data', 2, &h),
 * FS_Write(h, buf, size, 1, &n), FS_Close(h)). */
#define OSOS_FILE_WRITE 0x0804ff40
/* FS_GetSize: handle in r0, pointer to 64-bit size out in r1 (fills [r1]=lo
 * [r1+4]=hi). Verified in the disassembly against the 1.1.2 offset
 * pattern (FS_Open - 0x80). */
#define OSOS_FILE_GETSIZE 0x0804f6dc
#define OSOS_PREFERENCES_LOAD 0x0809c5e8
/* The Preferences record: OSOS_PREFERENCES_LOAD
 * gets it in r0; offsets from its start = file offsets. Version 0x3e at +0
 * (a loaded or default record). CFW_BYTE is alignment padding no 2.0.4 code
 * touches (ctl+0xb8b); OSOS saves the record at sleep and disk-mode entry
 * while the DIRTY byte (ctl+0xb90, right after the record) is set. */
#define OSOS_PREFS_VERSION 0x3e
#define OSOS_PREFS_CFW_BYTE 0xb87
#define OSOS_PREFS_DIRTY 0xb8c
#define OSOS_LOAD_OFFSET 0x0000b6d8

#define OSOS_NATIVE_STRING_ASSIGN_UTF16 0x0826b6d0

/* Shared CFW metadata retained during stock track import. */
#define OSOS_IMPORT_ALLOC 0x08052304
#define OSOS_IMPORT_FREE 0x08052198

#define OSOS_BROWSER_ALBUM_GROUP 0x080bf474
#define OSOS_MODEL_ALBUM_TITLE 0x08131fc4
/* Return-address band of list-row title reads; CoverFlow calls the same
 * model from outside it (on-device probe). */
#define OSOS_ALBUM_LIST_LR_LO 0x08140000u
#define OSOS_ALBUM_LIST_LR_HI 0x08170000u
/* Browser-level primitive: fetch album name by index into a UTF-16 buffer.
 * Signature: int (*)(void *browser_sub, uint32_t index, uint16_t *out, int flags)
 * `out[0]` is written with the unit count, `out[1..]` with UTF-16 chars. */
#define OSOS_BROWSER_ALBUM_NAME 0x08047a14

#define OSOS_SETTINGS_PROPERTY 0x081e03ec
#define OSOS_MENU_ITEM_SET_VISIBLE 0x0819472c

#define OSOS_BROWSER_ALBUMS_OFFSET 0x00000eb0

/* Audio pipeline (src/features/resampler_lock.c).
 *
 * OSOS has a built-in 2-tap linear interpolator (Audio_SetResamplerRateRatio
 * at 0x081dc270) that stock wires in as an identity transform (source==output
 * on every track bind, step = 65536). The resampler_lock PoC engages it to
 * force every track to 44.1 kHz output via three surgical patches:
 *
 *   1) BL at 0x0818c5c0 (inside 0x0818c530) -> cfw_resampler_shim: forces
 *      the output arg of Audio_SetResamplerRateRatio to 44100 so step is
 *      computed as source/44100 * 65536.
 *   2) BL at 0x0818c5ec (inside 0x0818c530) -> NOP: skips 0x081dc2f4,
 *      the spurious second DMA-restart check that would fire on any
 *      source != output (click source).
 *   3) Codec class vtable slot at 0x089cd964 -> cfw_codec_rate_shim: catches
 *      stock's own codec clock programming path (the only word reference to
 *      0x080a7838 anywhere in the image) and forces the clock to 44.1 kHz,
 *      inheriting whatever soft-mute/drain code wraps the stock call.
 *
 * See docs/RESAMPLER.md for the full mechanism and on-device trace. */
#define OSOS_AUDIO_SET_RESAMPLER_RATIO  0x081dc270u  /* Audio_SetResamplerRateRatio */
/* 0x081dc2f4: the trailing DMA-restart check inside 0x0818c530.
 * Reads conv[+0xC/+0x10/+0x14/+0x18/+0x1c/+0x20] and tail-calls
 * `vt[+8](conv, restart)`. The standalone resampler profile NOPs
 * the caller BL to this; the BT-gated profile redirects the BL to
 * a shim that skips the call only while BT is streaming. */
#define OSOS_AUDIO_RESAMPLER_RESTART    0x081dc2f4u  /* 0x081dc2f4 */
/* 0x080a7838: the CS42L55 codec clock programmer. Reads *arg1 as
 * the sample rate (8000/11025/16000/22050/24000/32000/44100/48000) and
 * programs I2SCLKDIV (RAM 0x3ca00040 shadow + MMIO 0x22008cd0) and the
 * codec's sample-rate control register (bl 0x080a79bc(r0=5, r1=code)).
 * Writes the normalized rate back to *arg1. The only word reference
 * to this function in the image is its vtable slot at 0x089cd964
 * (codec class vtable[+0xC]). */
#define OSOS_AUDIO_CODEC_SET_RATE       0x080a7838u  /* 0x080a7838 */

/* Clicker tri-state (src/features/clicker.c). Settings TC preference chain
 * getter at 0x0816724c; chain lookup/write at 0x08267294/0x08267358.
 * Pref lives in bank 'DIrp' (0x70724944 LE) at key 0x608c as a 4-byte int,
 * decoded by 0x08167d94 as a 2-bit bitmask (bit0 piezo, bit1 headphones). */
#define OSOS_CLICKER_PREF_BANK   0x70724944u  /* 'DIrp' */
#define OSOS_CLICKER_PREF_KEY    0x0000608cu
/* ShowSetting_Clicker handler (0x081e14d0): calls vtable[0x58] on
 * the Settings TC three times to notify the view that the row's
 * observable properties changed (image, label, state symbol). Stock
 * 0x081e21e4 unconditionally tail-calls into this on every toggle;
 * our PATCH_JUMP replacement must do the same so the row repaints. */
#define OSOS_CLICKER_SHOW        0x081e14d0u
/* Pref dispatcher (chain class vtable[0x68]). Signature:
 *   int 0x081659bc(chain, bank, key, uint32_t *direction, uint32_t len)
 * For the Clicker key (0x608c), the branch sets chain[0x56] (state
 * symbol) from (char)*direction + 's' when *direction != 0x60BF (the
 * stock "increment" sentinel), otherwise cycles state mod 2. Then it
 * masks bits 0 and 1 of the cached pref based on the resulting state
 * (0=Both, 1=Off, 2=HP, 3=Speaker/Clicker). */
#define OSOS_PREF_DISPATCH       0x081659bcu
/* State-symbol byte offset into the chain object the dispatcher reads
 * and writes. The whole 4-state resolution lives at this one byte. */
#define OSOS_CHAIN_STATE_SYM     0x56u

/* --- BT-profile symbols; replace with real 2.0.4 addresses before `bt`. - */
/* RTXC kernel entries. Addresses found by scanning the 2.0.4 OSOS body for
 * the prologue-word signatures that bindings-1.1.2.h / bindings-2.0.5.h
 * confirm:
 *   OSOS_TASK_SPAWN at the only runtime address whose first two words are
 *     e92d4fff / e24ddf4f (push {r0-r11,lr}; sub sp, sp, #0x13c).
 *   OSOS_SCHEDULER_DELAY (= Scheduler_YieldOrDelay) at the hit whose
 *     ticks==0 dispatcher body matches the 2.0.5 pattern (28 raw sig hits
 *     for the e3500000 / 11a01000 pair; 0x0804ba10 is in the same band as
 *     2.0.5's 0x0804ba3c and its tail is the correct `bne/beq` dispatch).
 */
#define OSOS_TASK_SPAWN               0x080dede4u
#define OSOS_SCHEDULER_DELAY          0x0804ba10u

/* Task message loop. Each
 * task's context (OSOS_TASK_CONTEXT, per-task TLS) has its message port at
 * +0x1c and a per-type handler registry at +0x20; the loop (0x081210f4)
 * receives a 7-word message and calls every handler registered for
 * msg[0] as fn(msg, arg) (blx) until one returns non-zero.
 *   OSOS_MESSAGE_ADD_HANDLER(type, fn, arg): register in the CALLING task.
 *   OSOS_MESSAGE_POST(sender_port, target_port, msg, flags): async post;
 *     the envelope comes from the sender port's mutex-protected pool. */
#define OSOS_TASK_CONTEXT             0x080c0950u
#define OSOS_TASK_CONTEXT_PORT        0x1c
#define OSOS_MESSAGE_ADD_HANDLER      0x081215a8u
#define OSOS_MESSAGE_POST             0x08121750u
/* S5L8702 timer E count: free-running 1 MHz up-counter (Timer_GetMicroseconds
 * 0x083600a8; OSOS's ms delays compare ms * 1000 against it). Real time. */
#define OSOS_USEC_TIMER               0x3c7000b4u
/* 0x08129c20(controller, std::string *name): posts the named event
 * "controller.<name>" to a screen controller (Event_PostCrossTask, so it
 * runs after the caller returns); the controller looks it up in its layout
 * events like a button event (stock: controller.GotoGeniusList ->
 * PushScreen). Called from 0x0820ed90 with the media list controller. */
#define OSOS_CONTROLLER_POST_EVENT    0x08129c20u

/* Volume controller singleton (docs/PLAYBACK_CONTROL.md, Layer 3).
 * Volume_Get (0x08155270) constructs it on first use; OSOS_VOLUME_INSTANCE
 * is the global it caches the pointer in, so a worker task can peek
 * without constructing. Vtable 0x08987c2c (verified 2026-10-22):
 *   +0x54 SetVolume(v, notify) 0x08155568  (UI task only: fires listeners;
 *                                           Volume_StepUp passes notify 1)
 *   +0x5c GetVolume            0x081554a4  (ldr r0,[r0,#0x54])
 *   +0x64 MaxVolume            0x0815540c  (0x100, 0xd8 or the user limit) */
#define OSOS_VOLUME_INSTANCE          0x089ca7f0u
#define OSOS_VOLUME_GET_LEVEL         0x5c
#define OSOS_VOLUME_GET_MAX           0x64
#define OSOS_VOLUME_SET               0x54

/* System power mode byte (docs/POWER.md): 4 = running, 3 = code 5;
 * 1 / 2 (codes 7 / 8, sleep and power-off) switch the dock 3.3 V rail
 * (HCLDO) off about 100 ms after the byte changes. Written by the
 * power-mode handler 0x0815a26c (literal 0x0815a488). */
#define OSOS_POWER_MODE               0x089ca948u
/* Power_BoostAtLeast(n) (ARM, in IRAM0: run-time address = 0x22000000 + file offset 0x4c1c - 0x800; one
 * literal points here): Power_RequestFlags (0x2200aebc) word 3 = max(it, n), then the
 * level is evaluated again; a non-zero word 3 holds OSOS's power level at 0 (full speed), and the profile thread
 * takes 50 from it every 100 ms. The additional formats' 36 MHz (src/formats/pace.h). */
#define OSOS_POWER_BOOST              0x2200441cu

/* Minutes from hold Play (light sleep) to deep sleep: PowerUI_EnterLightSleep
 * 0x0819a9c8 arms an RTC alarm (kernel signal 0x11) for this many minutes,
 * none if 0. Debug only. */
#define OSOS_DEEP_SLEEP_MINUTES       0x089caf88u

/* Dock accessory ID: signed byte the accessory
 * task 0x080bec9c stores the pin-21 ID resistor class in (PMU ADC channel 1;
 * 100 = none, else 0..15). It opens UART0 for iAP only on a later event.
 * State struct literal at 0x080beca0, byte +1. */
#define OSOS_ACCESSORY_ID             0x089caf25u

/* Headphone jack: GPIO port 10 data (PDAT10, S5L8702), bit 6 set while a
 * plug is in. OSOS reads it as GPIO pin 0x56 (0x080c8df0, from its jack
 * task 0x083880f8); Rockbox's ipod6g headphones_inserted() reads the same. */
#define OSOS_HEADPHONE_GPIO           0x3cf00144u
#define OSOS_HEADPHONE_BIT            0x40u

/* The iPod's name: the iTunesDB master playlist title (2026-10-29 RE).
 * DiskMode_ExitIfBrowserReady 0x081ae280 reaches the media browser as
 * *(*(g_MediaBrowserHolder + 0x14) + 0x30); DiskMode_Exit 0x0805d62c finds the
 * database at browser + OSOS_BROWSER_DATABASE. Database_FindMasterPlaylist
 * walks the playlists for the master flag (0 unless the database's +4 tag is
 * 'tdat'). Playlist_GetTitleUtf16 0x08049604 reads the title with
 * ImportStringCache_Read(playlist + 0xcc, *(playlist + 0x124), out, &bytes,
 * max_bytes) but passes no real limit, so we call the cache directly. The UI
 * task rebuilds the database after Disk Mode: read it there only. */
#define OSOS_MEDIA_BROWSER_HOLDER     0x089ca660u
#define OSOS_BROWSER_DATABASE         0xf60
#define OSOS_DATABASE_MASTER_PLAYLIST 0x0805fb24u
#define OSOS_IMPORT_STRING_CACHE_READ 0x080a9440u

/* Localization. g_ResourceManager holds the
 * resource manager: +4 the main bank, +0x20 the header of its std::map of
 * language banks (node +0x10 locale std::string, +0x14 bank). Resource_GetString
 * looks a Str up through the UI resources chain: the current language's bank
 * first, then the main bank. */
#define OSOS_RESOURCE_MANAGER         0x089d0188u
#define OSOS_RESOURCE_GET_STRING      0x082674c4u
/* The image `id` as the UI draws it, bitmap(resources, id), beside the string
 * getter; and the UI's selection, whose vtable +0x168 gives the row the
 * shown list rests on: as Settings > Main Menu draws its check marks. */
#define OSOS_RESOURCE_GET_BITMAP      0x082674b4u
#define OSOS_UI_SELECTION             0x0817d524u

/* UART0 interrupt: IRQ 24 runs
 * UART_IrqStub, registered at boot by Irq_RegisterBootHandlers. Kernel veneers
 * (DRAM -> IRAM): Kernel_GetIrqController() and Kernel_SetIrqHandler(ctrl,
 * irq, fn), which also masks the line (VIC INTENCLEAR, IRAM 0x22004d20), so
 * Kernel_EnableIrq(ctrl, irq) must follow, as IrqObject_InstallAndEnable
 * does. src/bt/bt_uart.c installs its own handler while Bluetooth owns
 * the port and puts this one back. */
#define OSOS_UART_IRQ                 24u
#define OSOS_UART_IRQ_STUB            0x082a7d6cu
#define OSOS_KERNEL_GET_IRQ_CONTROLLER 0x0802d1b8u
#define OSOS_KERNEL_SET_IRQ_HANDLER   0x0802d1c8u
#define OSOS_KERNEL_ENABLE_IRQ        0x0802d1d8u

/* OSOS counting semaphore over a runtime-allocated kernel semaphore: handle word 0 -> object {count, kernel id}.
 * Semaphore_Init(&s) (Semaphore_AllocObject 0x0804b884: count 0, the kernel
 * semaphore from the kernel's free queue 2); Signal(&s, from_isr), from_isr 1
 * = the ISR veneer; WaitTimeout(object, ticks) returns 1 on timeout.
 * Not Mutex_Init 0x080695cc: its 4-byte object holds a resource id from
 * queue 1, so a wait used the id as the count and the next heap word as the
 * kernel semaphore number, out of the kernel's table (2026-11-02). */
#define OSOS_SEMAPHORE_INIT           0x080833bcu
#define OSOS_SEMAPHORE_SIGNAL         0x080cfe50u
#define OSOS_SEMAPHORE_WAIT_TIMEOUT   0x0804ba2cu

/* Input_KeyEvent(key, down, from_isr): the funnel the front buttons, the
 * iAP Simple Remote listener (its own task, from_isr = 0) and Mikey all
 * call (docs/PLAYBACK_CONTROL.md, Layer 1). Queues an input message
 * for the UI task, which runs the bound Silver action, e.g. audio.next.up. */
#define OSOS_INPUT_KEY_EVENT          0x08191c74u

/* The click wheel as its driver leaves it for the UI: the state (a "told"
 * byte at +0, the position at +0xc in the wheel's own steps, 96 a turn, and
 * at +0x10 the position the UI last read), the routine that notes the time
 * of a move, for the speed, and the one that tells the UI (it sets "told" and
 * queues the wheel message; the driver calls it only while "told" is 0). The
 * remote plugin turns the wheel through them (src/features/remote.c). */
#define OSOS_WHEEL_STATE              0x089ca550u
#define OSOS_WHEEL_STAMP              0x0807c8c8u
#define OSOS_WHEEL_NOTIFY             0x0807c958u

/* What the audio.* keys run (TSilverGlobalCntlr_HandleAction 0x081c3098),
 * called straight on the UI task so no key event is made: every key release
 * goes through PowerCtx_KeyPreHandler 0x0819a848, which posts user activity
 * (event 0x16, PowerCtx_OnUserActivity 0x0819bb8c: backlight on). Mikey's
 * double / triple clicks skip that, so the inline remote leaves the screen
 * dark (2026-11-11).
 *   HandleAudioNext / HandleAudioPrevious (void): end a scrub, else
 *     Next / Previous(P, 3); nothing for video (media kind != 0).
 *   HandleAudioPlayPause(controller): audio and not stopped toggles
 *     (P vt+0xf0) without touching the controller; stopped or video opens
 *     Now Playing through it, so call it only for loaded audio.
 * OSOS_PLAYER_VT_MEDIA_KIND: P vt slot of the media kind (0 audio). */
#define OSOS_HANDLE_AUDIO_NEXT        0x081c4694u
#define OSOS_HANDLE_AUDIO_PREVIOUS    0x081c4e0cu
#define OSOS_HANDLE_AUDIO_PLAYPAUSE   0x081c4fc4u
#define OSOS_PLAYER_VT_MEDIA_KIND     0x1c0

/* Audio sources. AudioSource_Create(owner, path,
 * &out) picks a source class by file extension (0x080870ac) and returns 1
 * for an extension it doesn't know; sources open files through the buffered
 * file stream 0x081ea554(memory[0x114], path, buffer 0x400, 1). */
#define OSOS_SOURCE_FACTORY           0x081ff070u
#define OSOS_FILE_STREAM_INIT         0x081ea554u
#define OSOS_CPP_NEW                  0x0829fefcu  /* operator new(size) */
#define OSOS_CPP_DELETE               0x0829fe4cu  /* operator delete(p) */

/* Status bar. The Power controller's property getter
 * 0x0819af2c answers ('BMap', 0x8c01/0x8c02) with the Hold padlock; the UI
 * resource service reaches it through the controller's +0x48 provider
 * sub-object, whose vtable +0x64 holds this thunk (sub r0, #0x48; b getter).
 * The lookup walks the provider chain: (service, type, id) -> object. */
#define OSOS_POWER_PROPERTY_THUNK     0x0829fd88u
#define OSOS_UI_RESOURCE_LOOKUP       0x08267294u

/* Now Playing for the companion (bt.c, ble profile, re-verified in the disassembly 2026-11-04). TPodMediaPlayer: Player_Get
 * 0x08171fdc creates it on first use and caches it at OSOS_PLAYER_INSTANCE
 * (peek, never construct). Byte +0x93d is the play state (0 stopped,
 * 1 playing, 2 paused: the vt+0x18c getter is `ldrb r0,[r0,#0x93d]`, +0x190
 * tests == 1, +0x1a4 == 0); +0x5c the current queue index; +0xa4c the
 * recursive player mutex (Player_Lock/Unlock take its address).
 * Player_GetElapsedMs / Player_GetRemainingMs take the lock themselves and
 * return 0 without a playback engine (+0x54); remaining = item duration
 * (MediaItem_GetDuration, record + 0x5c, ms) - elapsed. Player_SeekTo
 * (player, ms) changes playback: UI task. */
#define OSOS_PLAYER_INSTANCE          0x089ca7ccu
#define OSOS_PLAYER_STATE             0x93d
#define OSOS_PLAYER_INDEX             0x5c
#define OSOS_PLAYER_MUTEX             0xa4c
#define OSOS_PLAYER_LOCK              0x082572d0u
#define OSOS_PLAYER_UNLOCK            0x082572d4u
#define OSOS_PLAYER_ELAPSED_MS        0x0816ef08u
#define OSOS_PLAYER_REMAINING_MS      0x0816f55cu
#define OSOS_PLAYER_SEEK              0x08171900u
/* Player_GetCurrentItem(player, item): copies the queue's current entry into
 * a MediaItem (24-byte value object: vtable 0x089a5b30, +8 the song record;
 * the destructor does nothing), 0 without a valid queue. OSOS's own callers
 * (0x08170bdc, 0x08171080) first run MediaItem_Init(item, 0, 0). */
#define OSOS_PLAYER_CURRENT_ITEM      0x0816ef94u
#define OSOS_MEDIA_ITEM_INIT          0x082654bcu
/* SongRecord_Read*Utf16(record, buf): buf[0] = UTF-16 units, buf[1..255]
 * the text (ImportStringCache_Read, max 510 bytes), as the album reader
 * OSOS_RECORD_ALBUM_NAME. MediaItem vtable +0x50 / +0x58 (title / artist
 * text) call these on the item's record after the validity check. */
#define OSOS_RECORD_TITLE_NAME        0x0804abb8u
#define OSOS_RECORD_ARTIST_NAME       0x0804a840u

/* Hardware services singleton: HwServices_Get 0x0824ea50 creates it and
 * caches it at OSOS_HW_SERVICES_INSTANCE (peek, never construct). The battery
 * as iAP reports it (IapState_AppendPowerBattery 0x081f5224, on the iAP task): vt+0x44 on external power, +0x48 a flag
 * (iAP state 2), +0x4c level (Battery_GetLevel256: a fresh ADC read, 16
 * steps, 0x100 full), +0x50 its max (0x100), +0x54 charge status (1 or 2
 * charging, 3 charged), asked only on external power without the flag. */
#define OSOS_HW_SERVICES_INSTANCE     0x089cc948u
#define OSOS_HW_EXTERNAL_POWER        0x44
#define OSOS_HW_POWER_FLAG            0x48
#define OSOS_HW_BATTERY_LEVEL         0x4c
#define OSOS_HW_BATTERY_MAX           0x50
#define OSOS_HW_CHARGE_STATUS         0x54

/* Shuffle and repeat, in iAP's modes: shuffle 0 off, 1 songs, 2 albums;
 * repeat 0 off, 1 one, 2 all. iAP (GetiPodStateInfo 0x07/0x08 0x081f3bb4 /
 * 0x081f3abc, the repeat setter 0x081f3af4) calls them through the player's
 * second interface (player + 0x14; vtable +0x48/+0x44 shuffle get/set,
 * +0x40/+0x3c repeat get/set), each a `sub r0,r0,#0x14; b` thunk to these.
 * GetShuffle reads the play order's flags (list order + 0x18c, bit 0 on, bit 1
 * albums). SetShuffle(player, mode) rebuilds the play order, posts state
 * events and resets the audio source: UI task. Get/SetRepeat use preference
 * 0x605e (stored as mode + 0x605f); iAP sets it from its own task. */
#define OSOS_PLAYER_GET_SHUFFLE       0x0816e1ccu
#define OSOS_PLAYER_SET_SHUFFLE       0x0816e26cu
#define OSOS_PLAYER_GET_REPEAT        0x0816fba4u
#define OSOS_PLAYER_SET_REPEAT        0x0816fe88u

/* LanguageProvider (vtable 0x08983de8): the language bank's date-time
 * formats, by format ID (vt+0x84 0x0828ef78 maps each ID to a 16-byte slot).
 * Activate (vt+0x74, also re-run by the 24-hour setter 0x08122b2c) reloads
 * the locale's formats, then with 24-hour on (property 0xa9, the byte at
 * +0x4c8) replaces format 0x11 (+0x477, "%-I:%M%p": status bar, menus) with
 * "%H:%M". Format 0x12 (+0x487, "%-I:%M"), which the NowPlaying_Idle clock
 * uses (playback model 0x081ecb84, property 0x7f1d), is never replaced. */
#define OSOS_LANGUAGE_ACTIVATE        0x08122bf8u
#define OSOS_LANGUAGE_24_HOUR         0x4c8
#define OSOS_LANGUAGE_IDLE_TIME_FORMAT 0x487

/* SysInfoExtended's plist writer (DeviceInfo_BuildPlist 0x081453d8 writes the
 * device-info plist of INQUIRY VPD 0xC2.. through it):
 * add_string(writer, key, C string, depth), which XML-escapes the value, and
 * close_dict(writer, depth). src/features/sysinfo.c. */
#define OSOS_PLIST_ADD_STRING         0x0811895cu
#define OSOS_PLIST_CLOSE_DICT         0x08118afcu
/* Clock_GetDateTime(out): the iPod's local time, 12 bytes (src/core/plugin_log.h
 * struct cfw_date). */
#define OSOS_CLOCK_GET                0x080593ccu
/* Its other calls, all (writer, key[, value], depth); and the C++ library's
 * new[] and delete[], which the plist's block comes from (src/formats/codecs.c). */
#define OSOS_PLIST_OPEN_DICT          0x08118820u
#define OSOS_PLIST_ADD_BOOL           0x08118a84u
#define OSOS_PLIST_ADD_INTEGER        0x08118728u
#define OSOS_BLOCK_NEW                0x0829fe9cu
#define OSOS_BLOCK_DELETE             0x0829fe3cu

/* SM1, the audio DSP, for the additional formats (src/formats/formats.c).
 * OSOS uses the driver's handle 0 (the byte at OSOS_SM1_HANDLE_BYTE).
 * SM1_ConfigureCodec 0x0809a7e4 is the only stock user of the calls below. */
#define OSOS_SM1_CONTEXT              0x0802d080u  /* () -> the player's context: +0x58 codec id (0 = AAC) */
#define OSOS_SM1_HANDLE_BYTE          0x08a0ec5cu  /* driver record +0; +8 param block ptr */
#define OSOS_SM1_DMA_COMMAND          0x080d46c0u  /* (h, channel, command) */
#define OSOS_SM1_FIFO_DRAIN           0x080d9c38u  /* (h, buf, max, &n): reg +0x15c */
#define OSOS_SM1_IRQ_SETUP            0x080a3010u  /* (h, v): +0x99c, pending handlers */
#define OSOS_SM1_SET_MEMMAP           0x08096328u  /* (h, table): regs +0x938.. */
#define OSOS_SM1_LOAD_IMAGE           0x080b4768u  /* (h, image, table, &{addr, key, wide}) */
#define OSOS_SM1_REG_988              0x080cc6dcu  /* (h, v): +0x988 */
#define OSOS_AUDIO_RING_WRITE         0x0802d220u  /* (ring, -, pcm, pairs, -, ms, flags, track): the mixer's ring */

/* Waveform seek bar (src/features/waveform.c). ProgressBar_Draw(bar, arg, dirty rect) draws Now Playing's position
 * bar (and the volume, brightness and disk-mode bars: one class, vtable 0x08992750). The bar: +0x40 the source's type
 * ('Cntl'), +0x44 its property (Now Playing's position: 0x7f0f in the playback model 0x7f00), +0x80 its rect {top,
 * left, bottom, right} in its parent, +0xac / +0xb0 the range, vt+0x114 the value, +0xf8 the style (3 the bar, 4 the
 * scrubber with its knob). Drawing: a graphics context on the stack (init, then the view sets its origin and clip;
 * +0x10 the transfer mode, +0x11 the pen colour {r, g, b, a}, +0x1c the surface, locked through surface + 4 around the
 * drawing), the view's rect at 0,0 and a line in view coordinates, ends included (a straight one is a rect fill). */
#define OSOS_PROGRESS_BAR_DRAW        0x082043b4u
#define OSOS_GFX_CONTEXT_INIT         0x082597a4u  /* (ctx) */
#define OSOS_VIEW_PREPARE_CONTEXT     0x08263c84u  /* (view, ctx) */
#define OSOS_GFX_SURFACE_LOCK         0x080cbc3cu  /* (surface + 4) */
#define OSOS_GFX_SURFACE_UNLOCK       0x080c7240u  /* (surface + 4) */
#define OSOS_VIEW_LOCAL_BOUNDS        0x0829761cu  /* (view, rect out) */
#define OSOS_GFX_DRAW_LINE            0x08259254u  /* (ctx, x0, y0, x1, y1) */

/* Battery percent (src/features/battery.c). TPowerStatusView, the status bars' battery (view kind 'psts'), holds 31
 * pictures; its refresh works out which for all such views and calls SHOW(view, the level's 0..22, the one over it
 * 23..30) for each. Its draw is the plain view's. READ_ADC(out) reads the battery's voltage (0: read; mV = raw * 2000 /
 * 1023 + 2250); THRESHOLDS() gives the 15 readings OSOS makes its level of. */
#define OSOS_BATTERY_SHOW             0x081932b0u
#define OSOS_BATTERY_READ_ADC         0x082b1ac0u
#define OSOS_BATTERY_THRESHOLDS       0x082b1730u
#define OSOS_VIEW_DRAW                0x08263f08u  /* (view) */
#define OSOS_VIEW_IS_VISIBLE          0x082977f0u  /* (view) */
#define OSOS_VIEW_INVALIDATE          0x08263468u  /* (view): all of it, without a view's own part of that */

/* Format badge (src/features/badge.c). The track loader copies the audio source's description of the track it has
 * opened with LOADER_COPY(to, from, bytes). PLAYBACK_PROPERTY(model, type, property, out) answers Now Playing's views;
 * at a new track the model tells its views of each property, and calls ROUND_END. */
#define OSOS_LOADER_COPY              0x0802cf20u
#define OSOS_PLAYBACK_PROPERTY        0x081ecb84u
#define OSOS_PLAYBACK_ROUND_END       0x0817d524u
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
#define OSOS_IMAGE_CONSTRUCT          0x08119b60u
#define OSOS_IMAGE_BYTES              0xc8
#define OSOS_BAR_FULL_IMAGE           0xe4   /* the fill's image (from its ID at +0xe0) */
#define OSOS_IMAGE_GET_BOUNDS         0x0828e490u  /* (rect out, image): {0, 0, height, width} */
#define OSOS_IMAGE_DRAW               0x0828e2ccu  /* (image, ctx, source rect, rect in the view, alpha) */
/* What the image draw starts with: the image's pixels loaded (flag +8), into the context (+0xc4) it draws them from. */
#define OSOS_IMAGE_LOAD               0x0828e4dcu
#define OSOS_IMAGE_LOADED             0x8
#define OSOS_IMAGE_CONTEXT            0xc4
/* A pixmap's calls around a draw into it (pixmap, rect in its rows and columns): before, its watchers told; after,
 * told again and the rect added to what changed. */
#define OSOS_PIXMAP_BEGIN             0x0809f4d0u
#define OSOS_PIXMAP_END               0x080a79e4u
#define OSOS_NP_POSITION_PROPERTY     0x7f0fu
/* The song record's iTunesDB id (u64): the iTunesDB import stores the mhit's dbid (+0x70) there (0x0808a710). */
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
/* The artwork library's queue processor; ArtworkLoadTask (0x082060c4) calls it each time its semaphore wakes it. */
/* The artwork library as ArtworkLoadTask gets it (library(manager(), 0)), the task's starter (once: flag +0x73) and its
 * wake (vt+0x28 of the vtable its constructor stores, called directly: signals the task's semaphore, +0x4c), what
 * an artwork request does. */
#define OSOS_ARTWORK_MANAGER          0x081af4d4u
#define OSOS_ARTWORK_LIBRARY          0x081af168u
#define OSOS_ARTWORK_START_TASK       0x082064b0u
#define OSOS_ARTWORK_WAKE             0x08206c34u
#define OSOS_ARTWORK_PROCESS          0x08206f88u
/* operator new: a block of OSOS's heap (never freed by us). Plugins load into
 * one each (src/core/plugins.c). */
#define OSOS_OPERATOR_NEW             0x0829fefcu
/* The plugins' store (src/core/plugins.c), a block of the firmware partition
 * read and written as OSOS does its `hash` component's: the disk service held
 * meanwhile (ServiceRequest_Acquire(0x33, 1) / _Release(0x33, 1000)), disk 0
 * (Disk_GetByIndex) made ready, the partition's first block from the system
 * MBR (Disk_FindFirmwarePartition(disk, &start, &length): 0 when found), and
 * a buffer the drive takes ({data, allocation}: alloc(&buffer, bytes),
 * free(&buffer)). */
#define OSOS_SERVICE_REQUEST_ACQUIRE  0x0803d128u
#define OSOS_SERVICE_REQUEST_RELEASE  0x0803d068u
#define OSOS_DISK_GET_BY_INDEX        0x081e6c54u
#define OSOS_DISK_ENSURE_OPEN         0x08142ff4u
#define OSOS_DISK_FIND_FIRMWARE_PARTITION 0x080a9104u
#define OSOS_IO_BUFFER_ALLOC          0x0819d2ecu
#define OSOS_IO_BUFFER_FREE           0x0819d32cu
/* OSOS's own restart, as it ends a firmware update over USB (the eject after
 * a flash): four calls in this order, none with a result: flush(), sync(0),
 * wait(10), reset(), which does not return. The names are their places in
 * that sequence; the second leads into the display driver. The Plugins
 * menu's Restart (src/core/plugins.c). */
#define OSOS_RESTART_FLUSH            0x0803d0d0u
#define OSOS_RESTART_SYNC             0x08360318u
#define OSOS_RESTART_WAIT             0x0802cf18u
#define OSOS_RESTART_RESET            0x0835d028u
/* Preferences_Save(ctl): writes the Preferences file if the record is dirty;
 * ctl is the record's controller, 4 bytes before the record. OSOS calls it
 * as it goes to sleep or into disk mode, not on the restart above, so the
 * Plugins menu's Restart calls it first. */
#define OSOS_PREFERENCES_SAVE         0x080636ccu
