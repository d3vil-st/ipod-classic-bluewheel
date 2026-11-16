/* SPDX-License-Identifier: GPL-3.0-only */
/* OSOS 1.1.2 patch sites.
 *
 * Core framework sites are ported and verified against the 1.1.2 image:
 * every CALL site here still holds a BL to the current OSOS_* target, and
 * every POINTER site holds the current target as a plain word.
 * Feature-profile sites remain BAD... sentinels. */

#pragma once

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-macros"

/* --- Core framework sites (ported, build-verified) --------------------- */

#define OSOS_HEAP_REGION_BASE_LITERAL     0x08033718u /* Platform_GetHeapRegion literal pool */
#define OSOS_RUNTIME_HEAP_BASE_LITERAL    0x080634dcu /* runtime heap setup literal pool */
#define OSOS_NATIVE_HEAP_BASE             0x08ae18b8u /* native heap base variable */
#define OSOS_RESOURCE_INIT_CALL           0x081a38a8u /* BL to ResourceBank_InitOverrides */
#define OSOS_RESOURCE_NEXT_TEMPLATE_CALL  0x0818b6bcu /* BL to ResourceBank_NextResource */
#define OSOS_SETTINGS_PROPERTY_SLOT       0x088da984u /* fnptr slot in Settings vtable */
#define OSOS_PREFERENCES_LOAD_CALL        0x08040e6cu /* BL to Preferences_LoadFile */
#define OSOS_SETTINGS_ACTION_SLOT         0x088e5a98u /* primary action fnptr slot */
#define OSOS_SETTINGS_SECONDARY_ACTION_SLOT 0x088e92acu /* secondary action fnptr slot */

/* Resampler lock (src/features/resampler_lock.c): the two BLs inside the
 * track-bind setter 0x0816c18c (+0x5c, +0x88, same as 2.0.4) and the
 * codec class vtable[+0xC] slot, the only word in the image that points
 * at the rate programmer 0x0808e028. */
#define OSOS_AUDIO_RESAMPLER_RATIO_CALL   0x0816c1e8u  /* BL -> 0x081b7f70 */
#define OSOS_AUDIO_RESAMPLER_RESTART_CALL 0x0816c214u  /* BL -> 0x081b7ff4 */
#define OSOS_AUDIO_RESAMPLER_RESTART_BL   0xeb012f76u  /* original encoding */
#define OSOS_ARM_NOP                      0xe1a00000u  /* mov r0, r0 */
#define OSOS_AUDIO_CODEC_SET_RATE_SLOT    0x08913d40u

/* Clicker (src/features/clicker.c): toggle handler entry, the state-2/3 pref
 * masks in the dispatcher 0x08147694 and the state-symbol immediates in
 * the sync function 0x08149978. Same instructions as 2.0.4. */
#define OSOS_CLICKER_TOGGLE_ENTRY 0x081bd660u
#define OSOS_CLICKER_TOGGLE_ENTRY_WORD0 0xe92d4010u  /* stmdb sp!, {r4, lr} */
#define OSOS_CLICKER_TOGGLE_ENTRY_WORD1 0xe1a04000u  /* mov r4, r0 */
#define OSOS_CLICKER_STATE2_BIC   0x081480bcu  /* bic r0, r0, #1 */
#define OSOS_CLICKER_STATE2_ORR   0x081480c0u  /* orr r0, r0, #2 */
#define OSOS_CLICKER_STATE3_BIC   0x081480ccu  /* bic r0, r0, #2 */
#define OSOS_CLICKER_STATE3_ORR   0x081480d0u  /* orr r0, r0, #1 */
#define OSOS_CLICKER_SYNC_STATE2  0x08149bccu  /* moveq r0, #2 */
#define OSOS_CLICKER_SYNC_STATE3  0x08149bdcu  /* moveq r0, #3 */

/* Album year (src/features/album_year_hooks.c): the BuildAlbums literal that
 * holds the group callback (right before MediaBrowser_BuildArtists
 * 0x080313c4, as 0x08048fc4 sits before 0x08048fc8 on 2.0.4; 1.1.2 has
 * two more copies at 0x08031490 / 0x08031654, as 2.0.4 does) and the
 * albums model title slot, the only word pointing at 0x08115600. */
#define OSOS_ALBUM_GROUP_LITERAL          0x080313c0u
#define OSOS_ALBUM_TITLE_SLOT             0x088d0218u

/* Status bar: the Power controller's provider vtable +0x64 slot, holding
 * OSOS_POWER_PROPERTY_THUNK (src/core/statusbar.c answers the BT icon). */
#define OSOS_POWER_PROPERTY_SLOT 0x088d6358u

/* The device-info plist's top dict closes here (0x0812a5cc; see
 * firmware/2.0.4/sites.h): src/features/sysinfo.c. */
#define OSOS_SYSINFO_CLOSE_CALL   0x0812a5ccu

/* Deep sleep (see firmware/2.0.4/sites.h): PowerUI_EnterLightSleep
 * 0x08178c60 has 2.0.4's 30 -> 240 sequence word for
 * word and calls Power_ArmDeepSleepAlarm 0x08045a64
 * (kernel signal 0x11) at 0x08178cd8. src/bt/deep_sleep.c. */
#define OSOS_POWER_ARM_DEEP_SLEEP_ALARM 0x08045a64u
#define OSOS_DEEP_SLEEP_ALARM_CALL      0x08178cd8u

/* LanguageProvider vtable (0x088cf088) +0x74, holding OSOS_LANGUAGE_ACTIVATE
 * (src/features/clock24.c; see firmware/2.0.4/sites.h). */
#define OSOS_LANGUAGE_ACTIVATE_SLOT 0x088cf0fcu

#pragma GCC diagnostic pop

/* The two `bl AudioSource_Create` (OSOS_SOURCE_FACTORY): the track loaders
 * (2.0.4 0x081d8240 / 0x081fb134 = 1.1.2 0x081b3f3c / 0x081d52b4).
 * src/flac/flac_hooks.c sends both to cfw_flac_source_factory. */
#define OSOS_SOURCE_FACTORY_CALL_A 0x081b3f68
#define OSOS_SOURCE_FACTORY_CALL_B 0x081d52ec

/* Disk mode (see firmware/2.0.4/sites.h): DiskModeScreen_Enter
 * 0x080eeb3c, DiskMode_Enter 0x080462c4, DiskMode_ExitIfBrowserReady
 * 0x0818ab64, DiskMode_Exit 0x08045ad8. */
#define OSOS_DISK_MODE_ENTER      0x080462c4u
#define OSOS_DISK_MODE_ENTER_CALL 0x080eeb8cu
#define OSOS_DISK_MODE_EXIT       0x08045ad8u
#define OSOS_DISK_MODE_EXIT_CALL  0x0818ab80u
/* The browser-creation database load's DiskMode_Exit (0x08035a40). */
#define OSOS_DISK_MODE_LOAD_CALL  0x08035a40u
