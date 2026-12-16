/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "osos.h"
#include "extra.h"

.syntax unified
.cpu arm926ej-s
.arm
.text

/* A function the rest of the payload, or a hook, calls. */
.macro routine name
.balign 4
.global \name
.type \name,%function
\name:
.endm

routine cfw_preferences_hook
    push {r4, lr}
#if defined(CFW_LOAD_EXTRA) && defined(OSOS_PREFS_CFW_BYTE)
    @ r0 is the Preferences record: hand it to CFW_EXTRA (extra.h
    @ CFW_PREFS_ADDR). Preferences_Load takes only r0.
    ldr r1, =CFW_PREFS_ADDR
    ldr r2, =CFW_PREFS_KEY
    eor r2, r2, r0
    str r0, [r1]
    str r2, [r1, #4]
#endif
#if defined(CFW_PLUGINS)
    @ Plugins (plugins.c): they get the record. r4 is saved above.
    mov r4, r0
    bl cfw_plugins_preferences
    mov r0, r4
#endif
#if defined(CFW_FEATURE_FORMATS)
    @ Additional formats (src/formats/formats.c): clear its state (.high.bss is
    @ not zeroed) and find its DSP programs. r0 (the record) is kept in r4.
    mov r4, r0
    bl cfw_formats_boot
    mov r0, r4
#endif
#if defined(CFW_FEATURE_WAVEFORM)
    @ Waveform seek bar (src/features/waveform.c): clear its cache (.high.bss
    @ is not zeroed). r4 is saved above.
    mov r4, r0
    bl cfw_waveform_boot
    mov r0, r4
#endif
#if defined(CFW_FEATURE_USBDAC)
    @ Settings > USB DAC (src/features/usb_dac.c): clear its state (.high.bss
    @ is not zeroed) and keep the record. r4 is saved above.
    mov r4, r0
    bl cfw_usbdac_boot
    mov r0, r4
#endif
    ldr r12, =OSOS_PREFERENCES_LOAD
    blx r12
#if defined(CFW_LOAD_EXTRA)
    @ A warm reset keeps RAM: the ABI magic from the previous boot would make
    @ cfw_settings_action forward to stale CFW_EXTRA code before the real
    @ load. Clear it before the first load attempt.
    ldr r0, =CFW_EXTRA_ABI_ADDR
    mov r1, #0
    str r1, [r0]
#endif
#if defined(CFW_LOAD_EXTRA)
    bl cfw_extra_boot_start
#elif defined(OSOS_FIRMWARE_112) && !defined(CFW_PLUGINS) /* a base has no CFW_EXTRA */
    bl cfw_boot_test
#endif
    pop {r4, pc}
.ltorg

#if (defined(OSOS_FIRMWARE_112) && !defined(CFW_PLUGINS)) || defined(CFW_LOAD_EXTRA)
/*
 * cfw_boot_test: the real CFW_EXTRA.BIN loader.
 *
 * Opens CFW_EXTRA.BIN, validates the v1 header (src/bt/extra.h), reads
 * the body in place at CFW_EXTRA_LOAD_ADDR, flushes the caches, then BLXs
 * to the entry fn. Each outcome writes a 30-byte sentinel to cfw_x_slot
 * (settings.c), shown as the "Boot:" line on Settings > CFW Info.
 *
 * Callers: with CFW_LOAD_EXTRA, the "CFW Boot" task started from
 * cfw_preferences_hook retries it until rsrc opens (early tries write
 * the "OP" open-failed sentinel and return harmlessly); otherwise the
 * preferences hook calls it once. cfw_settings_property calls it on its
 * first fire (one-shot flag in src/core/settings.c) as the fallback.
 *
 * Sentinel map (each exactly 30 bytes):
 *
 *   Error:  "CFW_X ST=XX h=HHHHHHHH        "
 *     ST  stage ID (two ASCII chars at offsets 9..10)
 *     HH  8 hex digits of the stage's value at offsets 14..21
 *
 *   Stages:
 *     OP  FS_Open failed             value = rc (low 32 bits)
 *     SZ  file too small / 0         value = reported file_size
 *     HD  header read short          value = nread_hdr
 *     MG  bad magic                  value = observed magic word
 *     VR  version mismatch           value = observed version (zex)
 *     HS  header_size mismatch       value = observed header_size (zex)
 *     LA  load_addr mismatch         value = observed load_addr
 *     BG  body past CFW_EXTRA_LIMIT  value = reported file_size
 *     CD  code read short            value = nread_code
 *
 *   OK:    "CFW_X OK n=NNNNNNNN w=WWWWWWWW"
 *     n = nread_code  (bytes returned by the final FS_Read)
 *     w = first word currently at CFW_EXTRA_LOAD_ADDR after the entry
 *         fn returned. Lets you tell on-device whether the hello
 *         payload wrote its own sentinel on top of ours or left ours
 *         intact.
 *
 * Stack frame (sub sp,#80; push saved 32 B before that):
 *   sp +  0  (4)  5th-arg slot for FS_Read's &nread
 *   sp +  4  (4)  nread_hdr
 *   sp +  8  (4)  nread_code
 *   sp + 12  (4)  file handle
 *   sp + 16  (4)  file_size (low 32 bits returned by FS_GetSize)
 *   sp + 20 (16)  header buffer
 *                  +20 magic (u32)
 *                  +24 version (u16)
 *                  +26 header_size (u16)
 *                  +28 load_addr (u32)
 *                  +32 entry_offset (u32)
 *   sp + 36..79   unused (SP stays 8-aligned, headroom)
 */

/* FS primitives come from firmware/<fw>/bindings.h, so the same code
 * links against the right addresses on each firmware. */
.equ FS_OPEN_RT,  OSOS_FILE_OPEN
.equ FS_GSIZE_RT, OSOS_FILE_GETSIZE
.equ FS_READ_RT,  OSOS_FILE_READ
.equ FS_CLOSE_RT, OSOS_FILE_CLOSE

.arm
routine cfw_boot_test
    @ Load once per boot. Both the preferences hook and the first Settings
    @ property read call us; if the early call already loaded CFW_EXTRA, a
    @ second load would rewrite it under its running tasks and its entry
    @ stub would zero their state (bt.task_started included), spawning a
    @ second BT worker.
    ldr r12, =cfw_extra_loaded
    ldr r12, [r12]
    cmp r12, #0
    bxne lr
    push {r4, r5, r6, r7, r8, r9, r10, lr}
    sub sp, sp, #80

    @ Zero handle / file_size / nread_hdr / nread_code so a sentinel
    @ shows a clean 0 rather than stack garbage on an early failure.
    mov r0, #0
    str r0, [sp, #4]                  @ nread_hdr
    str r0, [sp, #8]                  @ nread_code
    str r0, [sp, #12]                 @ handle
    str r0, [sp, #16]                 @ file_size

    @ --- FS_Open(&path, fourcc, mode=1, &handle) ---
    @ Volume 4 is the rsrc FAT16 partition, which ships inside the MSE
    @ (build.py puts CFW_EXTRA.BIN there), so the file travels with the
    @ firmware flash and stays out of the user's disk.
    ldr r0, =cfw_extra_path
    mov r1, #0                        @ FourCC ignored for rsrc
    mov r2, #1                        @ mode 1 = read
    add r3, sp, #12                   @ &handle
    ldr r12, =FS_OPEN_RT
    blx r12
    cmp r0, #0
    bne .Lfail_open                   @ stage "OP"

    @ --- FS_GetSize(handle, &file_size) ---
    ldr r0, [sp, #12]
    add r1, sp, #16                   @ &file_size (low 32 b of pair)
    ldr r12, =FS_GSIZE_RT
    blx r12

    ldr r5, [sp, #16]                 @ r5 = file_size
    cmp r5, #CFW_EXTRA_HEADER_SIZE    @ need > 16 B to carry any code
    bls .Lfail_size                   @ stage "SZ"

    @ --- FS_Read(handle, &header_buf, 16, 0, &nread_hdr) ---
    add r12, sp, #4                   @ &nread_hdr
    str r12, [sp, #0]                 @ 5th arg
    ldr r0, [sp, #12]                 @ handle
    add r1, sp, #20                   @ header_buf
    mov r2, #CFW_EXTRA_HEADER_SIZE
    mov r3, #0
    ldr r12, =FS_READ_RT
    blx r12

    ldr r0, [sp, #4]                  @ nread_hdr
    cmp r0, #CFW_EXTRA_HEADER_SIZE
    bne .Lfail_hdr                    @ stage "HD"

    @ --- Validate magic (header[0..3] = 'CFWX') ---
    ldr r0, [sp, #20]
    ldr r1, =CFW_EXTRA_MAGIC
    cmp r0, r1
    bne .Lfail_magic                  @ stage "MG"

    @ --- Validate version (header[4..5] = 1) ---
    ldrh r0, [sp, #24]
    cmp r0, #CFW_EXTRA_VERSION
    bne .Lfail_version                @ stage "VR"

    @ --- Validate header_size (header[6..7] = 16) ---
    ldrh r0, [sp, #26]
    cmp r0, #CFW_EXTRA_HEADER_SIZE
    bne .Lfail_hsize                  @ stage "HS"

    @ --- Validate load_addr (header[8..11] matches compile-time) ---
    ldr r0, [sp, #28]
    ldr r1, =CFW_EXTRA_LOAD_ADDR
    cmp r0, r1
    bne .Lfail_laddr                  @ stage "LA"

    @ --- Body must fit below CFW_EXTRA_LIMIT (stage "BG"). ---
    sub r0, r5, #CFW_EXTRA_HEADER_SIZE
    ldr r1, =(CFW_EXTRA_LIMIT - CFW_EXTRA_LOAD_ADDR)
    cmp r0, r1
    bhi .Lfail_big

    @ --- Save entry_offset (header[12..15]); keep ARM/Thumb bit. ---
    ldr r6, [sp, #32]                 @ r6 = entry_offset

    @ --- FS_Read(handle, (void*)CFW_EXTRA_LOAD_ADDR, code_size, 0,
    @ &nread_code). File position has already advanced past the 16 B
    @ header. ---
    sub r2, r5, #CFW_EXTRA_HEADER_SIZE   @ code_size
    add r12, sp, #8                      @ &nread_code
    str r12, [sp, #0]                    @ 5th arg
    ldr r0, [sp, #12]                    @ handle
    ldr r1, =CFW_EXTRA_LOAD_ADDR         @ dest
    mov r3, #0
    ldr r12, =FS_READ_RT
    blx r12

    @ --- FS_Close(handle) BEFORE executing so the payload can't poke a
    @ stale slot. ---
    ldr r0, [sp, #12]
    ldr r12, =FS_CLOSE_RT
    blx r12

    @ --- Verify nread_code == code_size ---
    ldr r0, [sp, #8]                     @ nread_code
    sub r1, r5, #CFW_EXTRA_HEADER_SIZE   @ code_size
    cmp r0, r1
    bne .Lfail_code                      @ stage "CD"

    @ --- Flush caches so the ARM926EJ-S instruction fetch sees the
    @ bytes we just wrote. "Test, clean & invalidate" D-cache in a loop
    @ (Z set when every line clean), DSB, then I-cache invalidate.
    @ Same recipe cfw_startup_copy uses. ---
.Ldclean_boot:
    mrc p15, 0, r15, c7, c14, 3
    bne .Ldclean_boot
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4           @ drain write buffer (DSB)
    mcr p15, 0, r0, c7, c5, 0            @ invalidate entire I-cache

    @ --- Pre-call OK sentinel. Write BEFORE the BLX so if the payload
    @ writes its own sentinel to Legal, that write wins (overwrites
    @ ours). After BLX we don't touch Legal, so a payload that returns
    @ cleanly leaves its own signal visible. If the payload crashes or
    @ never writes, Legal still shows our "LOAD OK" with nread + the
    @ first word loaded, which proves load reached BLX. ---
    ldr r5, [sp, #8]                     @ r5 = nread_code
    ldr r0, =CFW_EXTRA_LOAD_ADDR
    ldr r6, [r0]                         @ r6 = first word at load_addr

    ldr r7, =cfw_x_slot
    ldr r8, =.Lok_template
    mov r0, #30
.Lcopy_ok:
    ldrb r1, [r8], #1
    strb r1, [r7], #1
    subs r0, r0, #1
    bne .Lcopy_ok

    ldr r7, =cfw_x_slot
    add r0, r7, #11
    mov r1, r5
    mov r2, #8
    bl cfw_write_hex

    ldr r7, =cfw_x_slot
    add r0, r7, #22
    mov r1, r6
    mov r2, #8
    bl cfw_write_hex

    @ --- Call entry: BLX (load_addr + entry_offset). BLX reads bit 0
    @ of the target to pick ARM vs Thumb. r6 was clobbered by the
    @ pre-call OK-sentinel block, so reread entry_offset from the
    @ header buffer at [sp, #32]. ---
    ldr r6, [sp, #32]                    @ r6 = entry_offset
    ldr r0, =cfw_extra_loaded
    mov r1, #1
    str r1, [r0]                         @ loaded: later calls return at once
    ldr r0, =CFW_EXTRA_LOAD_ADDR
    add r4, r0, r6                       @ r4 = entry (ARM or Thumb)
    blx r4
    b .Lboot_test_done

@ ---------- Failure branches ----------
@ Each sets r5 = value, r9 = stage_char1, r10 = stage_char2, then
@ jumps to .Lwrite_fail (or .Lwrite_fail_close if the handle is open).
@ r5/r9/r10 are callee-saved for us (we pushed them at entry), and
@ AAPCS says FS_Close preserves them -- so the value survives the
@ FS_Close in .Lwrite_fail_close.

.Lfail_open:
    mov r9, #'O'
    mov r10, #'P'
    mov r5, r0                           @ value = open rc
    b .Lwrite_fail

.Lfail_size:
    mov r9, #'S'
    mov r10, #'Z'
    @ r5 already holds file_size.
    b .Lwrite_fail_close

.Lfail_hdr:
    mov r9, #'H'
    mov r10, #'D'
    ldr r5, [sp, #4]                     @ value = nread_hdr
    b .Lwrite_fail_close

.Lfail_magic:
    mov r9, #'M'
    mov r10, #'G'
    ldr r5, [sp, #20]                    @ value = observed magic
    b .Lwrite_fail_close

.Lfail_version:
    mov r9, #'V'
    mov r10, #'R'
    ldrh r5, [sp, #24]                   @ value = observed version
    b .Lwrite_fail_close

.Lfail_hsize:
    mov r9, #'H'
    mov r10, #'S'
    ldrh r5, [sp, #26]                   @ value = observed header_size
    b .Lwrite_fail_close

.Lfail_laddr:
    mov r9, #'L'
    mov r10, #'A'
    ldr r5, [sp, #28]                    @ value = observed load_addr
    b .Lwrite_fail_close

.Lfail_big:
    mov r9, #'B'
    mov r10, #'G'
    @ r5 already holds file_size.
    b .Lwrite_fail_close

.Lfail_code:
    mov r9, #'C'
    mov r10, #'D'
    ldr r5, [sp, #8]                     @ value = nread_code
    @ FS_Close already called before this check; don't double-close.
    b .Lwrite_fail

@ Close the open handle, then fall through to .Lwrite_fail.
.Lwrite_fail_close:
    ldr r0, [sp, #12]
    ldr r12, =FS_CLOSE_RT
    blx r12
    @ fall through

@ Stamp the error template to Legal RAM. r9/r10 carry the two stage
@ chars, r5 the u32 value to display.
.Lwrite_fail:
    ldr r7, =cfw_x_slot
    ldr r8, =.Lerr_template
    mov r0, #30
.Lcopy_err:
    ldrb r1, [r8], #1
    strb r1, [r7], #1
    subs r0, r0, #1
    bne .Lcopy_err

    ldr r7, =cfw_x_slot
    strb r9, [r7, #9]
    strb r10, [r7, #10]

    @ Patch 8 hex digits at offsets 14..21 with r5.
    add r0, r7, #14
    mov r1, r5
    mov r2, #8
    bl cfw_write_hex

.Lboot_test_done:
    add sp, sp, #80
    pop {r4, r5, r6, r7, r8, r9, r10, pc}

@ cfw_write_hex(r0=dest, r1=value, r2=nibble_count): big-endian hex
@ digits, upper-case A-F. Writes r2 bytes starting at r0.
.type cfw_write_hex,%function
cfw_write_hex:
    push {r4, r5, lr}
    mov r4, r0
    mov r5, r2                           @ r5 = remaining nibbles
.Lhex_shift:
    sub r5, r5, #1
    mov r3, r5, lsl #2
    mov r0, r1, lsr r3
    and r0, r0, #0xF
    cmp r0, #9
    addle r0, r0, #'0'
    addgt r0, r0, #('A' - 10)
    strb r0, [r4], #1
    cmp r5, #0
    bne .Lhex_shift
    pop {r4, r5, pc}

.balign 4
.Lerr_template:
    .ascii  "CFW_X ST=XX h=XXXXXXXX        "   @ 30 chars
.Lok_template:
    .ascii  "CFW_X OK n=XXXXXXXX w=XXXXXXXX"   @ 30 chars

.balign 2
cfw_extra_path:
    @ Path: byte 0 volume index, byte 1 pad, then a NUL-terminated name.
    .short  4
    .asciz  "CFW_EXTRA.BIN"

.ltorg
@ Set just before the CFW_EXTRA entry is called; .bss, so zero on every boot.
.bss
.balign 4
.global cfw_extra_loaded
cfw_extra_loaded:
    .space 4
.text
#endif
