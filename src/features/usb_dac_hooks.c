/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB DAC hooks (usb_dac.c): the accessory
 * configuration's USB Audio handler slots, the DWC interrupt handler's
 * registration and the string-descriptor call. Every wrapper passes through
 * to stock while Settings > USB DAC is off. 2.0.4 only. */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

#if defined(OSOS_USBDAC_IRQ_HANDLER_LITERAL)
PATCH_POINTER(OSOS_USBDAC_CTL_GET_DESCRIPTOR_SLOT, OSOS_USBDAC_CTL_GET_DESCRIPTOR,
              cfw_usbdac_ctl_descriptor);
PATCH_POINTER(OSOS_USBDAC_STREAM_GET_DESCRIPTOR_SLOT, OSOS_USBDAC_STREAM_GET_DESCRIPTOR,
              cfw_usbdac_stream_descriptor);
PATCH_POINTER(OSOS_USBDAC_STREAM_OWNS_ENDPOINT_SLOT, OSOS_USBDAC_STREAM_OWNS_ENDPOINT,
              cfw_usbdac_owns_endpoint);
PATCH_POINTER(OSOS_USBDAC_STREAM_ON_CONFIGURED_SLOT, OSOS_USBDAC_STREAM_ON_CONFIGURED,
              cfw_usbdac_on_configured);
PATCH_POINTER(OSOS_USBDAC_STREAM_RESET_SLOT, OSOS_USBDAC_STREAM_RESET, cfw_usbdac_reset);
PATCH_POINTER(OSOS_USBDAC_STREAM_SET_INTERFACE_SLOT, OSOS_USBDAC_STREAM_SET_INTERFACE,
              cfw_usbdac_set_interface);
PATCH_POINTER(OSOS_USBDAC_STREAM_ENDPOINT_REQUEST_SLOT, OSOS_USBDAC_STREAM_ENDPOINT_REQUEST,
              cfw_usbdac_endpoint_request);
PATCH_POINTER(OSOS_USBDAC_IRQ_HANDLER_LITERAL, OSOS_USBDAC_IRQ_HANDLER, cfw_usbdac_irq);
#if defined(CFW_DEBUG_UI)
/* --debug: the stream's counters and registers in the configuration string. */
PATCH_CALL(OSOS_USBDAC_STRING_CALL, OSOS_USBDAC_STRING_TO_DESCRIPTOR, cfw_usbdac_string);
#endif
PATCH_CALL(OSOS_USBDAC_SETUP_CONFIGURATIONS_CALL, OSOS_USBDAC_SETUP_CONFIGURATIONS,
           cfw_usbdac_setup_configurations);
/* The sink: every fill callback the I2S device gets goes through ours (a
 * plugin's: through the core's, src/core/plugin_shared.c); the player's idle
 * / wake leave the device alone while the DAC streams. */
#if !defined(CFW_PLUGIN)
PATCH_POINTER(OSOS_I2S_SET_FILL_SLOT, OSOS_I2S_SET_FILL, cfw_usbdac_set_fill);
#endif
PATCH_CALL(OSOS_USBDAC_ENTER_IDLE_CALL, OSOS_USBDAC_ENTER_IDLE, cfw_usbdac_enter_idle);
PATCH_CALL(OSOS_USBDAC_EXIT_IDLE_CALL, OSOS_USBDAC_EXIT_IDLE, cfw_usbdac_exit_idle);
/* Volume and mute (the Feature Unit) and the sampling-frequency read. */
PATCH_POINTER(OSOS_USBDAC_CTL_IN_REQUEST_SLOT, OSOS_USBDAC_CTL_IN_REQUEST,
              cfw_usbdac_ctl_in_request);
PATCH_POINTER(OSOS_USBDAC_CTL_OUT_BUFFER_SLOT, OSOS_USBDAC_CTL_OUT_BUFFER,
              cfw_usbdac_ctl_out_buffer);
PATCH_POINTER(OSOS_USBDAC_CTL_OUT_REQUEST_SLOT, OSOS_USBDAC_CTL_OUT_REQUEST,
              cfw_usbdac_ctl_out_request);
PATCH_POINTER(OSOS_USBDAC_STREAM_IN_REQUEST_SLOT, OSOS_USBDAC_STREAM_IN_REQUEST,
              cfw_usbdac_stream_in_request);
/* The DAC screen: our actions through Backlight's screen class (a plugin's:
 * the core has those slots), and the cable coming out. */
#if !defined(CFW_PLUGIN)
PATCH_POINTER(OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_A, OSOS_USBDAC_BACKLIGHT_ACTION,
              cfw_usbdac_backlight_action);
PATCH_POINTER(OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_B, OSOS_USBDAC_BACKLIGHT_ACTION,
              cfw_usbdac_backlight_action);
#endif
PATCH_CALL(OSOS_USBDAC_DISCONNECT_CALL, OSOS_USBDAC_DISCONNECT, cfw_usbdac_disconnect);
#if defined(OSOS_USBDAC_DCFG_INIT_CALL)
/* A DAC session connects at full speed (the core init's DCFG write). */
PATCH_CALL(OSOS_USBDAC_DCFG_INIT_CALL, OSOS_USBDAC_DCFG_INIT, cfw_usbdac_dcfg_init);
#endif
/* Media keys: the HID interface as a Consumer Control while the DAC is on. */
PATCH_POINTER(OSOS_USBDAC_HID_GET_DESCRIPTOR_SLOT, OSOS_USBDAC_HID_GET_DESCRIPTOR,
              cfw_usbdac_hid_descriptor);
PATCH_POINTER(OSOS_USBDAC_HID_CLASS_DESCRIPTOR_SLOT, OSOS_USBDAC_HID_CLASS_DESCRIPTOR,
              cfw_usbdac_hid_class_descriptor);
PATCH_POINTER(OSOS_USBDAC_HID_ON_CONFIGURED_SLOT, OSOS_USBDAC_HID_ON_CONFIGURED,
              cfw_usbdac_hid_on_configured);
PATCH_POINTER(OSOS_USBDAC_HID_RESET_SLOT, OSOS_USBDAC_HID_RESET, cfw_usbdac_hid_reset);
PATCH_POINTER(OSOS_USBDAC_HID_REQUEST_SLOT, OSOS_USBDAC_HID_REQUEST, cfw_usbdac_hid_request);
PATCH_POINTER(OSOS_USBDAC_HID_OUT_BUFFER_SLOT, OSOS_USBDAC_HID_OUT_BUFFER,
              cfw_usbdac_hid_out_buffer);
PATCH_POINTER(OSOS_USBDAC_HID_OUT_REQUEST_SLOT, OSOS_USBDAC_HID_OUT_REQUEST,
              cfw_usbdac_hid_out_request);
#endif
