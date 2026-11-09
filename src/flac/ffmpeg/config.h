/* SPDX-License-Identifier: GPL-3.0-only */
/* Stand-in for Rockbox's config.h: the CPU switches libffmpegFLAC's C
 * (through codeclib.h) and arm.S read. Only the iPod's ARM build sets them. */
#ifndef CFW_FLAC_CONFIG_H
#define CFW_FLAC_CONFIG_H

#if defined(__arm__)
#define CPU_ARM
#define CPU_ARM_CLASSIC
#define ARM_ARCH 5
#endif

/* Rockbox config.h's return macros, ARMv5 form: popping pc switches to
 * Thumb when the caller is Thumb (ARMv4T would need the bx form). */
#if defined(CPU_ARM) && defined(__ASSEMBLER__)
.macro ldmpc cond="", order="ia", regs
    ldm\order\cond sp!, { \regs, pc }
.endm
.macro ldrpc cond=""
    ldr\cond pc, [sp], #4
.endm
#endif

#endif
