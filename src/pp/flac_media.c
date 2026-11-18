/* SPDX-License-Identifier: GPL-3.0-or-later */
/* FLAC on 1.3, CFW_EXTRA's side (the payload's hooks are flac_hooks.c).
 *
 * 1.3 decodes on the COP, from FSbuf's ring, which the FSbuf task (CPU)
 * fills by reading the track's media file. Apple's PCM decoder (codec 1,
 * WAV) plays 16-bit little-endian PCM from the info's data start for its
 * data length. So a .flac track is a WAV track here: the info says codec 1,
 * 16-bit stereo, data start 0 and length samples x 4, and the file FSbuf
 * opens is a wrapper around Apple's whose reads return the decoded PCM and
 * whose seeks go to the sample (offset / 4). All of it runs on the CPU, so
 * none of our code or buffers is the COP's. The decoding is the Classic's
 * (src/flac/flac_core.h); only the file under it is 1.3's. */

#include "flac_build.h"
#include "flac.h"
#include "flac_api.h"
#include "pp.h"

/* The media file's vtable slots (bindings.h), as words. */
enum {
    SLOT_OPEN = 0,     /* (this) -> 0 */
    SLOT_READ = 2,     /* (this, buf, &len) -> 0, MEDIA_END, MEDIA_RETRY */
    SLOT_SEEK = 4,     /* (this, &int64, whence) -> 0; the int64 gets the position */
    SLOT_CLOSE = 7,    /* (this) */
    SLOT_RELEASE = 9,  /* (this): closes too, and frees it */
    SLOT_BLOCK = 12,   /* (this) -> FSbuf's read size */
    SLOT_SIZE = 14,    /* (this) -> int64 */
    SLOTS = 24,        /* ours: these, and flac_forward.S's for the rest */
};
enum { MEDIA_RETRY = 7, MEDIA_END = 8, MEDIA_MODE_READ = 1 };
/* FSbuf's read size from us: a whole number of frames, and a divisor of its
 * 0x8000-byte chunk. 1024 frames is 23 ms of decoding per read. */
#define PCM_BLOCK 0x1000u
/* A busy disk answers MEDIA_RETRY; FSbuf waits and asks again. */
#define RETRY_TRIES 100u
#define RETRY_MS    10u

typedef void *media_slot;
#define MEDIA_CALL(file, slot, type) ((type)((*(media_slot *const *)(file))[slot]))

enum { SOURCE_OK = 0, SOURCE_FAIL = 3 }; /* seek_sample's results (flac_core.h) */

struct cfw_flac_source {
    const void *const *vtable; /* +0 */
    void *file;                /* +4: Apple's media file (flac_forward.S) */
    struct cfw_flac_info info;
    uint32_t duration_ms;
    uint32_t data_start;       /* file offset of the first frame */
    uint32_t file_size;

    uint8_t *input_memory;
    uint8_t *input;
    uint32_t input_file;
    uint32_t input_len, input_at;
    uint8_t input_eof;

    struct cfw_flac_decoder *decoder;
    int16_t *pcm;
    uint32_t pcm_frames, pcm_at;
    uint64_t sample;

    uint64_t pcm_bytes;        /* the "file" FSbuf sees: samples x 4 */
    uint64_t position;         /* where in it the next read starts */
};

static void *mem_new(uint32_t size)
{
    return OSOS_CALL(OSOS_MEM_NEW, void *(*)(uint32_t))(size);
}

static void mem_delete(void *memory)
{
    if (memory)
        OSOS_CALL(OSOS_MEM_DELETE, void (*)(void *))(memory);
}

/* Apple's file under the reader: `len` bytes at the position, retrying a busy
 * disk. Bytes read, 0 at the end, -1 on an error. */
static int32_t media_read(void *file, void *buf, uint32_t len)
{
    for (uint32_t tries = 0;; tries++) {
        uint32_t got = len;
        int result = MEDIA_CALL(file, SLOT_READ, int (*)(void *, void *, uint32_t *))(file, buf,
                                                                                      &got);
        if (result == 0 || result == MEDIA_END)
            return (int32_t)(got <= len ? got : len);
        if (result != MEDIA_RETRY || tries >= RETRY_TRIES)
            return -1;
        OSOS_CALL(OSOS_TASK_SLEEP, void (*)(uint32_t))(RETRY_MS);
    }
}

static int media_seek(void *file, uint32_t offset)
{
    int64_t position = offset;
    return MEDIA_CALL(file, SLOT_SEEK, int (*)(void *, int64_t *, int))(file, &position, 0);
}

#define CFW_FLAC_IO_READ(source, buf, len) media_read((source)->file, (buf), (len))
#define CFW_FLAC_IO_SEEK(source, offset) media_seek((source)->file, (offset))
#include "flac_core.h"

static void release_buffers(struct cfw_flac_source *source)
{
    mem_delete(source->input_memory);
    mem_delete(source->pcm);
    mem_delete(source->decoder);
    source->input_memory = source->input = 0;
    source->pcm = 0;
    source->decoder = 0;
}

/* --- the wrapper's slots -------------------------------------------------- */

/* Open: Apple's file, then the stream's header; FSbuf asks the size next. */
static int wrapper_open(struct cfw_flac_source *source)
{
    int result = MEDIA_CALL(source->file, SLOT_OPEN, int (*)(void *))(source->file);
    if (result != 0)
        return result;
    source->file_size = (uint32_t)MEDIA_CALL(source->file, SLOT_SIZE, uint64_t (*)(void *))(
        source->file);
    source->input_memory = mem_new(INPUT_BYTES + INPUT_SLACK + INPUT_ALIGN);
    source->input = (uint8_t *)(((uintptr_t)source->input_memory + INPUT_ALIGN - 1) &
                                ~(uintptr_t)(INPUT_ALIGN - 1));
    source->pcm = mem_new(CFW_FLAC_MAX_BLOCK * 4);
    source->decoder = mem_new(cfw_flac_decoder_bytes());
    if (!source->input_memory || !source->pcm || !source->decoder || !parse_header(source) ||
        input_seek(source, source->data_start) != 0) {
        release_buffers(source);
        return 1;
    }
    source->pcm_bytes = source->info.total * 4u;
    source->position = 0;
    source->sample = 0;
    source->pcm_frames = source->pcm_at = 0;
    return 0;
}

/* Read: the next *len bytes of PCM (whole frames). Like Apple's file, the
 * last bytes come back with 0 and only a read with nothing left ends it:
 * FSbuf drops what an ending read returns. */
static int wrapper_read(struct cfw_flac_source *source, uint8_t *buf, uint32_t *len)
{
    if (!source->decoder || source->position >= source->pcm_bytes) {
        *len = 0;
        return MEDIA_END;
    }
    uint64_t left = source->pcm_bytes - source->position;
    uint32_t bytes = *len & ~3u;
    if (bytes > left)
        bytes = (uint32_t)left;
    /* A stream shorter than its STREAMINFO says ends in silence. */
    (void)take(source, (int16_t *)buf, bytes / 4u);
    source->position += bytes;
    *len = bytes;
    return 0;
}

/* Seek: to a byte of the PCM, i.e. a sample; the new position goes back in
 * *offset (whence 1 with 0 is how Apple asks where a file is). */
static int wrapper_seek(struct cfw_flac_source *source, int64_t *offset, int whence)
{
    int64_t target = *offset;
    if (whence == 1)
        target += (int64_t)source->position;
    else if (whence == 2)
        target += (int64_t)source->pcm_bytes;
    if (target < 0)
        target = 0;
    if ((uint64_t)target > source->pcm_bytes)
        target = (int64_t)source->pcm_bytes;
    uint64_t position = (uint64_t)target & ~(uint64_t)3;
    if (position != source->position) {
        if (!source->decoder)
            return 1;
        if (position < source->pcm_bytes && seek_sample(source, position / 4u) != SOURCE_OK)
            return 1;
        source->position = position;
    }
    *offset = (int64_t)source->position;
    return 0;
}

static void wrapper_close(struct cfw_flac_source *source)
{
    MEDIA_CALL(source->file, SLOT_CLOSE, void (*)(void *))(source->file);
}

static void wrapper_release(struct cfw_flac_source *source)
{
    release_buffers(source);
    MEDIA_CALL(source->file, SLOT_RELEASE, void (*)(void *))(source->file);
    mem_delete(source);
}

static uint32_t wrapper_block(struct cfw_flac_source *source)
{
    (void)source;
    return PCM_BLOCK;
}

static uint64_t wrapper_size(struct cfw_flac_source *source)
{
    return source->pcm_bytes;
}

#define FORWARD(slot) void cfw_flac_forward_##slot(void)
FORWARD(1); FORWARD(3); FORWARD(5); FORWARD(6); FORWARD(8); FORWARD(10); FORWARD(11);
FORWARD(13); FORWARD(15); FORWARD(16); FORWARD(17); FORWARD(18); FORWARD(19); FORWARD(20);
FORWARD(21); FORWARD(22); FORWARD(23);
#define F(slot) (const void *)cfw_flac_forward_##slot

static const void *const wrapper_vtable[SLOTS] = {
    [SLOT_OPEN] = (const void *)wrapper_open,       [1] = F(1),
    [SLOT_READ] = (const void *)wrapper_read,       [3] = F(3),
    [SLOT_SEEK] = (const void *)wrapper_seek,       [5] = F(5), [6] = F(6),
    [SLOT_CLOSE] = (const void *)wrapper_close,     [8] = F(8),
    [SLOT_RELEASE] = (const void *)wrapper_release, [10] = F(10), [11] = F(11),
    [SLOT_BLOCK] = (const void *)wrapper_block,     [13] = F(13),
    [SLOT_SIZE] = (const void *)wrapper_size,       [15] = F(15), [16] = F(16), [17] = F(17),
    [18] = F(18), [19] = F(19), [20] = F(20), [21] = F(21), [22] = F(22), [23] = F(23),
};

/* --- the payload's calls (flac_api.h) ------------------------------------- */

/* ".flac" at the end of a UTF-16LE path, read bytewise (FSbuf's path sits at
 * an odd address). */
static int is_flac(const void *path)
{
    const uint8_t *bytes = path;
    uint32_t units = 0;
    if (!bytes)
        return 0;
    while ((bytes[2 * units] | bytes[2 * units + 1]) && units < 0x400)
        units++;
    if (units < 5)
        return 0;
    static const char ext[5] = { '.', 'f', 'l', 'a', 'c' };
    const uint8_t *at = bytes + 2 * (units - 5);
    for (int i = 0; i < 5; i++) {
        uint8_t c = at[2 * i];
        if (at[2 * i + 1] != 0)
            return 0;
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c != (uint8_t)ext[i])
            return 0;
    }
    return 1;
}

typedef int (*mediafs_open_fn)(void *, void *, const void *, int, void **);

static int open_file(void *fs, void *volume, const void *path, int mode, void **file)
{
    *file = 0;
    int result = OSOS_CALL(OSOS_MEDIAFS_OPEN, mediafs_open_fn)(fs, volume, path, mode, file);
    if (result == 0 && !*file)
        result = MEDIA_END;
    return result;
}

/* The track's info from STREAMINFO, as Apple's WAV filler gives it
 * (TrackInfo_FillWav 0x0c4c7c): 16-bit stereo LPCM, codec 1. */
static int fill_info(void *volume, const void *path, void *info)
{
    void *fs = OSOS_CALL(OSOS_MEDIAFS_INSTANCE, void *(*)(void))();
    struct cfw_flac_source probe_source;
    zero(&probe_source, sizeof probe_source);
    if (open_file(fs, volume, path, MEDIA_MODE_READ, &probe_source.file) != 0)
        return -1;
    void *file = probe_source.file;
    int good = MEDIA_CALL(file, SLOT_OPEN, int (*)(void *))(file) == 0 &&
               parse_header(&probe_source);
    MEDIA_CALL(file, SLOT_RELEASE, void (*)(void *))(file);
    if (!good)
        return -1;
    uint32_t rate = probe_source.info.rate;
    uint32_t *words = info;
    uint8_t *bytes = info;
    words[0] = rate * 32u;                                    /* +0x00 bit rate */
    words[1] = rate;                                          /* +0x04 */
    words[2] = (uint32_t)(probe_source.info.total / rate);    /* +0x08 seconds */
    bytes[0x0c] = 2;                                          /* channels */
    bytes[0x0d] = 16;                                         /* bits */
    words[4] = 0;                                             /* +0x10 data start */
    words[5] = (uint32_t)(probe_source.info.total * 4u);      /* +0x14 data length */
    bytes[0x18] = CFW_FLAC_AUDIO_TYPE;                        /* codec: PCM */
    if (words[7])                                             /* +0x1c extra */
        bytes[0x2c] = 1;                                      /* little-endian: no swap */
    return 0;
}

/* FSbuf's open: Apple's file in our wrapper, opened (slot 0) by FSbuf next. */
static int open_wrapped(void *fs, void *volume, const void *path, int mode, void **out)
{
    void *file;
    int result = open_file(fs, volume, path, mode, &file);
    if (result != 0)
        return result;
    struct cfw_flac_source *source = mem_new(sizeof *source);
    if (!source) {
        MEDIA_CALL(file, SLOT_RELEASE, void (*)(void *))(file);
        *out = 0;
        return MEDIA_END;
    }
    zero(source, sizeof *source);
    source->vtable = wrapper_vtable;
    source->file = file;
    *out = source;
    return 0;
}

const struct cfw_flac_media_api cfw_flac_media = {
    .is_flac = is_flac,
    .fill_info = fill_info,
    .open = open_wrapped,
};
