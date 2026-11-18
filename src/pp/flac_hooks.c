/* SPDX-License-Identifier: GPL-3.0-or-later */
/* FLAC on 1.3: the payload's side.
 * OSOS knows a track's format by its extension and drops one it does not
 * know before it is queued. These hooks hand ".flac" to CFW_EXTRA's FLAC code
 * (flac_media.c, struct cfw_flac_media_api), which makes it a WAV track:
 *
 * - every `bl AudioType_FromPath`: an unknown type becomes WAV for .flac;
 * - the WAV/AIFF info filler: ours fills the track info from STREAMINFO;
 * - the FSbuf task's open: ours wraps Apple's file, so the reads the COP's
 *   PCM decoder gets through FSbuf's ring are the decoded audio.
 *
 * Until CFW_EXTRA has started (loader.c sets cfw_extra_flac) they are Apple's
 * calls, and a .flac track is dropped as on stock. */

#include "flac_api.h"
#include "pp.h"
#include "sites.h"

const struct cfw_flac_media_api *volatile cfw_extra_flac;

typedef int (*audio_type_fn)(const void *, void *, void *, void *);
typedef int (*fill_fn)(void *, const void *, void *);
typedef int (*open_fn)(void *, void *, const void *, int, void **);

PATCH_ARM int cfw_audio_type(const void *path, void *a, void *b, void *c)
{
    int type = OSOS_CALL(OSOS_AUDIO_TYPE_FROM_PATH, audio_type_fn)(path, a, b, c);
    const struct cfw_flac_media_api *flac = cfw_extra_flac;
    if (type < 0 && flac && flac->is_flac(path))
        type = CFW_FLAC_AUDIO_TYPE;
    return type;
}

PATCH_CALL(OSOS_AUDIO_TYPE_CALL_INFO, OSOS_AUDIO_TYPE_FROM_PATH, cfw_audio_type);
PATCH_CALL(OSOS_AUDIO_TYPE_CALL_FB144, OSOS_AUDIO_TYPE_FROM_PATH, cfw_audio_type);
PATCH_CALL(OSOS_AUDIO_TYPE_CALL_FILTER, OSOS_AUDIO_TYPE_FROM_PATH, cfw_audio_type);
PATCH_CALL(OSOS_AUDIO_TYPE_CALL_QUEUE, OSOS_AUDIO_TYPE_FROM_PATH, cfw_audio_type);

PATCH_ARM int cfw_track_info_fill(void *volume, const void *path, void *info)
{
    const struct cfw_flac_media_api *flac = cfw_extra_flac;
    if (flac && flac->is_flac(path))
        return flac->fill_info(volume, path, info);
    return OSOS_CALL(OSOS_TRACK_INFO_FILL_WAV, fill_fn)(volume, path, info);
}

PATCH_CALL(OSOS_TRACK_INFO_FILL_WAV_CALL, OSOS_TRACK_INFO_FILL_WAV, cfw_track_info_fill);

PATCH_ARM int cfw_media_open(void *fs, void *volume, const void *path, int mode, void **file)
{
    const struct cfw_flac_media_api *flac = cfw_extra_flac;
    if (flac && flac->is_flac(path))
        return flac->open(fs, volume, path, mode, file);
    return OSOS_CALL(OSOS_MEDIAFS_OPEN, open_fn)(fs, volume, path, mode, file);
}

PATCH_CALL(OSOS_MEDIAFS_OPEN_FSBUF_CALL, OSOS_MEDIAFS_OPEN, cfw_media_open);
