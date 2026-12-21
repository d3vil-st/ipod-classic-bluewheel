/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The remote plugin's device for Windows (remote_msos.c): the descriptors
 * by which Windows binds its own WinUSB driver to it with nothing installed
 * (Microsoft OS 2.0 descriptors). */
#ifndef CFW_REMOTE_MSOS_H
#define CFW_REMOTE_MSOS_H

#include <stdint.h>

/* The device descriptor's bcdUSB in Screen Sharing: from 2.01 on, Windows asks
 * for the BOS descriptor. And its idProduct: a device of its own, which
 * Apple's iPod driver (05ac:1261) does not take. */
#define REMOTE_BCD_USB        0x0201u
#define REMOTE_PRODUCT        0x1362u
/* The vendor request that answers with the descriptor set: bmRequestType
 * 0xC0, this bRequest, wIndex 7. Apple's own vendor requests are 0x40. */
#define REMOTE_MS_VENDOR_CODE 0x42u
#define REMOTE_MS_OS_20_INDEX 7u
#define REMOTE_BOS_BYTES      40u
#define REMOTE_MSOS_BYTES     162u

/* The BOS descriptor into out (REMOTE_BOS_BYTES): a USB 2.0 Extension
 * capability (no LPM) and the Microsoft OS 2.0 platform capability. */
uint32_t cfw_remote_bos(uint8_t *out);
/* The Microsoft OS 2.0 descriptor set into out (REMOTE_MSOS_BYTES), for the
 * whole device (one interface, so no configuration or function subsets): the
 * compatible ID WINUSB and its DeviceInterfaceGUIDs, the GUID a client
 * (libusb's Windows backend) finds the device by. */
uint32_t cfw_remote_msos_set(uint8_t *out);

#endif
