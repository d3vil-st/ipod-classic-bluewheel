/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Additional formats (formats.c): which of the DSP programs are there - an audio source for a format is made only
 * when its program can decode it. */
#ifndef CFW_FORMATS_H
#define CFW_FORMATS_H
#include <stdint.h>
int cfw_formats_flac(void);
int cfw_formats_opus(void);
int cfw_formats_vorbis(void);
void cfw_formats_boot(void);
#if defined(CFW_PLUGIN)
/* A source has described its track to OSOS (as AAC): what it is, for other plugins (cfw_formats_interface, whose
 * CFW_FORMATS_* `kind` is); true_rate: its bits a second, where OSOS is told no less than 32,768. */
void cfw_formats_describe(uint32_t kind, uint32_t bits, uint32_t true_rate, uint32_t duration_ms, uint32_t bit_rate);
#endif

#endif
