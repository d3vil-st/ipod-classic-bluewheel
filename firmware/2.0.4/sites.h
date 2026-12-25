/* SPDX-License-Identifier: GPL-3.0-or-later */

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
 * 0x081d8240 and 0x081fb134. src/formats/formats_hooks.c sends both to
 * cfw_formats_source_factory. */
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

/* Additional formats: SM1_ConfigureCodec 0x0809a7e4's load of the AAC main program
 * (key 1), the bl SM1_LoadCodecImage after its second SM1_CodecImage_AAC. */
#define OSOS_SM1_LOAD_AAC_MAIN_CALL 0x0809adecu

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
/* The same builder's close of AudioCodecs (depth 1), after its last entry, Audible. */
#define OSOS_SYSINFO_CODECS_CLOSE_CALL 0x0814579cu

/* USB DAC (src/features/usb_dac.c). The accessory
 * configuration's USB Audio handlers: vtable slots we wrap, their stock
 * targets, the DWC interrupt handler's registration literal (in
 * 0x080fd2fc: ldr r1, =Dwc_HandleInterrupt before the IRQ 0x13 install),
 * and GetDescriptor's string-descriptor call (strings 1, 2, 4). */
#define OSOS_USBDAC_CTL_GET_DESCRIPTOR_SLOT     0x08980a50u
#define OSOS_USBDAC_CTL_GET_DESCRIPTOR          0x080f9d4cu
#define OSOS_USBDAC_STREAM_GET_DESCRIPTOR_SLOT  0x08980a88u
#define OSOS_USBDAC_STREAM_GET_DESCRIPTOR       0x080fa1c4u
#define OSOS_USBDAC_STREAM_OWNS_ENDPOINT_SLOT   0x08980a94u
#define OSOS_USBDAC_STREAM_OWNS_ENDPOINT        0x080f9d9cu
#define OSOS_USBDAC_STREAM_ON_CONFIGURED_SLOT   0x08980a98u
#define OSOS_USBDAC_STREAM_ON_CONFIGURED        0x080fa450u
#define OSOS_USBDAC_STREAM_RESET_SLOT           0x08980a9cu
#define OSOS_USBDAC_STREAM_RESET                0x080fa42cu
#define OSOS_USBDAC_STREAM_SET_INTERFACE_SLOT   0x08980aa4u
#define OSOS_USBDAC_STREAM_SET_INTERFACE        0x080fa250u
#define OSOS_USBDAC_STREAM_ENDPOINT_REQUEST_SLOT 0x08980aacu
#define OSOS_USBDAC_STREAM_ENDPOINT_REQUEST     0x080fa35cu
#define OSOS_USBDAC_IRQ_HANDLER_LITERAL         0x080fd3a0u
#define OSOS_USBDAC_IRQ_HANDLER                 0x080767b8u
#define OSOS_USBDAC_STRING_CALL                 0x08289190u
#define OSOS_USBDAC_STRING_TO_DESCRIPTOR        0x082887b8u
/* "iPod USB Interface", string 4 (the accessory configuration's name). */
#define OSOS_USBDAC_CONFIG_STRING               0x0828a17cu
/* g_UsbAudioStreamState: +0x10 the sampling rate SET_CUR stored. */
#define OSOS_USBDAC_STREAM_STATE                0x089d0554u
/* UsbAudioStream_SetPerfBoost(on): CPU performance level while configured. */
#define OSOS_USBDAC_SET_PERF_BOOST              0x080fa0d8u
/* Preferences: ctl+0xb59 (record +0xb55), the first byte of the 11-byte
 * block of a compiled-out feature.
 * Not the padding byte ctl+0xb05: it lost our value after volume changes
 * (2026-11-16; u8 0xb04 is its neighbour). Dirty: OSOS_PREFS_DIRTY. */
#define OSOS_PREFS_USBDAC_BYTE                  0xb55u
/* UsbDeviceTask_Main's call UsbDevice_SetupConfigurations(dev, accessory_only)
 * on each connect; param != 0 offers only the accessory configuration
 * (iAP HID + USB Audio). The byte at OSOS_USBDAC_CONFIG_INVERT inverts the
 * param (0 in the image). */
#define OSOS_USBDAC_SETUP_CONFIGURATIONS_CALL   0x0813e0e0u
#define OSOS_USBDAC_SETUP_CONFIGURATIONS        0x08289d84u
#define OSOS_USBDAC_CONFIG_INVERT               0x089caf60u
/* g_UsbDeviceDescriptor: the device descriptor template GetDescriptor sends
 * (idVendor at +8, idProduct at +10; OSOS sets the PID, 0x1261 here). */
#define OSOS_USBDAC_DEVICE_DESCRIPTOR           0x089d0537u
/* USB DAC sink: the I2S output device (vptr
 * 0x089901a0: +8 SetFill, +0xc Start, +0x10 Stop, +0x30 SetFormat({rate,
 * bits, channels})), its getter, the audio power state (+1: idle, device
 * stopped) and the player task's idle / wake calls. */
/* The I2S output device's SetFill (its vtable slot and the method): every fill callback the device gets passes it,
 * for the USB DAC's sink and for the waveform learnt from playback. */
#define OSOS_I2S_SET_FILL_SLOT                  0x089901a8u
#define OSOS_I2S_SET_FILL                       0x081e98bcu
#define OSOS_USBDAC_I2S_GET_INSTANCE            0x081e9784u
#define OSOS_USBDAC_AUDIO_POWER_STATE           0x089cb230u
#define OSOS_USBDAC_ENTER_IDLE_CALL             0x081d40c8u
#define OSOS_USBDAC_ENTER_IDLE                  0x081a5cccu
#define OSOS_USBDAC_EXIT_IDLE_CALL              0x081d40dcu
#define OSOS_USBDAC_EXIT_IDLE                   0x081a5d20u
/* Class requests (UsbDevice dispatcher, 0x08288130 / 0x08289040 /
 * 0x08289470): a handler's +0x20 answers device-to-host requests
 * (this, setup, &len, buf) -> data or 0; +0x28 gives the buffer for a
 * host-to-device data stage (this, setup, wLength); +0x2c takes the data
 * (this, setup, received) -> 0 or -1. Audio Control has none of them
 * (stubs); Audio Streaming's +0x20 answers GET_INTERFACE only. */
#define OSOS_USBDAC_CTL_IN_REQUEST_SLOT         0x08980a68u
#define OSOS_USBDAC_CTL_IN_REQUEST              0x080f9d74u
#define OSOS_USBDAC_CTL_OUT_BUFFER_SLOT         0x08980a70u
#define OSOS_USBDAC_CTL_OUT_BUFFER              0x080f9d7cu
#define OSOS_USBDAC_CTL_OUT_REQUEST_SLOT        0x08980a74u
#define OSOS_USBDAC_CTL_OUT_REQUEST             0x0812b5a8u
#define OSOS_USBDAC_STREAM_IN_REQUEST_SLOT      0x08980aa0u
#define OSOS_USBDAC_STREAM_IN_REQUEST           0x080fa29cu
/* The DAC screen (src/ui/usb_dac_screen.ui). Backlight's screen class action slots (both 0x082073a4, which
 * drops unknown actions; src/bt/extra_main.c patches them at run time in
 * the bt profile, chaining to whatever is there); the USB task's
 * UsbDevice_Disconnect call; the navigator pieces: the app singleton
 * (+0x14 -> +0x14(obj, 0): the top screen controller, as PopTopScreen gets
 * it), ControllerRegistry_Get, ScreenController_Create(registry, screen,
 * layout, transition: 2 = foregroundpush; aborts on a bad screen), push =
 * top +0xd0(top, new), pop = top +0xbc(top, 0, 0x10). */
#define OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_A     0x08992b24u
#define OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_B     0x0899a410u
#define OSOS_USBDAC_BACKLIGHT_ACTION            0x082073a4u
#define OSOS_USBDAC_DISCONNECT_CALL             0x0813e0f8u
#define OSOS_USBDAC_DISCONNECT                  0x08289e30u
#define OSOS_UI_APP                             0x08104b58u
#define OSOS_CONTROLLER_REGISTRY                0x081d4b48u
#define OSOS_SCREEN_CONTROLLER_CREATE           0x081d4bd8u
/* Wheel events (the argument of a layout `wheel` handler is the event):
 * WheelEvent_IsMove(e) decodes it and tests a move (+0x10 & 0x40000000), the
 * step is the signed word at +0xc (as HandleWheelBrightness 0x082137d8).
 * PowerCtx_PostEvent(PowerCtx_GetShared(), 0x16): user activity (keeps the
 * iPod out of sleep and its charging screen; backlight on), mutex-guarded. */
#define OSOS_WHEEL_EVENT_IS_MOVE                0x08287b98u
#define OSOS_POWER_CTX                          0x0819a628u
#define OSOS_POWER_POST_EVENT                   0x081d3398u
#define OSOS_POWER_EVENT_USER_ACTIVITY          0x16u
/* --debug probe: the stock DWC handler's iso globals (g_DwcIsoState). */
#define OSOS_USBDAC_DWC_ISO_STATE               0x08a09f78u
/* UsbDevice_Write(dev, ep, buf, len, &done, async) 0x08289aac (IN only; the
 * HID's iAP reports on 0x83): blocks until the host takes the data (async 0
 * waits, and even async waits for an earlier transfer). Endpoint setup as the
 * HID's: UsbDevice_ConfigureEndpoint(dev, ep, 3 interrupt, mps, 1, 0), then
 * UsbDevice_StartEndpoint. g_UsbAudioStreamState +4: the USB device. */
#define OSOS_USB_WRITE                          0x08289aacu
#define OSOS_USB_CONFIGURE_ENDPOINT             0x082888e8u
#define OSOS_USB_START_ENDPOINT                 0x08288444u
#define OSOS_USB_STOP_ENDPOINT                  0x082884acu
/* The DWC core init (0x080fd440, run by the controller start inside
 * UsbDevice_SetupConfigurations, after our wrapper latched DAC mode and before
 * the DCTL soft connect) ends with 0x080fc4c8: DCFG = 0x40804 (device speed
 * 00, high speed). The BL to it, retargeted to make a DAC session full speed. */
#define OSOS_USBDAC_DCFG_INIT                   0x080fc4c8u
#define OSOS_USBDAC_DCFG_INIT_CALL              0x080fd4c8u
/* The DAC configuration's HID interface (iAP over HID; the handler built by
 * 0x081d6eb4, vtable 0x0898eea0): +8 the
 * interface block (interface, HID, endpoint 0x83; self +0x6c high speed /
 * +0x70 full speed, lengths +0x74 / +0x76), +0xc class descriptors
 * (self, type 0x21 HID / 0x22 report, &length, hs), +0x18 on configured (starts
 * the iAP transport, EP 0x83 interrupt), +0x1c reset, +0x24 no-data class
 * requests (SET_PROTOCOL 0 only), +0x28 / +0x2c SET_REPORT (the host's iAP). */
#define OSOS_USBDAC_HID_GET_DESCRIPTOR_SLOT     0x0898eea8u
#define OSOS_USBDAC_HID_GET_DESCRIPTOR          0x081d6af0u
#define OSOS_USBDAC_HID_CLASS_DESCRIPTOR_SLOT   0x0898eeacu
#define OSOS_USBDAC_HID_CLASS_DESCRIPTOR        0x081d69c0u
#define OSOS_USBDAC_HID_ON_CONFIGURED_SLOT      0x0898eeb8u
#define OSOS_USBDAC_HID_ON_CONFIGURED           0x081d6bd4u
#define OSOS_USBDAC_HID_RESET_SLOT              0x0898eebcu
#define OSOS_USBDAC_HID_RESET                   0x081d6b64u
#define OSOS_USBDAC_HID_REQUEST_SLOT            0x0898eec4u
#define OSOS_USBDAC_HID_REQUEST                 0x081d6af8u
#define OSOS_USBDAC_HID_OUT_BUFFER_SLOT         0x0898eec8u
#define OSOS_USBDAC_HID_OUT_BUFFER              0x081d6b1cu
#define OSOS_USBDAC_HID_OUT_REQUEST_SLOT        0x0898eeccu
#define OSOS_USBDAC_HID_OUT_REQUEST             0x081d6b3cu

/* Simple iAP (src/features/simple_iap.c): IapExtInterface_HandleCommand
 * 0x0819e13c NAKs every Extended Interface (0x04) command through three
 * conditional branches to Iap_SendAck(err=4) 0x0819e420 before its command
 * jump table; NOP each so the command runs.
 *   BR1 0x0819e174 bne  session-state helper rc != 0
 *   BR2 0x0819e180 beq  session-state byte == 0
 *   BR3 0x0819e190 bne  packet transport != EI-session transport
 * r0 is reloaded after each site, so mov r0,r0 is harmless. */
#define OSOS_SIMPLEIAP_EI_BR1        0x0819e174u
#define OSOS_SIMPLEIAP_EI_BR1_BEFORE 0x1a0000a9u
#define OSOS_SIMPLEIAP_EI_BR2        0x0819e180u
#define OSOS_SIMPLEIAP_EI_BR2_BEFORE 0x0a0000a6u
#define OSOS_SIMPLEIAP_EI_BR3        0x0819e190u
#define OSOS_SIMPLEIAP_EI_BR3_BEFORE 0x1a0000a2u
#define OSOS_SIMPLEIAP_NOP           0xe1a00000u

/* Simple iAP, USB path: the NAK seen over USB comes one level above the
 * dispatcher, in the incoming-packet router CIapIncomingProcess_RouteCommand.
 * For each packet it calls the access check
 *   Iap_CheckCommandAccess(state, transport, lingo, cmd)  0x0812d820
 * at the BL below, and on a nonzero result ACKs the lingo itself (status 4)
 * instead of dispatching. Lingo 0x04 is never in the per-transport identified
 * set without the iAP auth handshake, so the check returns 1 (status 4) before
 * IapExtInterface_HandleCommand (and its three NOPs) ever runs. Retarget that
 * single BL to cfw_iap_access_shim, which returns 0 for lingo 0x04 and tail-calls
 * the real check otherwise. PATCH_CALL byte-verifies the stock bl (0xebfd86c7). */
#define OSOS_SIMPLEIAP_ROUTER_ACCESS_CALL 0x081cbcfcu
#define OSOS_IAP_CHECK_COMMAND_ACCESS     0x0812d820u

/* SM1_ConfigureCodec, which is also the per-frame submit (argument 0 points at the frame's data pointer, argument 1
 * is its size), and its first instruction, push {r0, r1, r4-r11, lr}, which the entry wrapper runs itself; its one
 * bl SM1_SetMemoryMap, in the setup a track's first packet goes through. The same code as 1.1.2's (one call of the
 * memory map and eight of the image loader in each, in the same order). */
#define OSOS_SM1_SUBMIT       0x0809a7e4u
#define OSOS_SM1_SUBMIT_ENTRY 0xe92d4ff3u
#define OSOS_SM1_SUBMIT_RESUME 0x0809a7e8   /* its second instruction (no suffix: the wrapper's assembly takes it) */
#define OSOS_SM1_MEMMAP_CALL  0x0809abf8u
/* The only call of the ring's write: a decoded block, after the EQ and the resampler (src/formats/reserve.h). */
#define OSOS_AUDIO_RING_WRITE_CALL 0x0818c4d8u

/* Waveform seek bar (src/features/waveform.c): ProgressBar's vtable slot of ProgressBar_Draw, the only reference to
 * it; and Now Playing's position bars (white template 0x0dad08ce, the bar 0x0dad08d1; scrubbing 0x0dad08d5, 0x0dad08d8):
 * each pgog element's top (+0x0c, 207) and height (+0x18, 28: the images' 14 rows of bar, one blank, the reflection).
 * The waveform takes rows 201..225, so both bars start 6 rows higher and are 6 taller; the time labels have tops of
 * their own (209). */
#define OSOS_PROGRESS_BAR_DRAW_SLOT   0x089927c4u
#define OSOS_NP_PROGRESS_BAR_TOP      0x08824484u
#define OSOS_NP_PROGRESS_BAR_HEIGHT   0x08824490u
#define OSOS_NP_SCRUB_BAR_TOP         0x08824750u
/* ArtworkLoadTask's bl of its queue processor, after its Semaphore_Wait: the waveforms load there first. */
#define OSOS_ARTWORK_PROCESS_CALL     0x082060d8u
#define OSOS_NP_SCRUB_BAR_HEIGHT      0x0882475cu
/* Plugins (src/core/plugins.c): DiskMode_Exit's call of Rsrc_MountVolume,
 * which mounts the rsrc volume (FS volume 4) at boot, after the preferences
 * load, and again when disk mode ends; it returns 0 with the volume mounted. */
#define OSOS_RSRC_MOUNT_VOLUME                  0x08058584u
#define OSOS_RSRC_MOUNT_CALL                    0x0805d65cu
/* The remote plugin's USB interface beside the disk's (src/features/remote.c):
 * the device's descriptor getter get(device, &length) and its one call (the
 * reply to GET_DESCRIPTOR), where the disk configuration's descriptor gets
 * our interface on its end; the generic transfer from the host,
 * read(device, endpoint, buffer, bytes, &done, async), as OSOS_USB_WRITE to
 * it; and two slots of the disk handler's vtable, configured(handler,
 * high_speed) and reset(handler), where our endpoints are set up and stopped
 * with the disk's. */
#define OSOS_USB_GET_DESCRIPTOR                 0x0828930cu
#define OSOS_REMOTE_GET_DESCRIPTOR_CALL         0x082882fcu
#define OSOS_USB_READ                           0x08289a1cu
#define OSOS_REMOTE_MSC_ON_CONFIGURED_SLOT      0x089a744cu
#define OSOS_REMOTE_MSC_ON_CONFIGURED           0x08155d04u
#define OSOS_REMOTE_MSC_RESET_SLOT              0x089a7450u
#define OSOS_REMOTE_MSC_RESET                   0x08155cd0u
/* The remote plugin's answer to Windows (src/features/remote_msos.c): the
 * device's handler of a vendor request that wants data (bmRequestType 0xC0),
 * get(device, &length), which answers Apple's own (bRequest 0x40: the
 * device's information) and refuses the rest, and its one call, in the
 * routine that sends each kind of IN request to its handler. */
#define OSOS_USB_VENDOR_REQUEST                 0x08288998u
#define OSOS_REMOTE_VENDOR_REQUEST_CALL         0x08288f3cu

/* Battery percent (src/features/battery.c): the refresh's blne SHOW, and TPowerStatusView's vtable slot of the draw. */
#define OSOS_BATTERY_SHOW_CALL 0x08193298u
/* Picture 26 of its 31, which the refresh never asks for: the image ID, twice, in what the picture's view is made from,
 * for the white bars and (31 further on) the black one; and the ID that is there. */
#define OSOS_BATTERY_PICTURE_WHITE 0x089046a4u
#define OSOS_BATTERY_PICTURE_BLACK 0x0890533cu
#define OSOS_BATTERY_WHITE_IMAGE   0x0dad0127u
#define OSOS_BATTERY_BLACK_IMAGE   0x0dad0140u
#define OSOS_BATTERY_DRAW_SLOT 0x0898ad18u

/* Format badge (src/features/badge.c): the player's track loader copies the four streams of an opened track's description
 * out; the playback model's vtable slot of its properties; and the end of its round at a new track. */
#define OSOS_LOADER_COPY_CALL        0x081da5e8u
#define OSOS_PLAYBACK_PROPERTY_SLOT  0x08990a7cu
#define OSOS_PLAYBACK_ROUND_END_CALL 0x081ee7d4u
