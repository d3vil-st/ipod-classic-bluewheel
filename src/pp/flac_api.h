/* SPDX-License-Identifier: GPL-3.0-or-later */
/* FLAC on 1.3: what CFW_EXTRA's
 * FLAC code (flac_media.c) offers the payload's hooks (flac_hooks.c), through
 * the ABI (src/bt/extra_abi.h `flac`). All three are called on the CPU, from
 * the tasks that queue tracks, fill their info and read them (FSbuf); paths
 * are OSOS's UTF-16. A .flac track is a WAV track to OSOS: type and codec 1,
 * 16-bit stereo, whose file reads return the decoded PCM. */
#ifndef CFW_PP_FLAC_API_H
#define CFW_PP_FLAC_API_H

#include <stdint.h>

/* AudioType_FromPath's and the track info's (+0x18) WAV type. */
#define CFW_FLAC_AUDIO_TYPE 1

struct cfw_flac_media_api {
    /* 1 for a path ending in ".flac" (any case). */
    int (*is_flac)(const void *path);
    /* OSOS_TRACK_INFO_FILL_WAV for a .flac path: 0, or -1. */
    int (*fill_info)(void *volume, const void *path, void *info);
    /* OSOS_MEDIAFS_OPEN for a .flac path: Apple's file, wrapped so it reads
     * as the decoded PCM. Same arguments and results. */
    int (*open)(void *fs, void *volume, const void *path, int mode, void **file);
};

#endif
