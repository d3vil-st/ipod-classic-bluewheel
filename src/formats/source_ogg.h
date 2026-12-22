/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Additional formats: what the Ogg source (source_ogg.c) and the DSP driver's hooks (formats.c) share. */
#ifndef CFW_FORMATS_SOURCE_OGG_H
#define CFW_FORMATS_SOURCE_OGG_H

#include <stdint.h>

/* A packet from the source: these bytes, then the Opus packet. Words: the mark, the flags, and where the packet is in
   the track, for the playback without gaps (gapless.h), in sample pairs: what is to be left out of the sound from
   this packet on (on a packet that follows no other: Opus's pre-skip, the Vorbis program's silence), the track's
   pairs before this packet, and the track's pairs in all. */
#define SM1OPUS_PREFIX 20u
#define SM1OPUS_SKIP   8u
#define SM1OPUS_PLAYED 12u
#define SM1OPUS_TOTAL  16u
#define SM1OPUS_MARK   0x6f314d53u   /* "SM1o" */
#define SM1OPUS_FRESH  1u            /* flag word: the packet does not follow the one before (a track's first, a seek) */
#define SM1OPUS_SPEED_SHIFT 2u       /* flag word bits 2-3, on every packet: the DSP's speed the stream needs (pace.h) */
#define SM1OPUS_SPEED_MASK  (3u << SM1OPUS_SPEED_SHIFT)

/* A Vorbis packet from the same source (an Ogg file whose stream is Vorbis): the prefix with this mark, then - with
   SM1VORB_HEADERS, on every packet that follows no other - {identification header's size, the header, setup header's
   size, the header}, each padded to four bytes, then the audio packet. The hook starts its decoder from the
   headers when the packet is the track's first. */
#define SM1VORB_MARK    0x76314d53u  /* "SM1v" */
#define SM1VORB_FRESH   1u
#define SM1VORB_HEADERS 2u

int cfw_formats_ogg_is_path(const char *path);
void *cfw_formats_ogg_source_new(void);

#endif
