/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once

#define OSOS_PREFERENCES_LOAD_CALL 0x080587ec
#define OSOS_SETTINGS_ACTION_SLOT 0x0899bf4c
#define OSOS_SETTINGS_SECONDARY_ACTION_SLOT 0x0899fe64
#define OSOS_HEAP_REGION_BASE_LITERAL 0x0804b44c
#define OSOS_RUNTIME_HEAP_BASE_LITERAL 0x0807bfac
#define OSOS_RESOURCE_INIT_CALL 0x081c7410
#define OSOS_RESOURCE_NEXT_TEMPLATE_CALL 0x081aedd8
/* FontPreflight_Step's BL to Resource_Next: the walk over every SLst screen
 * that tells each font which characters to bake (UI.md). */
#define OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL 0x081aea80
#define OSOS_NATIVE_HEAP_BASE 0x08b32b58

#define OSOS_ALBUM_GROUP_LITERAL 0x08048fc4
#define OSOS_ALBUM_TITLE_SLOT 0x08984f84
#define OSOS_SETTINGS_PROPERTY_SLOT 0x0898fedc

/* ToggleSetting_Clicker handler (0x081e21e4): first two words are
 * `stmdb sp!, {r4,lr}` / `mov r4, r0`. The clicker.c module replaces
 * the prologue with an unconditional jump to cfw_clicker_toggle_hook. */
#define OSOS_CLICKER_TOGGLE_ENTRY 0x081e21e4
#define OSOS_CLICKER_TOGGLE_ENTRY_WORD0 0xe92d4010u  /* stmdb sp!, {r4, lr} */
#define OSOS_CLICKER_TOGGLE_ENTRY_WORD1 0xe1a04000u  /* mov r4, r0 */
/* State-2/3 pref masks inside 0x081659bc and the state-symbol
 * immediates inside 0x08167d94 (src/features/clicker.c swaps them). */
#define OSOS_CLICKER_STATE2_BIC   0x081663e8u  /* bic r0, r0, #1 */
#define OSOS_CLICKER_STATE2_ORR   0x081663ecu  /* orr r0, r0, #2 */
#define OSOS_CLICKER_STATE3_BIC   0x081663f8u  /* bic r0, r0, #2 */
#define OSOS_CLICKER_STATE3_ORR   0x081663fcu  /* orr r0, r0, #1 */
#define OSOS_CLICKER_SYNC_STATE2  0x08167fe8u  /* moveq r0, #2 */
#define OSOS_CLICKER_SYNC_STATE3  0x08167ff8u  /* moveq r0, #3 */

/* 0x0818c530 (music channel track-bind setter): the BL at offset
 * +0x90 (= 0x0818c5c0) calls Audio_SetResamplerRateRatio with
 * (conv=ctx+4, source=ctx[+0x2a178], output=ctx[+0x2a184]). PATCH_CALL
 * here redirects just that one BL to our shim; the shim forces
 * output=44100 so the resampler step at conv[+0x28] is computed as
 * source/44100 * 65536 -- the downsample ratio. */
#define OSOS_AUDIO_RESAMPLER_RATIO_CALL   0x0818c5c0u  /* BL -> 0x081dc270 */

/* 0x0818c530 tail: BL to 0x081dc2f4 at offset +0xBC (= 0x0818c5ec).
 * 0x081dc2f4 reads conv[+0xC] vs conv[+0x10] and conv[+0x14/0x18]
 * and conv[+0x1c/0x20], computes restart = !(all pairs equal), and
 * tail-calls `vtable[+8](conv, restart)` on the resampler conv's
 * class. Because our shim legitimately leaves conv[+0xC]=source and
 * conv[+0x10]=44100 (necessary for the IRAM resampler to pick up the
 * correct downsample step), this comparison would ALWAYS fire
 * restart=1 for a non-44.1 kHz track -- and that spurious DMA
 * restart is the click source we were trying to avoid. The FIRST
 * vt[+8] call at 0x0818c5b0 (earlier in the same function) uses
 * stock's own change-detection against ctx[+0x2a184] and is
 * clickless as pristine 2.0.4 proves. PATCH_WORD this BL to a NOP so
 * only the FIRST vt[+8] fires. */
#define OSOS_AUDIO_RESAMPLER_RESTART_CALL 0x0818c5ecu  /* BL -> 0x081dc2f4 */
#define OSOS_AUDIO_RESAMPLER_RESTART_BL   0xeb013f40u  /* original encoding */
#define OSOS_ARM_NOP                      0xe1a00000u  /* mov r0, r0 */

/* Codec class vtable slot that holds the "set rate" function pointer.
 * Base vtable at 0x089cd958 (3rd slot = +0xC = 0x089cd964) is the ONLY
 * word-sized reference to 0x080a7838 anywhere in the 2.0.4 image
 * (verified by exhaustive search). PATCH_POINTER here redirects every
 * stock rate-change path (which must go through this slot) to our shim
 * so the surrounding soft-mute/drain code stays intact. */
#define OSOS_AUDIO_CODEC_SET_RATE_SLOT    0x089cd964u

/* The two `bl AudioSource_Create` (OSOS_SOURCE_FACTORY): the track loaders
 * 0x081d8240 and 0x081fb134. src/flac/flac_hooks.c sends both to
 * cfw_flac_source_factory. */
#define OSOS_SOURCE_FACTORY_CALL_A 0x081d826c
#define OSOS_SOURCE_FACTORY_CALL_B 0x081fb16c

/* Status bar: the Power controller's provider vtable +0x64 slot, holding
 * OSOS_POWER_PROPERTY_THUNK (src/core/statusbar.c answers the BT icon). */
#define OSOS_POWER_PROPERTY_SLOT 0x0898b450u

/* Disk mode. DiskModeScreen_Enter 0x0810a218 calls
 * DiskMode_Enter with a blne; DiskMode_ExitIfBrowserReady 0x081ae280 calls
 * DiskMode_Exit, which is also the database load when the media app creates
 * its browser (0x0804d6b8, the bl at 0x0804d7c4). Both exits clear the flag.
 * src/bt/bt_hooks.c. */
#define OSOS_DISK_MODE_ENTER      0x0805de90u
#define OSOS_DISK_MODE_ENTER_CALL 0x0810a268u
#define OSOS_DISK_MODE_EXIT       0x0805d62cu
#define OSOS_DISK_MODE_EXIT_CALL  0x081ae29cu
#define OSOS_DISK_MODE_LOAD_CALL  0x0804d7c4u

/* PowerUI_EnterLightSleep 0x0819a9c8 arms the deep-sleep RTC alarm here:
 * Power_ArmDeepSleepAlarm(minutes), minutes = g_DeepSleepMinutes (30 by
 * default; 240 when it is 30 and a powered iAP accessory is attached; 0 = no
 * alarm, then this bl is skipped). src/bt/deep_sleep.c (CFW_FEATURE_BT_DEEP_SLEEP). */
#define OSOS_POWER_ARM_DEEP_SLEEP_ALARM 0x0805d5b8u
#define OSOS_DEEP_SLEEP_ALARM_CALL      0x0819aa60u

/* LanguageProvider vtable +0x74, holding OSOS_LANGUAGE_ACTIVATE; the boot and
 * the 24-hour setter both call it through here (src/features/clock24.c). */
#define OSOS_LANGUAGE_ACTIVATE_SLOT 0x08983e5cu

/* DeviceInfo_BuildPlist's last key is in: `bl OSOS_PLIST_CLOSE_DICT` with
 * depth 0 closes the top dict, then PlistWriter_End (src/features/sysinfo.c). */
#define OSOS_SYSINFO_CLOSE_CALL     0x08147294u
