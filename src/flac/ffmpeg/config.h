/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Stand-in for Rockbox's config.h: the CPU switches libffmpegFLAC's C
 * (through codeclib.h) and arm.S read. Only the iPod's ARM build sets them.
 * ARM_ARCH follows the compiler's -mcpu: 5 on the Classic (ARM926EJ-S), 4 on
 * the iPod Video (PP5021C, ARM7TDMI), where arm.S takes its no-CLZ paths. */
#ifndef CFW_FLAC_CONFIG_H
#define CFW_FLAC_CONFIG_H

#if defined(__arm__)
#define CPU_ARM
#define CPU_ARM_CLASSIC
#if __ARM_ARCH >= 5
#define ARM_ARCH 5
#else
#define ARM_ARCH 4
#endif
#endif

/* Rockbox config.h's return macros. On ARMv5 popping pc switches to Thumb
 * when the caller is Thumb; ARMv4T does not, so it returns through bx (as
 * Rockbox does with USE_THUMB; here always, since payload callers may be
 * Thumb). */
#if defined(CPU_ARM) && defined(__ASSEMBLER__)
.macro ldmpc cond="", order="ia", regs
#if ARM_ARCH >= 5
    ldm\order\cond sp!, { \regs, pc }
#else
    ldm\order\cond sp!, { \regs, lr }
    bx\cond lr
#endif
.endm
.macro ldrpc cond=""
#if ARM_ARCH >= 5
    ldr\cond pc, [sp], #4
#else
    ldr\cond lr, [sp], #4
    bx\cond lr
#endif
.endm
#endif

#endif
