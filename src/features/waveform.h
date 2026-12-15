/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar (waveform.c): Now Playing's position bar drawn as the track's loudness waveform, read from a
 * sidecar file next to the track. */
#ifndef CFW_WAVEFORM_H
#define CFW_WAVEFORM_H
#include <stddef.h>
#include <stdint.h>

/* NTWV v1, little-endian: "NTWV", u8 version 1, u16 bars, u8 half height, u32 duration (ms), then one u8 per bar in
 * 1..half. Size = 12 + bars. Bar i covers [i * D / bars, (i + 1) * D / bars) of the track. */
#define CFW_WAVE_HEADER   12u
#define CFW_WAVE_MAX_BARS 512u

struct cfw_wave {
    uint16_t bars;
    uint8_t half;
    const uint8_t *values;
};

/* 0 and *wave filled when `data` (`size` bytes) is an NTWV v1 file we take. */
int cfw_wave_parse(const uint8_t *data, size_t size, struct cfw_wave *wave);

/* The height of screen column `x` of `width` (bars mapped onto columns: the highest of those a column covers when
 * there are more bars than columns, the nearest when fewer), in 1..`half_out`. */
unsigned cfw_wave_column(const struct cfw_wave *wave, unsigned x, unsigned width, unsigned half_out);

/* The file names the cache keys on: the last two parts of a track's path (its Fxx folder and its name), separators
 * and case folded, so the audio source's path and the database's agree. Never 0. */
uint32_t cfw_wave_path_key(const char *path);

/* The audio source factory saw `path` (the disk is spinning): read `path` + ".wave" into the cache, or forget the
 * track when there is no valid sidecar. */
void cfw_waveform_note(const char *path);

void cfw_waveform_boot(void);

#endif
