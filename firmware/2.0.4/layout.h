/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

/* 2.0.4 payload reservation -- dead-zone approach.
 *
 * The historical port at 1dfcf32^ used an above-BSS layout
 * (CFW_PAYLOAD_BASE=0x08b33000, CFW_PAYLOAD_FILE_OFFSET=0xa1bdf0) that
 * declared symbols at RAM 0x08b33000 but placed the payload bytes at
 * end-of-body, which under flat ONB load lands at RAM 0x08a10718 --
 * 1.1 MiB BELOW where the linker thinks the bytes are. Any patched BL
 * jumps to garbage -> red cross on first flash. This is the known
 * gap: the above-BSS layout needs a runtime copier
 * (startup_copy.S) that was never finished for 2.0.x.
 *
 * Dead-zone layout bypasses the copier problem: pick a zero gap inside
 * Apple's .text (same mechanism as the proven 1.1.2 build), the file
 * offset directly maps to the correct RAM address under flat load, no
 * padding needed, no heap push needed.
 *
 * Scan of iPod_35.2.0.4-retailos.bin.dec found four 15+ KiB zero gaps
 * below Apple's BSS boundary (heap base 0x08b32b58):
 *   RAM 0x083e32ec, file 0x3ee9c4, 17,448 B  <- picked for CFW payload
 *   RAM 0x086d9a64, file 0x6e513c, 17,224 B
 *   RAM 0x086e88e3, file 0x6f3fbc, 15,264 B
 *   RAM 0x08939e7c, file 0x945554, 16,424 B
 *
 * File-offset derivation (matches 1.1.2 formula):
 *   CFW_PAYLOAD_FILE_OFFSET = CFW_PAYLOAD_BASE - 0x08000000 + OSOS_LOAD_OFFSET
 *                           = 0x3e32f0 + 0xb6d8 = 0x3ee9c8
 */
/* CFW_PAYLOAD_BASE MUST be 8-byte aligned. GCC/ld align .text to 8 bytes;
 * a 4-aligned base makes ld insert a 4-byte pad before the first function,
 * shifting every symbol by 4 relative to __payload_start. PATCH_POINTER
 * targets then point one instruction INTO each function (past the prologue),
 * execution starts mid-function, stack corrupts, red cross on 2.0.4.
 * Dead-zone 1 starts at RAM 0x083e32ec; the next 8-aligned address is
 * 0x083e32f0, still inside the 17,448-B zero gap. */
#define CFW_PAYLOAD_BASE 0x083e32f0
/* Dead-zone geometry: RAM 0x083e32ec..0x083e7714 (17,448 B). The 8-byte
 * align shift to 0x083e32f0 drops 4 bytes; the remainder of the gap is
 * (0x083e7714 - 0x083e32f0) = 0x4424 bytes. CFW_PAYLOAD_BYTES must be
 * a multiple of 16 (the startup copier's burst size), so the max safe
 * value is 0x4420 (17,440 B). Previously used the smaller dead-zone 2
 * at RAM 0x086d9a68 capped at 0x43a0 (17,312 B); switched to zone 1
 * for 128 B more headroom when the Bluetooth menu grew an <info>
 * status row + 3 action rows. */
#define CFW_PAYLOAD_BYTES 0x00004420
#define CFW_PAYLOAD_FILE_OFFSET 0x003ee9c8
