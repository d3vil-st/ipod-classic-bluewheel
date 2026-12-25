/* SPDX-License-Identifier: GPL-3.0-or-later */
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
/* FontPreflight_Step's BL to Resource_Next (0x0818b284 +0xe0, = 2.0.4
 * 0x081aea80): the walk over every SLst screen that tells each font which
 * characters to bake (UI.md). The function, its screen visitor, both bakes
 * and the phase-progress setter match 2.0.4 instruction for instruction (the
 * first screen's ID is 0x0dad0d57 here, 0x0dad0ddf on 2.0.4); the three
 * BLs to Resource_Next sit where 2.0.4's do. */
#define OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL 0x0818b364u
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
/* The same builder's close of AudioCodecs (depth 1), after its last entry, Audible. */
#define OSOS_SYSINFO_CODECS_CLOSE_CALL 0x08128db0u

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
 * src/formats/formats_hooks.c sends both to cfw_formats_source_factory. */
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

/* Additional formats: SM1_ConfigureCodec 0x0808170c's load of the AAC main program
 * (key 1), the bl SM1_LoadCodecImage after its second SM1_CodecImage_AAC. */
#define OSOS_SM1_LOAD_AAC_MAIN_CALL 0x08081bdcu
/* SM1_ConfigureCodec, which is also the per-frame submit (argument 0 points at the frame's data pointer, argument 1
 * is its size), and its first instruction, push {r0, r1, r4-r11, lr}, which the entry wrapper runs itself; its one
 * bl SM1_SetMemoryMap, in the setup a track's first packet goes through (a program of ours gets a map of its own). */
#define OSOS_SM1_SUBMIT       0x0808170cu
#define OSOS_SM1_SUBMIT_ENTRY 0xe92d4ff3u
#define OSOS_SM1_SUBMIT_RESUME 0x08081710   /* its second instruction (no suffix: the wrapper's assembly takes it) */
#define OSOS_SM1_MEMMAP_CALL  0x08081a00u
/* The only call of the ring's write: a decoded block, after the EQ and the resampler (src/formats/reserve.h). */
#define OSOS_AUDIO_RING_WRITE_CALL 0x0816c100u

/* USB DAC (src/features/usb_dac.c; the 2.0.4 sites ported): each matched to 2.0.4 by code (instruction-identical, branch and
 * literal offsets aside) and checked against an independent anchor (callers,
 * literals, vtable neighbours). Same handler vtable layouts, struct offsets and
 * Preferences byte as 2.0.4. */
#define OSOS_CONTROLLER_REGISTRY                  0x081b08ecu
#define OSOS_POWER_CTX                            0x081788c0u
#define OSOS_POWER_POST_EVENT                     0x081af7dcu
#define OSOS_SCREEN_CONTROLLER_CREATE             0x081b097cu
#define OSOS_UI_APP                               0x080e98e8u
#define OSOS_USB_CONFIGURE_ENDPOINT               0x082563b8u
#define OSOS_USB_START_ENDPOINT                   0x08255f40u
#define OSOS_USB_STOP_ENDPOINT                    0x08255f7cu
#define OSOS_USB_WRITE                            0x08257548u
#define OSOS_WHEEL_EVENT_IS_MOVE                  0x082556c0u
#define OSOS_USBDAC_AUDIO_POWER_STATE             0x08912380u
#define OSOS_USBDAC_BACKLIGHT_ACTION              0x081e11b8u
#define OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_A       0x088dd4e0u
#define OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_B       0x088e414cu
#define OSOS_USBDAC_CONFIG_INVERT                 0x089120dcu
#define OSOS_USBDAC_CONFIG_STRING                 0x08257c1cu
#define OSOS_USBDAC_CTL_GET_DESCRIPTOR            0x080ded20u
#define OSOS_USBDAC_CTL_GET_DESCRIPTOR_SLOT       0x088cbe08u
#define OSOS_USBDAC_CTL_IN_REQUEST                0x080ded48u
#define OSOS_USBDAC_CTL_IN_REQUEST_SLOT           0x088cbe20u
#define OSOS_USBDAC_CTL_OUT_BUFFER                0x080ded50u
#define OSOS_USBDAC_CTL_OUT_BUFFER_SLOT           0x088cbe28u
#define OSOS_USBDAC_CTL_OUT_REQUEST               0x0810f16cu
#define OSOS_USBDAC_CTL_OUT_REQUEST_SLOT          0x088cbe2cu
#define OSOS_USBDAC_DEVICE_DESCRIPTOR             0x08949723u
#define OSOS_USBDAC_DISCONNECT                    0x082578d0u
#define OSOS_USBDAC_DISCONNECT_CALL               0x08121474u
#define OSOS_USBDAC_ENTER_IDLE                    0x08183e18u
#define OSOS_USBDAC_ENTER_IDLE_CALL               0x081afe6cu
#define OSOS_USBDAC_EXIT_IDLE                     0x08183e6cu
#define OSOS_USBDAC_EXIT_IDLE_CALL                0x081afe80u
#define OSOS_USBDAC_HID_CLASS_DESCRIPTOR          0x081b26bcu
#define OSOS_USBDAC_HID_CLASS_DESCRIPTOR_SLOT     0x088d9b74u
#define OSOS_USBDAC_HID_GET_DESCRIPTOR            0x081b27ecu
#define OSOS_USBDAC_HID_GET_DESCRIPTOR_SLOT       0x088d9b70u
#define OSOS_USBDAC_HID_ON_CONFIGURED             0x081b28d0u
#define OSOS_USBDAC_HID_ON_CONFIGURED_SLOT        0x088d9b80u
#define OSOS_USBDAC_HID_OUT_BUFFER                0x081b2818u
#define OSOS_USBDAC_HID_OUT_BUFFER_SLOT           0x088d9b90u
#define OSOS_USBDAC_HID_OUT_REQUEST               0x081b2838u
#define OSOS_USBDAC_HID_OUT_REQUEST_SLOT          0x088d9b94u
#define OSOS_USBDAC_HID_REQUEST                   0x081b27f4u
#define OSOS_USBDAC_HID_REQUEST_SLOT              0x088d9b8cu
#define OSOS_USBDAC_HID_RESET                     0x081b2860u
#define OSOS_USBDAC_HID_RESET_SLOT                0x088d9b84u
#define OSOS_USBDAC_I2S_GET_INSTANCE              0x081c3eb8u
/* The I2S output device's SetFill (its vtable slot and the method): every fill callback the device gets passes it,
 * for the USB DAC's sink and for the waveform learnt from playback. */
#define OSOS_I2S_SET_FILL                       0x081c3fe8u
#define OSOS_I2S_SET_FILL_SLOT                  0x088dac4cu
#define OSOS_USBDAC_IRQ_HANDLER                   0x0805e4f4u
#define OSOS_USBDAC_IRQ_HANDLER_LITERAL           0x080e2310u
#define OSOS_USBDAC_SET_PERF_BOOST                0x080df0acu
#define OSOS_USBDAC_SETUP_CONFIGURATIONS          0x0825781cu
#define OSOS_USBDAC_SETUP_CONFIGURATIONS_CALL     0x0812145cu
#define OSOS_USBDAC_STREAM_ENDPOINT_REQUEST       0x080df330u
#define OSOS_USBDAC_STREAM_ENDPOINT_REQUEST_SLOT  0x088cbe64u
#define OSOS_USBDAC_STREAM_GET_DESCRIPTOR         0x080df198u
#define OSOS_USBDAC_STREAM_GET_DESCRIPTOR_SLOT    0x088cbe40u
#define OSOS_USBDAC_STREAM_IN_REQUEST             0x080df270u
#define OSOS_USBDAC_STREAM_IN_REQUEST_SLOT        0x088cbe58u
#define OSOS_USBDAC_STREAM_ON_CONFIGURED          0x080df424u
#define OSOS_USBDAC_STREAM_ON_CONFIGURED_SLOT     0x088cbe50u
#define OSOS_USBDAC_STREAM_OWNS_ENDPOINT          0x080ded70u
#define OSOS_USBDAC_STREAM_OWNS_ENDPOINT_SLOT     0x088cbe4cu
#define OSOS_USBDAC_STREAM_RESET                  0x080df400u
#define OSOS_USBDAC_STREAM_RESET_SLOT             0x088cbe54u
#define OSOS_USBDAC_STREAM_SET_INTERFACE          0x080df224u
#define OSOS_USBDAC_STREAM_SET_INTERFACE_SLOT     0x088cbe5cu
#define OSOS_USBDAC_STREAM_STATE                  0x08949740u
#define OSOS_USBDAC_STRING_CALL                   0x08256c58u
#define OSOS_USBDAC_STRING_TO_DESCRIPTOR          0x08256288u
#define OSOS_PREFS_USBDAC_BYTE                    0xb55
/* The DWC core init (the controller start's BL, before the DCTL soft connect)
 * writes DCFG = 0x40804 inline as its last register setup (2.0.4 has it in a
 * function of its own, 0x080fc4c8): the BL to the whole init is retargeted,
 * so a DAC session connects at full speed. The start ignores its result. */
#define OSOS_USBDAC_DCFG_INIT                     0x080e2374u
#define OSOS_USBDAC_DCFG_INIT_CALL                0x080e22b4u
/* PowerCtx_PostEvent: user activity (keeps the iPod awake). PowerCtx_HandleKeyEvent
 * posts 0x17 here, 0x16 on 2.0.4: 1.1.2 numbers every event from 0x14 up one higher. */
#define OSOS_POWER_EVENT_USER_ACTIVITY            0x17u
/* --debug probe: the stock DWC handler's iso globals (g_DwcIsoState). */
#define OSOS_USBDAC_DWC_ISO_STATE                 0x0896600cu

/* Simple iAP (src/features/simple_iap.c): IapExtInterface_HandleCommand
 * 0x0817c2fc NAKs every Extended Interface (0x04) command through three
 * conditional branches to Iap_SendAck(err=4) 0x0817c5e0 before its command
 * jump table; NOP each so the command runs.
 *   BR1 0x0817c334 bne  session-state helper rc != 0
 *   BR2 0x0817c340 beq  session-state byte == 0
 *   BR3 0x0817c350 bne  packet transport != EI-session transport
 * r0 is reloaded after each site, so mov r0,r0 is harmless. */
#define OSOS_SIMPLEIAP_EI_BR1        0x0817c334u
#define OSOS_SIMPLEIAP_EI_BR1_BEFORE 0x1a0000a9u
#define OSOS_SIMPLEIAP_EI_BR2        0x0817c340u
#define OSOS_SIMPLEIAP_EI_BR2_BEFORE 0x0a0000a6u
#define OSOS_SIMPLEIAP_EI_BR3        0x0817c350u
#define OSOS_SIMPLEIAP_EI_BR3_BEFORE 0x1a0000a2u
#define OSOS_SIMPLEIAP_NOP           0xe1a00000u

/* Simple iAP, USB path (see firmware/2.0.4/sites.h for the full account): the
 * NAK seen over USB comes from the incoming-packet router
 * CIapIncomingProcess_RouteCommand, which calls the access check
 *   Iap_CheckCommandAccess(state, transport, lingo, cmd)  0x081113ac
 * at the BL below before dispatching. Lingo 0x04 fails the check (status 4)
 * before the EI dispatcher runs. Retarget that single BL to cfw_iap_access_shim.
 * Structurally identical to the access check in the study image
 * (osos-body 0x0811c1f4); as with the EI_BR sites above, these addresses are in
 * the shipped (pinned retailos.bin.dec) image, found by the version-independent
 * identify signature (cmp Rn,#1; cmpne Rn,#0x13 after the lingo-mask test) and
 * byte-verified -- PATCH_CALL checks the stock bl (0xebfda487). */
#define OSOS_SIMPLEIAP_ROUTER_ACCESS_CALL 0x081a8188u
#define OSOS_IAP_CHECK_COMMAND_ACCESS     0x081113acu

/* Waveform seek bar (src/features/waveform.c; see firmware/2.0.4/sites.h): ProgressBar's draw slot (vtable
 * 0x088dd14c + 0x74) and Now Playing's white position bars (template 0x0dad084a, bar 0x0dad084d; scrubbing 0x0dad0851,
 * 0x0dad0854), top 207 and height 28 as on 2.0.4, the time labels at 209. */
#define OSOS_PROGRESS_BAR_DRAW_SLOT   0x088dd1c0u
#define OSOS_NP_PROGRESS_BAR_TOP      0x0877bb48u
#define OSOS_NP_PROGRESS_BAR_HEIGHT   0x0877bb54u
#define OSOS_NP_SCRUB_BAR_TOP         0x0877be14u
/* ArtworkLoadTask's bl of its queue processor, after its Semaphore_Wait: the waveforms load there first. */
#define OSOS_ARTWORK_PROCESS_CALL     0x081dfeecu
#define OSOS_NP_SCRUB_BAR_HEIGHT      0x0877be20u
/* Plugins (src/core/plugins.c): DiskMode_Exit's call of Rsrc_MountVolume,
 * which mounts the rsrc volume (FS volume 4) at boot, after the preferences
 * load, and again when disk mode ends; it returns 0 with the volume mounted.
 * The 2.0.4 pair, found by its instructions. */
#define OSOS_RSRC_MOUNT_VOLUME                  0x08040cf8u
#define OSOS_RSRC_MOUNT_CALL                    0x08045b08u
/* The remote plugin's USB interface beside the disk's (src/features/remote.c):
 * the device's descriptor getter get(device, &length) and its one call (the
 * reply to GET_DESCRIPTOR), where the disk configuration's descriptor gets
 * our interface on its end; the generic transfer from the host,
 * read(device, endpoint, buffer, bytes, &done, async), as OSOS_USB_WRITE to
 * it; and two slots of the disk handler's vtable, configured(handler,
 * high_speed) and reset(handler), where our endpoints are set up and stopped
 * with the disk's. The 2.0.4 ones, found by
 * their instructions. */
#define OSOS_USB_GET_DESCRIPTOR                 0x08256dd4u
#define OSOS_REMOTE_GET_DESCRIPTOR_CALL         0x08255df8u
#define OSOS_USB_READ                           0x082574b8u
#define OSOS_REMOTE_MSC_ON_CONFIGURED_SLOT      0x088f0014u
#define OSOS_REMOTE_MSC_ON_CONFIGURED           0x081389dcu
#define OSOS_REMOTE_MSC_RESET_SLOT              0x088f0018u
#define OSOS_REMOTE_MSC_RESET                   0x081389a8u
/* The remote plugin's answer to Windows (src/features/remote_msos.c): the
 * device's handler of a vendor request that wants data (bmRequestType 0xC0),
 * get(device, &length), which answers Apple's own (bRequest 0x40: the
 * device's information) and refuses the rest, and its one call, in the
 * routine that sends each kind of IN request to its handler. The 2.0.4 pair,
 * found by its instructions. */
#define OSOS_USB_VENDOR_REQUEST                 0x08256468u
#define OSOS_REMOTE_VENDOR_REQUEST_CALL         0x08256a04u

/* Battery percent (src/features/battery.c): the refresh's blne SHOW, and TPowerStatusView's vtable slot of the draw. */
#define OSOS_BATTERY_SHOW_CALL 0x08172420u
/* Picture 26 of its 31, which the refresh never asks for: the image ID, twice, in what the picture's view is made from,
 * for the white bars and (31 further on) the black one; and the ID that is there. */
#define OSOS_BATTERY_PICTURE_WHITE 0x08851e2cu
#define OSOS_BATTERY_PICTURE_BLACK 0x08852ac4u
#define OSOS_BATTERY_WHITE_IMAGE   0x0dad0112u
#define OSOS_BATTERY_BLACK_IMAGE   0x0dad012bu
#define OSOS_BATTERY_DRAW_SLOT 0x088d5d54u

/* Format badge (src/features/badge.c): the player's track loader copies the four streams of an opened track's description
 * out; the playback model's vtable slot of its properties; and the end of its round at a new track. */
#define OSOS_LOADER_COPY_CALL        0x081b62e4u
#define OSOS_PLAYBACK_PROPERTY_SLOT  0x088db4f8u
#define OSOS_PLAYBACK_ROUND_END_CALL 0x081c8da8u
