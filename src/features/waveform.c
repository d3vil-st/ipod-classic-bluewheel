/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar: Now Playing's position bar drawn as the playing track's waveform from the iPod's WaveformDB
 * (waveform.h), one mirrored column per screen column, from the stock bar's own images: the fill up to the playhead, the
 * unfilled bar after it; seeking fades it and adds the stock knob. Other tracks keep the stock bar.
 *
 * The database is read the way Apple reads artwork: on OSOS's artwork task, when it wakes for a track change, before
 * its own queue. The index stays in RAM until its header changes (a sync); the playing track's waveform and its
 * neighbours' in the play queue go into a small cache, by iTunesDB id, which the bar matches the playing track on.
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

int cfw_wavedb_index(const struct cfw_wavedb_head *head, const uint8_t *data, struct cfw_wavedb_entry *entries)
{
    uint32_t records = head->header + head->entries * head->entry_size;
    for (uint32_t i = 0; i < head->entries; i++, data += head->entry_size) {
        entries[i].dbid = (uint64_t)read_u32(data) | (uint64_t)read_u32(data + 4) << 32;
        entries[i].offset = read_u32(data + 8);
        entries[i].size = read_u16(data + 12);
        if (entries[i].offset < records || entries[i].size < CFW_WAVE_HEADER + 1 ||
            entries[i].size > CFW_WAVE_HEADER + CFW_WAVE_MAX_BARS || entries[i].offset > head->total ||
            entries[i].size > head->total - entries[i].offset)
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
#include "../formats/osos_stream.h"

#define FIELD(type, object, offset) (*(type *)((uint8_t *)(object) + (offset)))

/* The bar's geometry (sites.h): the element is LIFT rows higher and taller than stock. */
#define STOCK_HEIGHT 28
#define LIFT         6
#define CENTRE       12   /* column x spans rows CENTRE - v .. CENTRE + v - 1 */
#define HALF         12

#define CACHE_SLOTS  16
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
    uint64_t handled;         /* the playing track the artwork task last loaded for */
    uint64_t requested;       /* the playing track the bar last woke the artwork task for (UI task) */
    uint32_t fill_id;         /* the position bar's fill image (its ID, from the bar), for the scrubbing bar (UI task) */
    void *fill_image;
    /* the WaveformDB's index as last read: its header's size and generation tell a new one (after a sync) */
    uint32_t loaded, total, generation;
    uint32_t entry_count;
    struct cfw_wavedb_entry *entries;   /* OSOS heap */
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
    for (unsigned i = 0; i < CACHE_SLOTS; i++)
        cache.slots[i].full = 0;
}

/* The open database's index in RAM, read again when its header says it changed; 0 without a usable one. */
static int load_index(struct osos_stream *stream)
{
    uint8_t first[CFW_WAVEDB_HEAD_BYTES];
    struct cfw_wavedb_head head;
    int ok = read_exact(stream, first, sizeof first) && cfw_wavedb_head(first, sizeof first, &head) == 0;
    if (ok && cache.loaded && head.total == cache.total && head.generation == cache.generation)
        return 1;
    /* new or changed: read its index, and let every cached waveform go */
    forget_database();
    uint32_t bytes = head.entries * head.entry_size;
    uint8_t *data = ok ? cfw_osos_new(bytes ? bytes : 4) : 0;
    struct cfw_wavedb_entry *entries = ok ? cfw_osos_new(head.entries ? head.entries * sizeof *entries : 4) : 0;
    if (data && entries && stream->vtable->seek(stream, head.header, 0) == 0 && read_exact(stream, data, bytes) &&
        cfw_wavedb_index(&head, data, entries) == 0) {
        cache.entries = entries, cache.entry_count = head.entries;
        cache.total = head.total, cache.generation = head.generation, cache.loaded = 1;
    } else if (entries) {
        cfw_osos_delete(entries);
    }
    if (data)
        cfw_osos_delete(data);
    return cache.loaded;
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

/* A track's waveform from the open database into the cache, unless it is there or the database has none. */
static void load_track(struct osos_stream *stream, uint64_t dbid)
{
    if (!dbid || slot_for(dbid))
        return;
    for (uint32_t i = 0; i < cache.entry_count; i++) {
        const struct cfw_wavedb_entry *entry = &cache.entries[i];
        if (entry->dbid != dbid)
            continue;
        struct slot *slot = &cache.slots[cache.next % CACHE_SLOTS];
        cache.next = (cache.next + 1) % CACHE_SLOTS;
        /* Readers (the UI task) check `full` and the dbid after they copy: `full` is 0 while the slot changes. */
        slot->full = 0;
        barrier();
        struct cfw_wave wave;
        if (stream->vtable->seek(stream, entry->offset, 0) == 0 && read_exact(stream, slot->data, entry->size) &&
            cfw_wave_parse(slot->data, entry->size, &wave) == 0) {
            slot->dbid = dbid;
            slot->size = entry->size;
            barrier();
            slot->full = 1;
        }
        return;
    }
}

/* OSOS's artwork task woke up (waveform_hooks.c): before its queue, as Apple's artwork goes, the waveforms of the playing
 * track and its neighbours in the play queue, once per track. The artwork task reads the disk then anyway, and nothing
 * here runs while a track's file opens. */
PATCH_ARM void cfw_waveform_artwork_wake(void *library)
{
    void *player = cache.live == LIVE ? osos_player_peek() : 0;
    uint64_t playing = player ? queue_dbid(player, 0) : 0;
    if (playing && playing != cache.handled) {
        struct osos_stream *stream = open_database();
        if (!stream) {
            forget_database();
        } else {
            if (load_index(stream)) {
                cache.handled = playing;
                static const signed char around[] = { 0, 1, 2, -1 };
                for (unsigned i = 0; i < sizeof around; i++)
                    load_track(stream, i ? queue_dbid(player, around[i]) : playing);
            }
            close_file(stream);
        }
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
    ((void (*)(void *))osos_method(library, OSOS_ARTWORK_WAKE_SLOT))(library);
}

/* The playing track's waveform, copied into `data`; 0 without one in the cache (the artwork task is then woken to load
 * it, once per track: a track without artwork may not wake it). UI task. */
static int playing_wave(uint8_t *data, struct cfw_wave *wave)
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
    struct slot *slot = dbid ? slot_for(dbid) : 0;
    if (!slot) {
        if (dbid && dbid != cache.requested) {
            cache.requested = dbid;
            wake_artwork_task();
        }
        return 0;
    }
    uint32_t size = slot->size;
    if (size > sizeof slot->data)
        return 0;
    for (uint32_t i = 0; i < size; i++)
        data[i] = slot->data[i];
    barrier();
    if (!slot->full || slot->dbid != dbid)
        return 0;
    return cfw_wave_parse(data, size, wave) == 0;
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

#define MAX_WIDTH 320

enum { OUTSIDE, FILL, EDGE, PLAYED };

static int inside(const uint8_t *height, int width, int x, int y)
{
    return x >= 0 && x < width && y >= CENTRE - height[x] && y < CENTRE + height[x];
}

/* What pixel (x, y) is: outside the shape, played (up to the playhead), or after it its inside or its edge (a pixel of
 * the shape next to one outside it; the playhead is no edge). */
static int pixel_kind(const uint8_t *height, int width, int played, int x, int y)
{
    if (!inside(height, width, x, y))
        return OUTSIDE;
    if (x < played)
        return PLAYED;
    if (!inside(height, width, x - 1, y) || !inside(height, width, x + 1, y) ||
        !inside(height, width, x, y - 1) || !inside(height, width, x, y + 1))
        return EDGE;
    return FILL;
}

/* One of the bar's own images (the firmware's; nothing of them is in this code), as drawn into rows. */
struct bar_image {
    void *image;
    int32_t width, rows;   /* rows of bar: the image's top half, its bottom half is the bar's reflection */
};

static int bar_image(void *image, struct bar_image *out)
{
    if (!image)
        return 0;
    int32_t bounds[4];
    OSOS_CALL(OSOS_IMAGE_GET_BOUNDS, void (*)(int32_t *, void *))(bounds, image);
    out->image = image;
    out->width = bounds[3] - bounds[1];
    out->rows = (bounds[2] - bounds[0]) / 2;
    return out->width > 0 && out->rows > 0;
}

/* View row y, columns x0..x1-1: the image's row that y stands for (the bar's rows stretched over the waveform's),
 * repeated at the image's width as the stock bar repeats it. */
static void image_row(const struct bar_image *image, uint8_t *ctx, int y, int x0, int x1)
{
    int32_t row = (y - (CENTRE - HALF)) * image->rows / (2 * HALF);
    for (int x = x0; x < x1; x += image->width) {
        int32_t columns = x1 - x < image->width ? x1 - x : image->width;
        int32_t source[4] = { row, 0, row + 1, columns };
        int32_t target[4] = { y, x, y + 1, x + columns };
        OSOS_CALL(OSOS_IMAGE_DRAW, void (*)(void *, void *, int32_t *, int32_t *, int))(image->image, ctx, source,
                                                                                      target, 0xff);
    }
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

/* 0 when the bar's images are missing (the stock bar draws then). */
static int draw_wave(void *bar, const struct cfw_wave *wave)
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
    int width = bounds[3] - bounds[1];
    if (width > MAX_WIDTH)
        width = MAX_WIDTH;
    if (width > 0) {
        /* No clearing: a new value redraws what lies under the whole bar first (the stock bar's reflection, which is
         * partly transparent, needs that too), so the columns go straight onto Now Playing's background. */
        uint8_t height[MAX_WIDTH];
        for (int x = 0; x < width; x++)
            height[x] = (uint8_t)cfw_wave_column(wave, (unsigned)x, (unsigned)width, HALF);

        int32_t value = FIELD(int32_t, bar, OSOS_BAR_VALUE);
        int32_t low = FIELD(int32_t, bar, OSOS_BAR_MIN), high = FIELD(int32_t, bar, OSOS_BAR_MAX);
        int played = 0;
        if (high > low && value > low)
            played = value >= high ? width
                                   : (int)((int64_t)(value - low) * width / (high - low));

        /* Row by row, in runs of one kind: the fill image's rows, the unfilled image's, or our outline grey */
        for (int y = CENTRE - HALF; y < CENTRE + HALF; y++) {
            for (int x = 0; x < width;) {
                int kind = pixel_kind(height, width, played, x, y), start = x;
                while (++x < width && pixel_kind(height, width, played, x, y) == kind)
                    ;
                if (kind == PLAYED)
                    image_row(&full, ctx, y, start, x);
                else if (kind == FILL)
                    image_row(&empty, ctx, y, start, x);
                else if (kind == EDGE) {
                    set_pen(ctx, OUTLINE_GREY, 0xff);
                    line(ctx, start, y, x - 1, y);
                }
            }
        }

        /* the stock chapter marks (ticks the bar's 14 rows tall), where the stock bar has them: its rows start LIFT down */
        int32_t marks[4] = { LIFT, bounds[1], bounds[2], bounds[3] };
        ((void (*)(void *, void *, int32_t *))osos_method(bar, OSOS_BAR_DRAW_CHAPTERS_SLOT))(bar, ctx, marks);

        /* seeking: the white wash over the waveform's shape, row by row, then the stock knob at the playhead */
        if (seeking) {
            ctx[0x10] = MODE_BLEND;
            set_pen(ctx, 0xff, WASH_ALPHA);
            for (int y = CENTRE - HALF; y < CENTRE + HALF; y++) {
                for (int x = 0; x < width;) {
                    int in = inside(height, width, x, y), start = x;
                    while (++x < width && inside(height, width, x, y) == in)
                        ;
                    if (in)
                        line(ctx, start, y, x - 1, y);
                }
            }
            ctx[0x10] = 0;
        }
        if (seeking)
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
    uint32_t data[(CFW_WAVE_HEADER + CFW_WAVE_MAX_BARS + 3) / 4];
    struct cfw_wave wave;
    if (playing_wave((uint8_t *)data, &wave) && draw_wave(bar, &wave))
        return;
    int32_t top = rect[0];
    rect[0] = top + LIFT;
    OSOS_CALL(OSOS_PROGRESS_BAR_DRAW, draw_fn)(bar, argument, dirty);
    rect[0] = top;
}
#endif
