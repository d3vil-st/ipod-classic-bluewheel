/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once

/* 1.3 (iPod Video) payload reservation: after Apple's image end.
 *
 * The bootloader loads the osos image flat to SDRAM and OSOS runs it at 0
 * (code pointers in the image are offsets), so an address here is also the
 * image offset. Apple's code and data end at 0x7358c0 with the 55 AA 55 AA
 * marker; 0x7358d0..0x736000 is zero and 0x736000..0x736800 is the 2 KiB
 * before rsrc (devOffset 0x73b000), which the build covers by lengthening
 * the osos image to 0x736800 (firmware.json image_limit). Moving nothing
 * else, that is all the room there is; the
 * 310 KB zero run at 0x6ca452 must stay zero.
 *
 * The payload may take all of 0x7358d0..0x736800; the build puts the
 * Settings menu copy with our rows (toolkit/pp502x.py) right after it, and
 * both must fit. */
#define CFW_PAYLOAD_BASE 0x007358d0
#define CFW_PAYLOAD_BYTES 0x00000f30
#define CFW_PAYLOAD_FILE_OFFSET 0x007358d0
