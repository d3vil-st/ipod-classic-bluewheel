/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

/* 1.1.2 payload reservation -- dead-zone approach (same as 2.0.4).
 *
 * Boot path: freeboot ONB (patched) -> flat linear load of the OSOS body
 * (file bytes 0xb648..end) to RAM 0x08000000, so a file offset inside
 * the stock body maps straight to its RAM address. No padding and no
 * body-size change: the above-BSS layouts (extended body + heap push)
 * bootlooped or red-crossed on 1.1.2.
 * Profiles that need more room take the 2.0.4 heap push instead
 * (CFW_HEAP_PUSH_ONLY, src/core/hooks.c), with CFW_EXTRA above the
 * native heap base (src/bt/extra.h).
 *
 * Zero gaps of 15+ KiB in iPod_24.1.1.2-retailos.bin.dec (RAM):
 *   0x0837663d..0x0837aa68  17,451 B  <- main payload (this file)
 *   0x0864d744..0x08651a8c  17,224 B
 *   0x0865c5c3..0x08660164  15,265 B
 *   0x0888496c..0x08888994  16,424 B
 * The first two hold the same surrounding bytes as 2.0.4's zone 1
 * (0x083e32ec, main payload today) and zone 2 (0x086d9a64, main payload
 * until 2026-10-14), both run on-device. No word in the 1.1.2 image
 * points into the main-payload gap.
 *
 * CFW_PAYLOAD_BASE must be 8-byte aligned (see layout-2.0.4.h): the gap
 * starts at 0x0837663d, the first 8-aligned address is 0x08376640, and
 * (0x0837aa68 - 0x08376640) = 0x4428 rounds down to a 16-byte multiple
 * of 0x4420 (17,440 B, the same as 2.0.4).
 *
 * File-offset derivation:
 *   CFW_PAYLOAD_FILE_OFFSET = CFW_PAYLOAD_BASE - 0x08000000 + OSOS_LOAD_OFFSET
 *                           = 0x376640 + 0xb648 = 0x381c88
 */
#define CFW_PAYLOAD_BASE 0x08376640
#define CFW_PAYLOAD_BYTES 0x00004420
#define CFW_PAYLOAD_FILE_OFFSET 0x00381c88
