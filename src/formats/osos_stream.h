/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the audio sources of the additional formats (source_flac.c,
 * source_ogg.c) use of OSOS, in one place so the host tests can stand in for
 * it (tests/host/fake_stream.h: CFW_HOST_TEST and these three functions).
 *
 * Apple's buffered file stream: a C++ object whose
 * vtable has delete at +4, open at +8 (0 = ok), close at +0xc,
 * read(buf, len, 2) -> bytes at +0x10, seek(int64 offset, whence 0) at +0x14
 * and size() at +0x18. */
#ifndef CFW_OSOS_STREAM_H
#define CFW_OSOS_STREAM_H

#include <stdint.h>

struct osos_stream;
struct osos_stream_vtable {
    void *slot0;
    void (*destroy)(struct osos_stream *stream); /* deleting destructor */
    int (*open)(struct osos_stream *stream);
    int (*close)(struct osos_stream *stream);
    int32_t (*read)(struct osos_stream *stream, void *buf, uint32_t len, int mode);
    int (*seek)(struct osos_stream *stream, int64_t offset, int whence);
    uint32_t (*size)(struct osos_stream *stream);
};
struct osos_stream {
    const struct osos_stream_vtable *vtable;
};

/* Apple's buffer size for the file streams its own sources open. */
#define CFW_OSOS_STREAM_BUFFER 0x400u
#define CFW_OSOS_STREAM_BYTES  0x114u

#if defined(CFW_HOST_TEST)
void *cfw_osos_new(uint32_t size);
void cfw_osos_delete(void *object);
struct osos_stream *cfw_osos_file_stream(void *memory, const char *path);
#else
#include "osos.h"
#include "bindings.h"

static inline void *cfw_osos_new(uint32_t size)
{
    return OSOS_CALL(OSOS_CPP_NEW, void *(*)(uint32_t))(size);
}

static inline void cfw_osos_delete(void *object)
{
    OSOS_CALL(OSOS_CPP_DELETE, void (*)(void *))(object);
}

static inline struct osos_stream *cfw_osos_file_stream(void *memory, const char *path)
{
    return OSOS_CALL(OSOS_FILE_STREAM_INIT,
                     struct osos_stream *(*)(void *, const char *, uint32_t, int))(
        memory, path, CFW_OSOS_STREAM_BUFFER, 1);
}
#endif

#endif
