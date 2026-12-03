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

#endif
