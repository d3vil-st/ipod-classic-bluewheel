/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A seek index for the audio sources of the additional formats (source_flac.c: FLAC frames, source_ogg.c: Ogg pages).
 * While playback reads a file in order, the source adds each page's / frame's file offset and the sample it starts
 * at. A seek then takes its search bounds from the entries around the target: inside audio already read they are one
 * page or frame apart, so the seek is one disk seek straight to the place (as OSOS's MP4 source does from its sample
 * table), instead of a search through the file. Entries only grow forward (in offset and in sample); a page or frame
 * at or before the last entry is not added (read again after a seek back). When the index is full every second entry
 * goes and from then on only every second new one is kept (the stride doubles): its span always covers what was
 * read. */
#ifndef SEEK_INDEX_H
#define SEEK_INDEX_H
#include <stdint.h>

#ifndef SEEK_INDEX_ENTRIES
#define SEEK_INDEX_ENTRIES 2048u        /* (a host test sets fewer: a long track's density on a short one) */
#endif

struct seek_index {
    uint32_t count, stride, skipped;
    uint32_t offset[SEEK_INDEX_ENTRIES];
    uint64_t sample[SEEK_INDEX_ENTRIES];
};

static inline void seek_index_reset(struct seek_index *ix)
{
    ix->count = 0;
    ix->stride = 1;
    ix->skipped = 0;
}

static inline void seek_index_add(struct seek_index *ix, uint32_t offset, uint64_t sample)
{
    uint32_t n = ix->count;
    if (n && (offset <= ix->offset[n - 1] || sample <= ix->sample[n - 1]))
        return;
    if (n && ++ix->skipped < ix->stride)
        return;
    ix->skipped = 0;
    if (n == SEEK_INDEX_ENTRIES) {
        for (uint32_t i = 0; i < n / 2; i++) {
            ix->offset[i] = ix->offset[2 * i];
            ix->sample[i] = ix->sample[2 * i];
        }
        n /= 2;
        ix->stride *= 2;
    }
    ix->offset[n] = offset;
    ix->sample[n] = sample;
    ix->count = n + 1;
}

/* Narrows [*low, *high) around target: *low (with *low_sample) becomes the last entry starting at or before the
 * target, *high (with *high_sample) the first one starting after it - each only where it lies inside the range
 * given (a seek's bounds only ever close in). */
static inline void seek_index_bounds(const struct seek_index *ix, uint64_t target, uint32_t *low, uint64_t *low_sample,
                                     uint32_t *high, uint64_t *high_sample)
{
    uint32_t a = 0, b = ix->count;                /* the first entry whose sample is above the target: a */
    while (a < b) {
        uint32_t m = a + (b - a) / 2;
        if (ix->sample[m] <= target)
            a = m + 1;
        else
            b = m;
    }
    if (a > 0 && ix->offset[a - 1] > *low && ix->offset[a - 1] < *high) {
        *low = ix->offset[a - 1];
        *low_sample = ix->sample[a - 1];
    }
    if (a < ix->count && ix->offset[a] > *low && ix->offset[a] < *high) {
        *high = ix->offset[a];
        *high_sample = ix->sample[a];
    }
}
#endif
