/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar: Now Playing's position bar drawn as the playing track's waveform from the iPod's WaveformDB
 * (waveform.h), one mirrored column per screen column, from the stock bar's own images: the fill up to the playhead, the
 * unfilled bar after it; seeking fades it and adds the stock knob. Other tracks keep the stock bar.
 *
 * The database is read the way Apple reads artwork: on OSOS's artwork task, when it wakes for a track change, before
 * its own queue. The index is read once and stays in RAM until disk mode ends (a sync); the playing track's waveform
 * and its neighbours' in the play queue go into a small cache, by iTunesDB id, which the bar matches the playing track
 * on. A track change with no waveform to read doesn't touch the disk.
 *
 * Drawing: the column heights are made once per track; a frame copies the images' pixels straight into the screen's
 * when both are 32-bit ones (and blends seeking's wash itself, as OSOS would), or goes through OSOS's draw calls.
 *
 * Geometry: the bar's element starts 6 rows higher and is 6 taller than stock (sites.h), so the waveform is rows
 * 0..24 of the view (screen 201..225, centre 213); the stock bar draws 6 rows down, where it always was. */
#include "waveform.h"

static uint32_t read_u16(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static uint32_t read_u32(const uint8_t *p)
{
    return read_u16(p) | read_u16(p + 2) << 16;
}

static int tag_is(const uint8_t *p, const char *tag)
{
    return p[0] == (uint8_t)tag[0] && p[1] == (uint8_t)tag[1] && p[2] == (uint8_t)tag[2] && p[3] == (uint8_t)tag[3];
}

int cfw_wave_parse(const uint8_t *data, size_t size, struct cfw_wave *wave)
{
    if (size < CFW_WAVE_HEADER || !tag_is(data, "NTWV") || data[4] != 1)
        return -1;
    uint32_t bars = read_u16(data + 5);
    if (bars == 0 || bars > CFW_WAVE_MAX_BARS || data[7] == 0 || size != CFW_WAVE_HEADER + bars)
        return -1;
    wave->bars = (uint16_t)bars;
    wave->half = data[7];
    wave->values = data + CFW_WAVE_HEADER;
    return 0;
}

unsigned cfw_wave_column(const struct cfw_wave *wave, unsigned x, unsigned width, unsigned half_out)
{
    unsigned bars = wave->bars, value = 0;
    if (bars >= width) {
        /* the highest of the bars this column covers */
        unsigned first = x * bars / width, end = (x + 1) * bars / width;
        if (end <= first)
            end = first + 1;
        for (unsigned i = first; i < end && i < bars; i++)
            if (wave->values[i] > value)
                value = wave->values[i];
    } else {
        unsigned i = (2 * x + 1) * bars / (2 * width);
        value = wave->values[i < bars ? i : bars - 1];
    }
    unsigned half = wave->half;
    if (half != half_out)
        value = (value * half_out + half / 2) / half;
    return value < 1 ? 1 : value > half_out ? half_out : value;
}

int cfw_wavedb_head(const uint8_t *data, size_t size, struct cfw_wavedb_head *head)
{
    if (size < CFW_WAVEDB_HEAD_BYTES || !tag_is(data, "mhwd") || read_u32(data + 12) != 2)
        return -1;
    head->header = read_u32(data + 4);
    head->total = read_u32(data + 8);
    head->entries = read_u32(data + 16);
    head->entry_size = read_u32(data + 20);
    head->generation = read_u32(data + 24);
    if (head->header < CFW_WAVEDB_HEAD_BYTES || head->entry_size < CFW_WAVEDB_ENTRY_BYTES ||
        head->entry_size > 64 || head->entries > CFW_WAVEDB_MAX_ENTRIES ||
        head->total < head->header + head->entries * head->entry_size)
        return -1;
    return 0;
}

int cfw_wavedb_index(const struct cfw_wavedb_head *head, const uint8_t *data, struct cfw_wavedb_entry *entries,
                     uint32_t first, uint32_t count)
{
    uint32_t records = head->header + head->entries * head->entry_size;
    for (uint32_t i = first; i < first + count; i++, data += head->entry_size) {
        entries[i].dbid = (uint64_t)read_u32(data) | (uint64_t)read_u32(data + 4) << 32;
        entries[i].offset = read_u32(data + 8);
        entries[i].size = read_u16(data + 12);
        if (entries[i].offset < records || entries[i].size < CFW_WAVE_HEADER + 1 ||
            entries[i].size > CFW_WAVE_HEADER + CFW_WAVE_MAX_BARS || entries[i].offset > head->total ||
            entries[i].size > head->total - entries[i].offset || (i && entries[i].dbid <= entries[i - 1].dbid))
            return -1;
    }
    return 0;
}

int cfw_wave_is_music(uint32_t media_type)
{
    /* movie, podcast, audiobook, music video, TV show, ringtone, rental, iTunes extra, memo, iTunes U, book */
    const uint32_t other = 0x2u | 0x4u | 0x8u | 0x20u | 0x40u | 0x4000u | 0x8000u | 0x10000u | 0x100000u |
                           0x200000u | 0x400000u;
    return (media_type & 0x1u) && !(media_type & other);
}

#if !defined(CFW_HOST_TEST)
#include "osos.h"
#include "patch.h"
#include "sites.h"
#include "../formats/osos_stream.h"

#define FIELD(type, object, offset) (*(type *)((uint8_t *)(object) + (offset)))

/* The bar's geometry (sites.h): the element is LIFT rows higher and taller than stock. */
#define STOCK_HEIGHT 28
#define LIFT         6
#define CENTRE       12   /* column x spans rows CENTRE - v .. CENTRE + v - 1 */
#define HALF         12

#define CACHE_SLOTS  16
#define MAX_WIDTH    320
#define LIVE         0x57415645u /* 'WAVE' */

struct slot {
    volatile uint32_t full;   /* 0: empty or being written */
    uint64_t dbid;            /* the track's iTunesDB id: what the bar matches the playing track on */
    uint32_t size;
    uint8_t data[CFW_WAVE_HEADER + CFW_WAVE_MAX_BARS];
};

/* (The high section's BSS is not zeroed when the firmware starts: cfw_waveform_boot clears it.) */
static struct {
    uint32_t live;
    uint32_t next;            /* the slot the next new track takes */
    struct slot slots[CACHE_SLOTS];
    volatile uint32_t stale;  /* disk mode ended: the artwork task drops everything at its next wake */
    uint64_t handled;         /* the playing track the artwork task last loaded for */
    uint64_t requested;       /* the playing track the bar last woke the artwork task for (UI task) */
    uint32_t fill_id;         /* the position bar's fill image (its ID, from the bar), for the scrubbing bar (UI task) */
    void *fill_image;
    /* the WaveformDB's index, read once after the iPod starts or is synced; `absent`: no usable database till a sync */
    uint32_t loaded, absent;
    uint32_t entry_count;
    struct cfw_wavedb_entry *entries;   /* OSOS heap */
    volatile uint32_t epoch;  /* counts the times the database was forgotten: what was made from it is stale */
    /* the playing track's column heights, made once per track, bar width and epoch (UI task) */
    uint64_t shape_dbid;
    uint32_t shape_width, shape_epoch;
    uint8_t shape[MAX_WIDTH];
    /* seeking's wash: a channel's value under it, by its value (made at the first use) */
    uint32_t wash_ready;
    uint8_t wash[256];
} cache;

static void barrier(void)
{
    __asm__ volatile("" ::: "memory");
}

void cfw_waveform_boot(void)
{
    for (volatile uint8_t *byte = (volatile uint8_t *)&cache; byte < (volatile uint8_t *)(&cache + 1); byte++)
        *byte = 0;
    cache.live = LIVE;
}

static struct slot *slot_for(uint64_t dbid)
{
    for (unsigned i = 0; i < CACHE_SLOTS; i++)
        if (cache.slots[i].full && cache.slots[i].dbid == dbid)
            return &cache.slots[i];
    return 0;
}

/* The WaveformDB, opened by the path form OSOS's file stream takes (its tracks' paths: "/iPod_Control/Music/..."). */
static struct osos_stream *open_database(void)
{
    void *memory = cfw_osos_new(CFW_OSOS_STREAM_BYTES);
    struct osos_stream *stream = memory ? cfw_osos_file_stream(memory, "/iPod_Control/Waveforms/WaveformDB") : 0;
    if (!stream)
        return 0;
    if (stream->vtable->open(stream) != 0) {
        stream->vtable->destroy(stream);
        return 0;
    }
    return stream;
}

static void close_file(struct osos_stream *stream)
{
    stream->vtable->close(stream);
    stream->vtable->destroy(stream);
}

static int read_exact(struct osos_stream *stream, uint8_t *out, uint32_t size)
{
    while (size) {
        int32_t got = stream->vtable->read(stream, out, size, 2);
        if (got <= 0)
            return 0;
        out += got;
        size -= (uint32_t)got;
    }
    return 1;
}

static void forget_database(void)
{
    if (cache.entries)
        cfw_osos_delete(cache.entries);
    cache.entries = 0;
    cache.entry_count = 0;
    cache.loaded = 0;
    cache.absent = 0;
    cache.epoch++;
    for (unsigned i = 0; i < CACHE_SLOTS; i++)
        cache.slots[i].full = 0;
}

/* The open database's index into RAM, read a piece at a time (a large library's index is hundreds of kilobytes); 0
 * without a usable one. */
static int load_index(struct osos_stream *stream)
{
    uint8_t piece[1024];
    struct cfw_wavedb_head head;
    if (!read_exact(stream, piece, CFW_WAVEDB_HEAD_BYTES) || cfw_wavedb_head(piece, CFW_WAVEDB_HEAD_BYTES, &head) != 0)
        return 0;
    struct cfw_wavedb_entry *entries = cfw_osos_new(head.entries ? head.entries * sizeof *entries : 4);
    if (!entries)
        return 0;
    int ok = stream->vtable->seek(stream, head.header, 0) == 0;
    uint32_t each = sizeof piece / head.entry_size;
    for (uint32_t first = 0; ok && first < head.entries; first += each) {
        uint32_t count = head.entries - first < each ? head.entries - first : each;
        ok = read_exact(stream, piece, count * head.entry_size) &&
             cfw_wavedb_index(&head, piece, entries, first, count) == 0;
    }
    if (ok)
        cache.entries = entries, cache.entry_count = head.entries, cache.loaded = 1;
    else
        cfw_osos_delete(entries);
    return ok;
}

/* A track's index entry (the index is sorted by dbid), or 0. */
static const struct cfw_wavedb_entry *find_entry(uint64_t dbid)
{
    uint32_t low = 0, high = cache.entry_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        uint64_t at = cache.entries[middle].dbid;
        if (at == dbid)
            return &cache.entries[middle];
        if (at < dbid)
            low = middle + 1;
        else
            high = middle;
    }
    return 0;
}

/* A track's iTunesDB id, or 0 when it is no music (its waveform is music's only). */
static uint64_t record_dbid(const struct osos_media_item_value *item)
{
    const uint8_t *record = (const uint8_t *)item->word[2];
#if defined(OSOS_RECORD_MEDIA_TYPE_U16)
    uint32_t media_type = record ? FIELD(uint16_t, record, OSOS_RECORD_MEDIA_TYPE) : 0;
#else
    uint32_t media_type = record ? FIELD(uint32_t, record, OSOS_RECORD_MEDIA_TYPE) : 0;
#endif
    return cfw_wave_is_music(media_type) ? (uint64_t)FIELD(uint32_t, record, OSOS_RECORD_DBID) |
                                              (uint64_t)FIELD(uint32_t, record, OSOS_RECORD_DBID + 4) << 32
                                        : 0;
}

/* The play queue's track `index` places from the current one: its dbid, or 0. */
static uint64_t queue_dbid(void *player, int offset)
{
    int index = (int)FIELD(uint32_t, player, OSOS_PLAYER_INDEX) + offset;
    if (index < 0)
        return 0;
    struct osos_media_item_value item;
    void *mutex = (uint8_t *)player + OSOS_PLAYER_MUTEX;
    OSOS_CALL(OSOS_MEDIA_ITEM_INIT, void *(*)(void *, void *, int))(&item, 0, 0);
    OSOS_CALL(OSOS_PLAYER_LOCK, void (*)(void *))(mutex);
    int ok = ((int (*)(void *, int, void *))osos_method(player, OSOS_PLAYER_ITEM_AT_SLOT))(player, index, &item);
    OSOS_CALL(OSOS_PLAYER_UNLOCK, void (*)(void *))(mutex);
    return ok && osos_media_item_valid((struct osos_media_item *)&item) ? record_dbid(&item) : 0;
}

/* A track's waveform from the open database into the cache. */
static void load_track(struct osos_stream *stream, const struct cfw_wavedb_entry *entry)
{
    struct slot *slot = &cache.slots[cache.next % CACHE_SLOTS];
    cache.next = (cache.next + 1) % CACHE_SLOTS;
    /* Readers (the UI task) check `full` and the dbid after they copy: `full` is 0 while the slot changes. */
    slot->full = 0;
    barrier();
    struct cfw_wave wave;
    if (stream->vtable->seek(stream, entry->offset, 0) == 0 && read_exact(stream, slot->data, entry->size) &&
        cfw_wave_parse(slot->data, entry->size, &wave) == 0) {
        slot->dbid = entry->dbid;
        slot->size = entry->size;
        barrier();
        slot->full = 1;
    }
}

/* The waveforms of the playing track and its neighbours in the play queue that aren't cached. The disk is touched only
 * when one of them has a waveform to read, or for the index once after the iPod starts or is synced: a track change
 * without waveforms to load (most tracks, on most iPods) reads nothing. */
static void load_around(void *player, uint64_t playing)
{
    static const signed char around[] = { 0, 1, 2, -1 };
    uint64_t wanted[sizeof around];
    unsigned count = 0;
    for (unsigned i = 0; i < sizeof around; i++) {
        uint64_t dbid = i ? queue_dbid(player, around[i]) : playing;
        if (dbid && !slot_for(dbid) && (!cache.loaded || find_entry(dbid)))
            wanted[count++] = dbid;
    }
    if (!count || cache.absent)
        return;
    struct osos_stream *stream = open_database();
    if (stream && (cache.loaded || load_index(stream))) {
        for (unsigned i = 0; i < count; i++) {
            const struct cfw_wavedb_entry *entry = find_entry(wanted[i]);
            if (entry && !slot_for(wanted[i]))
                load_track(stream, entry);
        }
    } else {
        cache.absent = 1;   /* no file or not one we read: nothing to look for until the next sync */
    }
    if (stream)
        close_file(stream);
}

void cfw_waveform_database_changed(void)
{
    cache.stale = 1;
    cache.requested = 0;
}

#if !defined(CFW_LOAD_EXTRA)
/* Without Bluetooth, whose disk_mode.c wraps DiskMode_Exit's two calls and calls cfw_waveform_database_changed, ours
 * wrap them (waveform_hooks.c). */
PATCH_ARM int cfw_waveform_disk_mode_exit(void *a, void *b, void *c, void *d)
{
    int result = OSOS_CALL(OSOS_DISK_MODE_EXIT, int (*)(void *, void *, void *, void *))(a, b, c, d);
    cfw_waveform_database_changed();
    return result;
}
#endif

/* OSOS's artwork task woke up (waveform_hooks.c): before its queue, as Apple's artwork goes, the waveforms of the playing
 * track and its neighbours in the play queue, once per track. The artwork task reads the disk then anyway, and nothing
 * here runs while a track's file opens. */
PATCH_ARM void cfw_waveform_artwork_wake(void *library)
{
    if (cache.live == LIVE && cache.stale) {
        cache.stale = 0;
        forget_database();
        cache.handled = 0;
    }
    void *player = cache.live == LIVE ? osos_player_peek() : 0;
    uint64_t playing = player ? queue_dbid(player, 0) : 0;
    if (playing && playing != cache.handled) {
        cache.handled = playing;
        load_around(player, playing);
    }
    OSOS_CALL(OSOS_ARTWORK_PROCESS, void (*)(void *))(library);
}

/* Wake OSOS's artwork task, starting it first if nothing has asked for artwork yet: what an artwork request does. */
static void wake_artwork_task(void)
{
    void *manager = OSOS_CALL(OSOS_ARTWORK_MANAGER, void *(*)(void))();
    void *library = manager ? OSOS_CALL(OSOS_ARTWORK_LIBRARY, void *(*)(void *, int))(manager, 0) : 0;
    if (!library)
        return;
    OSOS_CALL(OSOS_ARTWORK_START_TASK, void (*)(void *))(library);
    OSOS_CALL(OSOS_ARTWORK_WAKE, void (*)(void *))(library);
}

/* The playing track's column heights for a bar `width` (1..MAX_WIDTH) wide, made from its waveform once per track and
 * width; 0 without one in the cache (the artwork task is then woken to load it, once per track: a track without
 * artwork may not wake it). UI task. */
static const uint8_t *playing_shape(unsigned width)
{
    if (cache.live != LIVE)
        return 0;
    void *player = osos_player_peek();
    if (!player)
        return 0;
    struct osos_media_item_value item;
    if (!osos_player_current_item(player, &item))
        return 0;
    uint64_t dbid = record_dbid(&item);
    if (!dbid)
        return 0;
    uint32_t epoch = cache.epoch;
    if (dbid == cache.shape_dbid && width == cache.shape_width && epoch == cache.shape_epoch)
        return cache.shape;
    struct slot *slot = slot_for(dbid);
    if (!slot) {
        if (dbid != cache.requested) {
            cache.requested = dbid;
            wake_artwork_task();
        }
        return 0;
    }
    uint32_t data[(CFW_WAVE_HEADER + CFW_WAVE_MAX_BARS + 3) / 4];
    uint8_t *bytes = (uint8_t *)data;
    uint32_t size = slot->size;
    if (size > sizeof slot->data)
        return 0;
    for (uint32_t i = 0; i < size; i++)
        bytes[i] = slot->data[i];
    barrier();
    struct cfw_wave wave;
    if (!slot->full || slot->dbid != dbid || cfw_wave_parse(bytes, size, &wave) != 0)
        return 0;
    for (unsigned x = 0; x < width; x++)
        cache.shape[x] = (uint8_t)cfw_wave_column(&wave, x, width, HALF);
    cache.shape_width = width;
    cache.shape_epoch = epoch;
    cache.shape_dbid = dbid;
    return cache.shape;
}

/* Seeking fades the waveform to 45 % (a white wash at the rest over its shape), so the knob and the mode stand out. The
 * image draw takes an alpha but doesn't blend with it (below 0xff nothing showed); a line in the blend mode does. */
#define WASH_ALPHA 140   /* 55 % white */
#define MODE_BLEND 0x22
/* The outline of the waveform after the playhead: our grey, between the stock bar's lighter and darker edges. */
#define OUTLINE_GREY 200

static void set_pen(uint8_t *context, uint8_t grey, uint8_t alpha)
{
    context[0x11] = grey;
    context[0x12] = grey;
    context[0x13] = grey;
    context[0x14] = alpha;
}

static void line(uint8_t *context, int x0, int y0, int x1, int y1)
{
    OSOS_CALL(OSOS_GFX_DRAW_LINE, void (*)(void *, int, int, int, int))(context, x0, y0, x1, y1);
}

enum { OUTSIDE, FILL, EDGE, PLAYED };

/* How far row y is from the centre line, in rows: column x covers it when its height is at least this. */
static int row_reach(int y)
{
    return y < CENTRE ? CENTRE - y : y - CENTRE + 1;
}

/* What pixel x of a row `reach` from the centre is: outside the shape, played (up to the playhead), or after it its
 * inside or its edge (a pixel of the shape next to one outside it; the playhead is no edge). */
static inline int pixel_kind(const uint8_t *height, int width, int played, int x, int reach)
{
    if (height[x] < reach)
        return OUTSIDE;
    if (x < played)
        return PLAYED;
    if (height[x] == reach || x == 0 || height[x - 1] < reach || x == width - 1 || height[x + 1] < reach)
        return EDGE;
    return FILL;
}

/* OSOS's pixmap, as its blits use it: the pixels, a row's bytes, and the rows and columns it holds (a rect's row r and
 * column c are at base + (top + r) * stride + (left + c) * pixel). */
struct pixmap {
    uint8_t *base;
    int32_t stride, bits, shift;
    uint16_t format, unused;
    int32_t top, left, bottom, right;
};
#define FORMAT_8888 0x1888u   /* 32 bits: alpha, red, green, blue from the top byte down */

static struct pixmap *context_pixmap(const void *context)
{
    uint8_t *surface = FIELD(uint8_t *, context, 0x1c);
    return surface ? (struct pixmap *)(surface + 4) : 0;
}

static int is_8888(const struct pixmap *pixmap)
{
    return pixmap && pixmap->base && pixmap->bits == 32 && pixmap->format == FORMAT_8888;
}

/* One of the bar's own images (the firmware's; nothing of them is in this code), as drawn into rows. */
struct bar_image {
    void *image;
    int32_t width, rows;      /* rows of bar: the image's top half, its bottom half is the bar's reflection */
    /* its pixels, when we can copy them ourselves: 32-bit ones, or (the stock images) bytes that index a palette of
     * 32-bit colours; neither set otherwise */
    const uint32_t *pixels, *palette;
    const uint8_t *indices;
    int32_t stride;
};
#define DIRECT_IMAGE_WIDTH 64   /* the widest image the direct drawing takes (the stock ones are 16) */

static int bar_image(void *image, struct bar_image *out)
{
    if (!image)
        return 0;
    int32_t bounds[4];
    OSOS_CALL(OSOS_IMAGE_GET_BOUNDS, void (*)(int32_t *, void *))(bounds, image);
    out->image = image;
    out->width = bounds[3] - bounds[1];
    out->rows = (bounds[2] - bounds[0]) / 2;
    out->pixels = out->palette = 0;
    out->indices = 0;
    if (out->width <= 0 || out->rows <= 0)
        return 0;
    /* What OSOS's image draw does first: the image's pixels loaded, into the context it draws them from. */
    OSOS_CALL(OSOS_IMAGE_LOAD, void (*)(void *))(image);
    const int32_t *context = FIELD(uint8_t, image, OSOS_IMAGE_LOADED) ? FIELD(const int32_t *, image, OSOS_IMAGE_CONTEXT) : 0;
    const struct pixmap *pixmap = context ? context_pixmap(context) : 0;
    if (!pixmap || !pixmap->base || out->width > DIRECT_IMAGE_WIDTH)
        return 1;
    int32_t row = pixmap->top + context[0xc], column = pixmap->left + context[0xb];
    if (row < pixmap->top || column < pixmap->left || row + out->rows > pixmap->bottom ||
        column + out->width > pixmap->right)
        return 1;
    out->stride = pixmap->stride;
    if (is_8888(pixmap)) {
        out->pixels = (const uint32_t *)(pixmap->base + row * pixmap->stride) + column;
    } else if (pixmap->bits == 8) {
        /* a paletted pixmap: the number of colours, the colours, then the pixels' bytes */
        const uint32_t *head = (const uint32_t *)pixmap->base;
        if (head[0] >= 1 && head[0] <= 256) {
            out->palette = head + 1;
            out->indices = (const uint8_t *)(head + 1 + head[0]) + row * pixmap->stride + column;
        }
    }
    return 1;
}

/* The image's row that view row y stands for (the bar's rows stretched over the waveform's). */
static int32_t image_row_for(const struct bar_image *image, int y)
{
    return (y - (CENTRE - HALF)) * image->rows / (2 * HALF);
}

/* View row y, columns x0..x1-1: that image row, repeated at the image's width as the stock bar repeats it. */
static void image_row(const struct bar_image *image, uint8_t *ctx, int y, int x0, int x1)
{
    int32_t row = image_row_for(image, y);
    for (int x = x0; x < x1; x += image->width) {
        int32_t columns = x1 - x < image->width ? x1 - x : image->width;
        int32_t source[4] = { row, 0, row + 1, columns };
        int32_t target[4] = { y, x, y + 1, x + columns };
        OSOS_CALL(OSOS_IMAGE_DRAW, void (*)(void *, void *, int32_t *, int32_t *, int))(image->image, ctx, source,
                                                                                      target, 0xff);
    }
}

/* The waveform through OSOS's draw calls: row by row, in runs of one kind, the fill image's rows, the unfilled
 * image's, or our outline grey. Any pixel format; several hundred calls a frame. */
static void rows_by_calls(uint8_t *ctx, const uint8_t *height, int width, int played, const struct bar_image *empty,
                          const struct bar_image *full)
{
    for (int y = CENTRE - HALF; y < CENTRE + HALF; y++) {
        int reach = row_reach(y);
        for (int x = 0; x < width;) {
            int kind = pixel_kind(height, width, played, x, reach), start = x;
            while (++x < width && pixel_kind(height, width, played, x, reach) == kind)
                ;
            if (kind == PLAYED)
                image_row(full, ctx, y, start, x);
            else if (kind == FILL)
                image_row(empty, ctx, y, start, x);
            else if (kind == EDGE) {
                set_pen(ctx, OUTLINE_GREY, 0xff);
                line(ctx, start, y, x - 1, y);
            }
        }
    }
}

/* Seeking's white wash over the waveform's shape through OSOS's blended lines. */
static void wash_by_calls(uint8_t *ctx, const uint8_t *height, int width)
{
    ctx[0x10] = MODE_BLEND;
    set_pen(ctx, 0xff, WASH_ALPHA);
    for (int y = CENTRE - HALF; y < CENTRE + HALF; y++) {
        int reach = row_reach(y);
        for (int x = 0; x < width;) {
            int in = height[x] >= reach, start = x;
            while (++x < width && (height[x] >= reach) == in)
                ;
            if (in)
                line(ctx, start, y, x - 1, y);
        }
    }
    ctx[0x10] = 0;
}

/* The same two, written straight into the screen's pixels when they and the images' are 32-bit: what OSOS's calls
 * above put there (a copy of the image's pixels; its blend of the pen over a pixel), without a call per run and its
 * per-pixel conversions. */
struct canvas {
    struct pixmap *pixmap;
    uint32_t *origin;         /* the view's row 0, column 0 */
    int32_t stride;
    int32_t x0, x1, y0, y1;   /* what of the view may be drawn: the context's clip, inside the pixmap */
    int32_t area[4];          /* the same in the pixmap's rows and columns, for its begin and end calls */
    int empty;                /* nothing of the bar is inside the clip */
};

static int canvas_open(uint8_t *ctx, int width, struct canvas *canvas)
{
    struct pixmap *pixmap = context_pixmap(ctx);
    if (!is_8888(pixmap))
        return 0;
    const int32_t *context = (const int32_t *)ctx, *clip = context + 0xd;
    int32_t left = context[0xb], top = context[0xc];   /* the view in the pixmap */
    int32_t x0 = 0, x1 = width, y0 = CENTRE - HALF, y1 = CENTRE + HALF;
    if (x0 < clip[1] - left)
        x0 = clip[1] - left;
    if (x1 > clip[3] - left)
        x1 = clip[3] - left;
    if (y0 < clip[0] - top)
        y0 = clip[0] - top;
    if (y1 > clip[2] - top)
        y1 = clip[2] - top;
    if (x0 < -left)
        x0 = -left;
    if (y0 < -top)
        y0 = -top;
    if (x1 > pixmap->right - pixmap->left - left)
        x1 = pixmap->right - pixmap->left - left;
    if (y1 > pixmap->bottom - pixmap->top - top)
        y1 = pixmap->bottom - pixmap->top - top;
    canvas->pixmap = pixmap;
    canvas->stride = pixmap->stride;
    canvas->origin = (uint32_t *)(pixmap->base + (pixmap->top + top) * pixmap->stride) + pixmap->left + left;
    if (x1 < x0)
        x1 = x0;
    if (y1 < y0)
        y1 = y0;
    canvas->x0 = x0, canvas->x1 = x1, canvas->y0 = y0, canvas->y1 = y1;
    canvas->empty = x0 == x1 || y0 == y1;
    canvas->area[0] = pixmap->top + top + y0, canvas->area[1] = pixmap->left + left + x0;
    canvas->area[2] = pixmap->top + top + y1, canvas->area[3] = pixmap->left + left + x1;
    return 1;
}

/* Around our writes, as OSOS's own draws do around theirs: the pixmap's watchers told, the area marked changed. */
static void canvas_begin(struct canvas *canvas)
{
    if (canvas->empty)
        return;
    OSOS_CALL(OSOS_PIXMAP_BEGIN, void (*)(void *, int32_t *))(canvas->pixmap, canvas->area);
}

static void canvas_end(struct canvas *canvas)
{
    if (canvas->empty)
        return;
    OSOS_CALL(OSOS_PIXMAP_END, void (*)(void *, int32_t *))(canvas->pixmap, canvas->area);
}

static uint32_t *canvas_row(const struct canvas *canvas, int y)
{
    return (uint32_t *)((uint8_t *)canvas->origin + y * canvas->stride);
}

static int image_direct(const struct bar_image *image)
{
    return image->pixels || image->indices;
}

static void image_pixels(const struct bar_image *image, int32_t row, uint32_t *out);

/* Every pixel of the image's bar rows opaque. */
static int image_opaque(const struct bar_image *image)
{
    uint32_t pixels[DIRECT_IMAGE_WIDTH];
    for (int32_t row = 0; row < image->rows; row++) {
        image_pixels(image, row, pixels);
        for (int32_t x = 0; x < image->width; x++)
            if (pixels[x] >> 24 != 0xff)
                return 0;
    }
    return 1;
}

/* The direct drawing's loops run for every pixel of the bar on every frame: ARM code, optimised for speed. */
#define HOT __attribute__((target("arm"), optimize("O2")))

/* An image's row as 32-bit pixels. */
HOT static void image_pixels(const struct bar_image *image, int32_t row, uint32_t *out)
{
    if (image->pixels) {
        const uint32_t *from = (const uint32_t *)((const uint8_t *)image->pixels + row * image->stride);
        for (int32_t x = 0; x < image->width; x++)
            out[x] = from[x];
    } else {
        const uint8_t *from = image->indices + row * image->stride;
        for (int32_t x = 0; x < image->width; x++)
            out[x] = image->palette[from[x]];
    }
}

HOT static void rows_direct(const struct canvas *canvas, const uint8_t *height, int width, int played,
                        const struct bar_image *empty, const struct bar_image *full)
{
    const uint32_t grey = 0xff000000u | OUTLINE_GREY << 16 | OUTLINE_GREY << 8 | OUTLINE_GREY;
    for (int y = canvas->y0; y < canvas->y1; y++) {
        int reach = row_reach(y);
        uint32_t *out = canvas_row(canvas, y);
        uint32_t full_row[DIRECT_IMAGE_WIDTH], empty_row[DIRECT_IMAGE_WIDTH];
        image_pixels(full, image_row_for(full, y), full_row);
        image_pixels(empty, image_row_for(empty, y), empty_row);
        int previous = OUTSIDE;
        int32_t column = 0;   /* in the image: each run starts at its first column, as the calls draw it */
        for (int x = 0; x < width; x++) {
            int kind = pixel_kind(height, width, played, x, reach);
            if (kind != previous)
                column = 0, previous = kind;
            if (kind == OUTSIDE)
                continue;
            const struct bar_image *image = kind == PLAYED ? full : empty;
            if (x >= canvas->x0 && x < canvas->x1)
                out[x] = kind == EDGE ? grey : (kind == PLAYED ? full_row : empty_row)[column];
            if (kind != EDGE && ++column == image->width)
                column = 0;
        }
    }
}

/* OSOS's blend of a pen of alpha `alpha` over a channel value of an opaque pixel (its fixed point: 0..255 widened to
 * 0..256 by adding 1 above 127, narrowed back the same way). */
static uint32_t blend_channel(uint32_t under, uint32_t pen, uint32_t alpha)
{
    int32_t a = (int32_t)((256u * (alpha + (alpha > 127))) >> 8);
    int32_t u = (int32_t)(under + (under > 127)), s = (int32_t)(pen + (pen > 127));
    int32_t v = u + ((a * (s - u)) >> 8);
    return (uint32_t)(v - (v > 127)) & 0xff;
}

HOT static void wash_direct(const struct canvas *canvas, const uint8_t *height)
{
    if (!cache.wash_ready) {
        for (uint32_t i = 0; i < 256; i++)
            cache.wash[i] = (uint8_t)blend_channel(i, 0xff, WASH_ALPHA);
        cache.wash_ready = 1;
    }
    for (int y = canvas->y0; y < canvas->y1; y++) {
        int reach = row_reach(y);
        uint32_t *out = canvas_row(canvas, y);
        for (int x = canvas->x0; x < canvas->x1; x++) {
            if (height[x] < reach)
                continue;
            uint32_t pixel = out[x];
            out[x] = 0xff000000u | (uint32_t)cache.wash[pixel >> 16 & 0xff] << 16 |
                     (uint32_t)cache.wash[pixel >> 8 & 0xff] << 8 | cache.wash[pixel & 0xff];
        }
    }
}

/* Every pixel of the shape in the canvas opaque: what wash_direct's blend takes for granted (the bar's images are;
 * OSOS blends a pixel with alpha another way). */
HOT static int shape_opaque(const struct canvas *canvas, const uint8_t *height)
{
    for (int y = canvas->y0; y < canvas->y1; y++) {
        int reach = row_reach(y);
        const uint32_t *row = canvas_row(canvas, y);
        for (int x = canvas->x0; x < canvas->x1; x++)
            if (height[x] >= reach && row[x] >> 24 != 0xff)
                return 0;
    }
    return 1;
}

/* The knob's rows the bar draws; the rest of its image is its reflection. */
#define KNOB_ROWS 14

static void draw_knob(void *bar, uint8_t *ctx, int x)
{
    void *knob = FIELD(void *, bar, OSOS_BAR_KNOB_IMAGE);
    if (!knob)
        return;
    int32_t source[4];
    OSOS_CALL(OSOS_IMAGE_GET_BOUNDS, void (*)(int32_t *, void *))(source, knob);
    int32_t rows = source[2] - source[0], columns = source[3] - source[1];
    if (rows > KNOB_ROWS) {
        rows = KNOB_ROWS;
        source[2] = source[0] + rows;
    }
    /* centred on the playhead and on the waveform's centre line */
    int32_t target[4] = { CENTRE - rows / 2, x - columns / 2, CENTRE - rows / 2 + rows, x - columns / 2 + columns };
    ctx[0x10] = 1; /* the transfer mode the stock bar draws its knob in */
    OSOS_CALL(OSOS_IMAGE_DRAW, void (*)(void *, void *, int32_t *, int32_t *, int))(knob, ctx, source, target,
                                                                                  0xff);
}

/* The fill image for the played part. The scrubbing bar has none (its six images are all the unfilled bar's: stock
 * scrubbing is grey with the knob), so it gets one image of ours, made once from the ID the position bar showed. */
static void *fill_image(void *bar, int seeking)
{
    if (!seeking) {
        cache.fill_id = FIELD(uint32_t, bar, OSOS_BAR_FULL_IMAGE_ID);
        return FIELD(void *, bar, OSOS_BAR_FULL_IMAGE);
    }
    if (!cache.fill_image && cache.fill_id) {
        void *image = cfw_osos_new(OSOS_IMAGE_BYTES);
        if (image)
            cache.fill_image = OSOS_CALL(OSOS_IMAGE_CONSTRUCT, void *(*)(void *, void *, uint32_t))(
                image, FIELD(void *, bar, OSOS_BAR_PROVIDER), cache.fill_id);
    }
    return cache.fill_image ? cache.fill_image : FIELD(void *, bar, OSOS_BAR_FULL_IMAGE);
}

/* The bar from its column heights (`width` of them, the view's width); 0 when the bar's images are missing (the stock
 * bar draws then). */
static int draw_wave(void *bar, const uint8_t *height, int width)
{
    /* The bar's images, made from their IDs by the call the stock draw starts with: the unfilled bar, the fill and (the
     * scrubbing bar, the one with a knob) the knob. */
    ((void (*)(void *))osos_method(bar, OSOS_BAR_LOAD_IMAGES))(bar);
    int seeking = FIELD(uint32_t, bar, OSOS_BAR_KNOB) != 0;
    struct bar_image empty, full;
    if (!bar_image(FIELD(void *, bar, OSOS_BAR_EMPTY_IMAGE), &empty) || !bar_image(fill_image(bar, seeking), &full))
        return 0;

    uint32_t context[0x80 / 4];
    uint8_t *ctx = (uint8_t *)context;
    OSOS_CALL(OSOS_GFX_CONTEXT_INIT, void (*)(void *))(ctx);
    OSOS_CALL(OSOS_VIEW_PREPARE_CONTEXT, void (*)(void *, void *))(bar, ctx);
    uint8_t *surface = FIELD(uint8_t *, ctx, 0x1c);
    OSOS_CALL(OSOS_GFX_SURFACE_LOCK, void (*)(void *))(surface + 4);

    int32_t bounds[4];
    OSOS_CALL(OSOS_VIEW_LOCAL_BOUNDS, void (*)(void *, int32_t *))(bar, bounds);

    int32_t value = FIELD(int32_t, bar, OSOS_BAR_VALUE);
    int32_t low = FIELD(int32_t, bar, OSOS_BAR_MIN), high = FIELD(int32_t, bar, OSOS_BAR_MAX);
    int played = 0;
    if (high > low && value > low)
        played = value >= high ? width : (int)((int64_t)(value - low) * width / (high - low));

    /* No clearing: a new value redraws what lies under the whole bar first (the stock bar's reflection, which is
     * partly transparent, needs that too), so the columns go straight onto Now Playing's background. Straight into
     * the screen's pixels when they and both images' are 32-bit ones, through OSOS's calls otherwise. */
    struct canvas canvas;
    int direct = image_direct(&empty) && image_direct(&full) && canvas_open(ctx, width, &canvas);
    if (direct) {
        canvas_begin(&canvas);
        rows_direct(&canvas, height, width, played, &empty, &full);
        canvas_end(&canvas);
    } else {
        rows_by_calls(ctx, height, width, played, &empty, &full);
    }

    /* the stock chapter marks (ticks the bar's 14 rows tall), where the stock bar has them: its rows start LIFT down */
    int32_t marks[4] = { LIFT, bounds[1], bounds[2], bounds[3] };
    ((void (*)(void *, void *, int32_t *))osos_method(bar, OSOS_BAR_DRAW_CHAPTERS_SLOT))(bar, ctx, marks);

    /* seeking: the white wash over the waveform's shape, then the stock knob at the playhead */
    if (seeking) {
        /* the wash's blend is an opaque pixel's: the images' pixels are checked, the whole shape only when chapter
         * marks were drawn over it */
        int opaque = direct && image_opaque(&empty) && image_opaque(&full) &&
                     (!FIELD(uint32_t, bar, OSOS_BAR_CHAPTERS) || shape_opaque(&canvas, height));
        if (opaque) {
            canvas_begin(&canvas);
            wash_direct(&canvas, height);
            canvas_end(&canvas);
        } else {
            wash_by_calls(ctx, height, width);
        }
        draw_knob(bar, ctx, played);
    }
    OSOS_CALL(OSOS_GFX_SURFACE_UNLOCK, void (*)(void *))(surface + 4);
    return 1;
}

/* ProgressBar's draw (its vtable slot, waveform_hooks.c): Now Playing's position bars with the lifted element get the
 * waveform, or the stock bar 6 rows down; every other bar is stock. */
PATCH_ARM void cfw_waveform_bar_draw(void *bar, void *argument, const int32_t *dirty)
{
    typedef void (*draw_fn)(void *, void *, const int32_t *);
    int32_t *rect = &FIELD(int32_t, bar, OSOS_BAR_RECT);
    if (FIELD(uint32_t, bar, OSOS_BAR_PROPERTY) != OSOS_NP_POSITION_PROPERTY ||
        rect[2] - rect[0] != STOCK_HEIGHT + LIFT) {
        OSOS_CALL(OSOS_PROGRESS_BAR_DRAW, draw_fn)(bar, argument, dirty);
        return;
    }
    int32_t bounds[4];
    OSOS_CALL(OSOS_VIEW_LOCAL_BOUNDS, void (*)(void *, int32_t *))(bar, bounds);
    int width = bounds[3] - bounds[1];
    if (width > MAX_WIDTH)
        width = MAX_WIDTH;
    const uint8_t *height = width > 0 ? playing_shape((unsigned)width) : 0;
    if (height && draw_wave(bar, height, width))
        return;
    int32_t top = rect[0];
    rect[0] = top + LIFT;
    OSOS_CALL(OSOS_PROGRESS_BAR_DRAW, draw_fn)(bar, argument, dirty);
    rect[0] = top;
}
#endif
