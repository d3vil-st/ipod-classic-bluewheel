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

/* WaveformDB v2 (iPod_Control/Waveforms/WaveformDB), as the tools that fill the iPod write it, little-endian: the header
 * "mhwd" {header length +4 (the index starts there), total length +8, version 2 +12, entries +16, entry size +20,
 * generation +24}, the index sorted by dbid (per track {dbid u64 +0, record offset u32 +8, record size u16 +12}), then
 * the NTWV records. Music tracks only. The firmware adds the records it learns from playback: the same file written
 * anew as WaveformDB.tmp (generation + 1), the old one deleted, the new one renamed. */
#define CFW_WAVEDB_HEAD_BYTES  28u   /* what cfw_wavedb_head reads of the file's start */
#define CFW_WAVEDB_ENTRY_BYTES 14u   /* what an index entry must hold at least */
#define CFW_WAVEDB_MAX_ENTRIES 65535u

struct cfw_wavedb_head {
    uint32_t header, total, entries, entry_size, generation;
};
struct cfw_wavedb_entry {
    uint64_t dbid;              /* the track's iTunesDB id */
    uint32_t offset, size;      /* its record, in the file */
};

/* 0 and *head filled when `data` (`size` bytes, at least CFW_WAVEDB_HEAD_BYTES) starts a version 2 database within our
 * limits. */
int cfw_wavedb_head(const uint8_t *data, size_t size, struct cfw_wavedb_head *head);

/* `count` index entries from `first` on (`data`: their bytes, head->entry_size each) into entries[first...]: 0, or -1
 * when an entry's record isn't inside the file after the index or is no NTWV record's size, or the dbids aren't in
 * ascending order (entries[first - 1] is the one before these). The whole index at once or piece by piece. */
int cfw_wavedb_index(const struct cfw_wavedb_head *head, const uint8_t *data, struct cfw_wavedb_entry *entries,
                     uint32_t first, uint32_t count);

/* A media type (the mhit's) the waveform is for: music, not a podcast, audiobook, video, iTunes U, ringtone, memo or
 * book. The same test as the tools'. */
int cfw_wave_is_music(uint32_t media_type);

/* Disk mode ended (the iPod may have been synced, the iTunesDB is read again): forget the WaveformDB and its cached
 * waveforms, as OSOS rereads its ArtworkDB there. */
void cfw_waveform_database_changed(void);

/* The output's fill handed out `frames` frames of 16-bit stereo PCM (I/O task): summed for the waveform a track without
 * one is learning from its playback. */
void cfw_waveform_audio_block(const int16_t *pcm, uint32_t frames);

void cfw_waveform_boot(void);

#endif
