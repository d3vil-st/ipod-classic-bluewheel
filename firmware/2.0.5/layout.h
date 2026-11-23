/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

/* 2.0.5 payload reservation: the same dead zone as 2.0.4 (firmware/2.0.4/
 * layout.h has the reasoning). The zero gap between the kernel's lock names
 * ("...DTV_ENC_INIT", "BACKLIGHT") and the next table is byte-identical to
 * 2.0.4's around it; in 2.0.5 it spans RAM 0x083e4ec1..0x083e92ec
 * (file 0x3f0659..0x3f4a84, 17,451 B). The other gaps are the same sizes:
 *   RAM 0x086dba60 17,224 B, 0x086ea8df 15,265 B, 0x08941a68 16,424 B.
 *
 * CFW_PAYLOAD_BASE: the first 8-aligned address in the gap (see 2.0.4 for
 * why it must be 8-aligned). 0x083e92ec - 0x083e4ec8 = 0x4424 bytes, so the
 * same 16-byte-multiple size as 2.0.4 fits.
 *   CFW_PAYLOAD_FILE_OFFSET = CFW_PAYLOAD_BASE - 0x08000000 + OSOS_LOAD_OFFSET
 *                           = 0x3e4ec8 + 0xb798 = 0x3f0660
 */
#define CFW_PAYLOAD_BASE 0x083e4ec8
#define CFW_PAYLOAD_BYTES 0x00004420
#define CFW_PAYLOAD_FILE_OFFSET 0x003f0660
