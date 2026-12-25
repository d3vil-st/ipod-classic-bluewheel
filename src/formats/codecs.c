/* SPDX-License-Identifier: GPL-3.0-or-later */
/* FLAC, Opus and Vorbis among the formats the iPod tells a computer it plays:
 * SysInfoExtended's AudioCodecs (the device-info plist, SCSI INQUIRY VPD pages
 * 0xC2 on), which a sync tool can read to know what it need not convert. They
 * are there as long as this feature is, as a plugin while it is loaded.
 *
 * The entries are like Apple's own. FLAC's depths say what AppleLossless's
 * do: up to 24 bits are read, and 16 come out.
 *
 * DeviceInfo_BuildPlist writes the text into one block of 0x3500 bytes, and
 * 2.0.4's own is some 13,200 of them already. For a longer one OSOS has code
 * that measures it, takes a bigger block and writes it again, but that code
 * frees the new block at once and goes on writing to it. So the text must
 * never get there: before the entries go in, it moves to a block as long as
 * the pages can carry. */
#include <stdint.h>
#include "bindings.h"
#include "osos.h"
#include "patch.h"
#include "sites.h"

#if defined(OSOS_SYSINFO_CODECS_CLOSE_CALL)
/* The device info as it begins: its block, then the writer that fills it. */
struct plist_writer {
    void *methods;
    char *text;
    uint32_t size, used;
    uint32_t missing; /* what did not fit */
};
struct device_info {
    uint8_t owned; /* the block is the device info's to free */
    char *text;
    uint32_t size;
    struct plist_writer writer;
};

/* 62 pages (0xC2..0xFF) of 248 bytes are 15,376; OSOS refuses from there on. */
#define PLIST_ROOM 15360u

OSOS_NATIVE(void, plist_open, OSOS_PLIST_OPEN_DICT, struct plist_writer *, const char *key, int depth);
OSOS_NATIVE(void, plist_bool, OSOS_PLIST_ADD_BOOL, struct plist_writer *, const char *key, int value,
            int depth);
OSOS_NATIVE(void, plist_number, OSOS_PLIST_ADD_INTEGER, struct plist_writer *, const char *key,
            int value, int depth);
OSOS_NATIVE(void, plist_close, OSOS_PLIST_CLOSE_DICT, struct plist_writer *, int depth);
OSOS_NATIVE(char *, block_new, OSOS_BLOCK_NEW, uint32_t bytes);
OSOS_NATIVE(void, block_delete, OSOS_BLOCK_DELETE, char *block);

/* The text in a block of PLIST_ROOM, which the device info then keeps; 0 when
 * it can't be. */
static int make_room(struct plist_writer *writer)
{
    struct device_info *info =
        (struct device_info *)((char *)writer - __builtin_offsetof(struct device_info, writer));
    if (writer->size >= PLIST_ROOM)
        return 1;
    if (!info->owned || info->text != writer->text || writer->missing || writer->used >= writer->size)
        return 0;
    char *old = writer->text, *block = block_new(PLIST_ROOM);
    if (!block)
        return 0;
    for (uint32_t i = 0; i < writer->used; i++)
        block[i] = old[i];
    block[writer->used] = 0;
    info->text = writer->text = block;
    info->size = writer->size = PLIST_ROOM;
    block_delete(old);
    return 1;
}

static void codec(struct plist_writer *writer, const char *name, int bits)
{
    plist_open(writer, name, 2);
    plist_bool(writer, "Mono", 1, 3);
    plist_bool(writer, "Stereo", 1, 3);
    plist_bool(writer, "Multichannel", 0, 3);
    if (bits) {
        plist_number(writer, "MaximumBitDepth", bits, 3);
        plist_number(writer, "MaximumBitDepthUntruncated", 16, 3);
    }
    plist_number(writer, "MaximumSampleRate", 48000, 3);
    plist_close(writer, 2);
}

/* In place of the call that closes AudioCodecs, after Apple's last entry. */
PATCH_ARM void cfw_formats_codecs_close(struct plist_writer *writer, int depth)
{
    if (make_room(writer)) {
        codec(writer, "FLAC", 24);
        codec(writer, "Opus", 0);
        codec(writer, "Vorbis", 0);
    }
    plist_close(writer, depth);
}
#endif
