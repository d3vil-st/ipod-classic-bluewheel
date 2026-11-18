/* SPDX-License-Identifier: GPL-3.0-or-later */
/* libffmpegFLAC's ARM kernels (ffmpeg/arm.S, GPL-2.0+, unmodified from
 * Rockbox a13aaaf5f1): the LPC filters, the Rice residual reader and the
 * stereo decorrelation decoder.c calls with CPU_ARM_CLASSIC (ffmpeg/config.h).
 * ARM code, whatever the payload's C is built as; its callers in
 * flac_decoder.c are ARM too (flac_build.h). */
    .arm
#include "arm.S"
