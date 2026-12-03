/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A stand-in for Apple's buffered file stream and OSOS's allocator (src/formats/osos_stream.h), for the host drivers of
 * the audio sources: a stdio file whose reads may come back short and that checks what a large read needs. */
#ifndef TESTS_HOST_FAKE_STREAM_H
#define TESTS_HOST_FAKE_STREAM_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osos_stream.h"

struct fake_stream {
    struct osos_stream base;
    FILE *file;
    char path[256];
};

static void fake_destroy(struct osos_stream *stream)
{
    free(stream);
}

static int fake_open(struct osos_stream *stream)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    fake->file = fopen(fake->path, "rb");
    return fake->file ? 0 : 3;
}

static int fake_close(struct osos_stream *stream)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    if (fake->file)
        fclose(fake->file);
    fake->file = NULL;
    return 0;
}

static int32_t fake_read(struct osos_stream *stream, void *buf, uint32_t len, int mode)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    if (mode != 2)
        abort();
    /* Large reads may be DMA'd into buf: it must sit at its file offset modulo a cache line. */
    if (len >= 0x200 && ((uintptr_t)buf - (uintptr_t)ftell(fake->file)) % 64 != 0) {
        printf("misaligned read: buf %p at file offset %ld\n", buf, ftell(fake->file));
        exit(1);
    }
    static uint32_t seed = 12345;       /* Apple's stream may return less than asked */
    seed = seed * 1103515245u + 12345u;
    if ((seed >> 16) % 7 == 0 && len > 1)
        len = 1 + (seed >> 8) % (len - 1);
    return (int32_t)fread(buf, 1, len, fake->file);
}

static unsigned stream_seeks;     /* the file stream's seeks (a seek's disk cost), shown per Seek on stderr */

static int fake_seek(struct osos_stream *stream, int64_t offset, int whence)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    stream_seeks++;
    long size;
    if (whence != 0 || fseek(fake->file, 0, SEEK_END) != 0 || (size = ftell(fake->file)) < 0 || offset < 0 || offset > size)
        return 3;                                /* (OSOS's stream refuses a place past the end, the device shows) */
    return fseek(fake->file, (long)offset, SEEK_SET) == 0 ? 0 : 3;
}

static uint32_t fake_size(struct osos_stream *stream)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    long at = ftell(fake->file);
    fseek(fake->file, 0, SEEK_END);
    long size = ftell(fake->file);
    fseek(fake->file, at, SEEK_SET);
    return (uint32_t)size;
}

static const struct osos_stream_vtable fake_vtable = {
    NULL, fake_destroy, fake_open, fake_close, fake_read, fake_seek, fake_size,
};

void *cfw_osos_new(uint32_t size)
{
    void *memory = malloc(size);
    memset(memory, 0xa5, size); /* operator new does not zero */
    return memory;
}

void cfw_osos_delete(void *object)
{
    free(object);
}

struct osos_stream *cfw_osos_file_stream(void *memory, const char *path)
{
    free(memory);
    struct fake_stream *fake = calloc(1, sizeof *fake);
    fake->base.vtable = &fake_vtable;
    snprintf(fake->path, sizeof fake->path, "%s", path);
    return &fake->base;
}

#endif
