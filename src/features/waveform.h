/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar (waveform.c): Now Playing's position bar drawn as the track's loudness waveform, read from the
 * iPod's WaveformDB. */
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

/* The key of a track's file: the last two parts of its path (its Fxx folder and its name), separators and case folded,
 * so the audio source's path and the database's agree. Never 0. WaveformDB's entries carry it (path_key). */
uint32_t cfw_wave_path_key(const char *path);

/* WaveformDB v1 (iPod_Control/Waveforms/WaveformDB), as the tools that fill the iPod write it, little-endian Apple-style
 * chunks (tag, header length, ...): "mhwd" {total length +8, version 1 +12, data files +16, entries +20, generation
 * +24}, then per data file "mhwf" {file number u16 +8, slot size +12}, then per track "mhwi" {dbid u64 +8, path key +16,
 * file number u16 +20, slot +24}. Data file n is Waveforms/Wn.wvd: slots of its slot size, each one NTWV record of
 * exactly that size. */
#define CFW_WAVEDB_HEAD_BYTES 28u   /* what cfw_wavedb_head reads of the database's start */
#define CFW_WAVEDB_MAX_FILES  8u
#define CFW_WAVEDB_MAX_ENTRIES 65535u
#define CFW_WAVEDB_MAX_BYTES  (64u + 16u * CFW_WAVEDB_MAX_FILES + 32u * CFW_WAVEDB_MAX_ENTRIES)

struct cfw_wavedb_head {
    uint32_t total;       /* the file's size */
    uint32_t files, entries, generation;
};
struct cfw_wavedb_file {
    uint32_t number, slot_size;
};
struct cfw_wavedb_entry {
    uint64_t dbid;              /* the track's iTunesDB id */
    uint32_t key, slot, file;   /* path key, slot, data file number */
};

/* 0 and *head filled when `data` (`size` bytes, at least CFW_WAVEDB_HEAD_BYTES) starts a version 1 database within our
 * limits. */
int cfw_wavedb_head(const uint8_t *data, size_t size, struct cfw_wavedb_head *head);

/* The whole database `data` (`size` bytes) into `files` (CFW_WAVEDB_MAX_FILES) and `entries` (head.entries of them):
 * the entry count, or -1 when any chunk is malformed. Entries whose data file isn't listed are left out. */
int cfw_wavedb_parse(const uint8_t *data, size_t size, struct cfw_wavedb_file *files, uint32_t *file_count,
                     struct cfw_wavedb_entry *entries);

/* Waveforms/<name> next to the track's Music folder, in the track path's own form (separators and prefix as given):
 * "<...>iPod_Control/Music/F12/x.m4a" -> "<...>iPod_Control/Waveforms/<name>" into `out` (`room` bytes, terminated).
 * 0 without room or without three parts. */
int cfw_wave_db_path(const char *track, const char *name, char *out, uint32_t room);

/* The audio source factory saw `path` (the disk is spinning): read its waveform from the WaveformDB into the cache, or
 * forget the track when it has none. */
void cfw_waveform_note(const char *path);

void cfw_waveform_boot(void);

#endif
