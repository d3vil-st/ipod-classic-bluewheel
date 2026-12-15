/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar. A track whose file has a sidecar next to it, the file's whole name + ".wave" (NTWV, waveform.h;
 * written by the tools that fill the iPod), shows Now Playing's position bar as that waveform: one mirrored column per
 * screen column, in the stock bar's blue gradient up to the playhead and its unfilled grey after it, on Now Playing's own
 * background. Every other track keeps the stock bar.
 *
 * The sidecar is read where the disk already spins: the audio source factory opens every track's file (the formats'
 * factory calls cfw_waveform_note, or waveform_hooks.c puts ours on its calls). Reading it when the bar draws would wake
 * the disk at each track change. A small cache keeps the last tracks' waveforms, keyed on the file's folder and name;
 * the bar looks the playing track's file up in it (the database gives its path) and draws the stock bar on a miss.
 *
 * Geometry: the bar's element starts 6 rows higher and is 6 rows taller than stock (sites.h), so the waveform's box
 * is rows 0..24 of the view (screen rows 201..225, centre 213); the stock bar draws 6 rows down, where it always was. */
#include "waveform.h"

static uint32_t read_u16(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

int cfw_wave_parse(const uint8_t *data, size_t size, struct cfw_wave *wave)
{
    if (size < CFW_WAVE_HEADER || data[0] != 'N' || data[1] != 'T' || data[2] != 'W' || data[3] != 'V' ||
        data[4] != 1)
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
    if (value > half)
        value = half;
    if (half != half_out)
        value = (value * half_out + half / 2) / half;
    if (value < 1)
        value = 1;
    if (value > half_out)
        value = half_out;
    return value;
}

uint32_t cfw_wave_path_key(const char *path)
{
    const char *end = path;
    while (*end)
        end++;
    const char *start = end;
    unsigned separators = 0;
    while (start > path) {
        char c = start[-1];
        if ((c == '/' || c == '\\' || c == ':') && ++separators == 2)
            break;
        start--;
    }
    uint32_t hash = 2166136261u;
    for (const char *p = start; p < end; p++) {
        uint8_t c = (uint8_t)*p;
        if (c == '\\' || c == ':')
            c = '/';
        else if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        hash = (hash ^ c) * 16777619u;
    }
    return hash ? hash : 1;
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
    volatile uint32_t key;    /* 0: empty or being written */
    uint32_t size;
    uint8_t data[CFW_WAVE_HEADER + CFW_WAVE_MAX_BARS];
};

/* (The high section's BSS is not zeroed when the firmware starts: cfw_waveform_boot clears it.) */
static struct {
    uint32_t live;
    uint32_t next;            /* the slot the next new track takes */
    struct slot slots[CACHE_SLOTS];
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

static struct slot *slot_for(uint32_t key)
{
    for (unsigned i = 0; i < CACHE_SLOTS; i++)
        if (cache.slots[i].key == key)
            return &cache.slots[i];
    return 0;
}

/* `path` + ".wave" read into `out` (`room` bytes); its size, or 0 without one that fits. */
static uint32_t read_sidecar(const char *path, uint8_t *out, uint32_t room)
{
    char name[264];
    uint32_t length = 0;
    while (path[length]) {
        if (length + 6 > sizeof name)
            return 0;
        name[length] = path[length];
        length++;
    }
    static const char suffix[6] = ".wave";
    for (unsigned i = 0; i < sizeof suffix; i++)
        name[length + i] = suffix[i];

    void *memory = cfw_osos_new(CFW_OSOS_STREAM_BYTES);
    struct osos_stream *stream = memory ? cfw_osos_file_stream(memory, name) : 0;
    if (!stream)
        return 0;
    uint32_t got = 0;
    if (stream->vtable->open(stream) == 0) {
        uint32_t size = stream->vtable->size(stream);
        if (size >= CFW_WAVE_HEADER && size <= room) {
            int32_t n = stream->vtable->read(stream, out, size, 2);
            if (n == (int32_t)size)
                got = size;
        }
        stream->vtable->close(stream);
    }
    stream->vtable->destroy(stream);
    return got;
}

void cfw_waveform_note(const char *path)
{
    if (cache.live != LIVE || !path || !path[0])
        return;
    uint32_t key = cfw_wave_path_key(path);
    struct slot *slot = slot_for(key);
    if (!slot) {
        slot = &cache.slots[cache.next % CACHE_SLOTS];
        cache.next = (cache.next + 1) % CACHE_SLOTS;
    }
    /* Readers (the UI task) check the key before and after they copy: it is 0 while the slot changes. */
    slot->key = 0;
    barrier();
    struct cfw_wave wave;
    uint32_t size = read_sidecar(path, slot->data, sizeof slot->data);
    if (!size || cfw_wave_parse(slot->data, size, &wave) != 0)
        return;
    slot->size = size;
    barrier();
    slot->key = key;
}

#if !defined(CFW_FEATURE_FORMATS)
/* Without the additional formats, both calls of the factory come here (waveform_hooks.c). */
PATCH_ARM int cfw_waveform_source_factory(void *owner, const char *path, void **out)
{
    cfw_waveform_note(path);
    return OSOS_CALL(OSOS_SOURCE_FACTORY, int (*)(void *, const char *, void **))(owner, path, out);
}
#endif

/* The playing track's waveform, copied into `data`; 0 without one in the cache. UI task. */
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
    void *record = (void *)item.word[2];
    /* {u16 volume, the path}: the call clears 0x204 bytes */
    uint32_t path[0x210 / 4];
    if (!record || OSOS_CALL(OSOS_RECORD_FILE_PATH, int (*)(void *, void *))(record, path) != 0)
        return 0;
    char *text = (char *)path + 2;
    text[0x210 - 3] = 0;
    uint32_t key = cfw_wave_path_key(text);
    struct slot *slot = slot_for(key);
    if (!slot)
        return 0;
    uint32_t size = slot->size;
    if (size > sizeof slot->data)
        return 0;
    for (uint32_t i = 0; i < size; i++)
        data[i] = slot->data[i];
    barrier();
    if (slot->key != key)
        return 0;
    return cfw_wave_parse(data, size, wave) == 0;
}

/* Seeking fades the waveform to FADE % of its colour on white, so the knob and the mode stand out. */
#define FADE 45

static void set_pen(uint8_t *context, uint8_t r, uint8_t g, uint8_t b, int faded)
{
    if (faded) {
        r = (uint8_t)((r * FADE + 255 * (100 - FADE)) / 100);
        g = (uint8_t)((g * FADE + 255 * (100 - FADE)) / 100);
        b = (uint8_t)((b * FADE + 255 * (100 - FADE)) / 100);
    }
    context[0x11] = r;
    context[0x12] = g;
    context[0x13] = b;
    context[0x14] = 0xff;
}

static void line(uint8_t *context, int x0, int y0, int x1, int y1)
{
    OSOS_CALL(OSOS_GFX_DRAW_LINE, void (*)(void *, int, int, int, int))(context, x0, y0, x1, y1);
}

/* The stock bar's blue fill (NowPlaying_ProgressBar_Active_Fill_Image), its 14 rows top to bottom: the played part
 * takes it stretched over the waveform's rows. */
static const uint8_t played_rows[14][3] = {
    { 100, 131, 240 }, { 131, 157, 244 }, { 99, 132, 241 }, { 98, 132, 241 }, { 96, 132, 242 },
    { 95, 136, 242 },  { 92, 139, 243 },  { 51, 118, 243 }, { 51, 127, 247 }, { 46, 144, 253 },
    { 55, 159, 255 },  { 70, 165, 255 },  { 86, 174, 255 }, { 78, 143, 206 },
};

/* The stock bar's unfilled part (NowPlaying_ProgressBar_Active_Background_Image), its 14 rows of grey: a light gradient
 * between a 219 top row and a 186 bottom row, which (with the end caps) outline it on the white screen. The waveform's
 * outline is a grey between the two. */
static const uint8_t unplayed_rows[14] = { 219, 253, 250, 246, 242, 238, 236, 226, 223, 223, 230, 235, 229, 186 };
#define UNPLAYED_EDGE 200

#define MAX_WIDTH 320

enum { OUTSIDE, FILL, EDGE };

static int inside(const uint8_t *height, int width, int x, int y)
{
    return x >= 0 && x < width && y >= CENTRE - height[x] && y < CENTRE + height[x];
}

static int pixel_kind(const uint8_t *height, int width, int x, int y)
{
    if (!inside(height, width, x, y))
        return OUTSIDE;
    if (!inside(height, width, x - 1, y) || !inside(height, width, x + 1, y) ||
        !inside(height, width, x, y - 1) || !inside(height, width, x, y + 1))
        return EDGE;
    return FILL;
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

static void draw_wave(void *bar, const struct cfw_wave *wave)
{
    /* Seeking: the scrubbing bar, the one with a knob (its image is made by the call the stock draw starts with). */
    int seeking = FIELD(uint32_t, bar, OSOS_BAR_KNOB) != 0;
    if (seeking)
        ((void (*)(void *))osos_method(bar, OSOS_BAR_LOAD_IMAGES))(bar);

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

        /* after the playhead: the stock bar's unfilled look, row by row - its grey gradient inside and its outline
         * grey on the waveform's edge (a pixel of the shape next to one outside it; the playhead is no edge) */
        for (int y = CENTRE - HALF; y < CENTRE + HALF; y++) {
            uint8_t fill = unplayed_rows[(y - (CENTRE - HALF)) * 14 / (2 * HALF)];
            int x = played;
            while (x < width) {
                int kind = pixel_kind(height, width, x, y);
                int start = x;
                while (x < width && pixel_kind(height, width, x, y) == kind)
                    x++;
                if (kind == OUTSIDE)
                    continue;
                uint8_t grey = kind == EDGE ? UNPLAYED_EDGE : fill;
                set_pen(ctx, grey, grey, grey, seeking);
                line(ctx, start, y, x - 1, y);
            }
        }

        /* up to it: row by row in the stock bar's gradient, a line per run of columns that reach the row */
        for (int y = CENTRE - HALF; y < CENTRE + HALF; y++) {
            const uint8_t *rgb = played_rows[(y - (CENTRE - HALF)) * 14 / (2 * HALF)];
            set_pen(ctx, rgb[0], rgb[1], rgb[2], seeking);
            int x = 0;
            while (x < played) {
                while (x < played && !(y >= CENTRE - height[x] && y < CENTRE + height[x]))
                    x++;
                int start = x;
                while (x < played && y >= CENTRE - height[x] && y < CENTRE + height[x])
                    x++;
                if (x > start)
                    line(ctx, start, y, x - 1, y);
            }
        }

        /* seeking: the stock knob at the playhead, over the faded waveform */
        if (seeking)
            draw_knob(bar, ctx, played);
    }
    OSOS_CALL(OSOS_GFX_SURFACE_UNLOCK, void (*)(void *))(surface + 4);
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
    if (playing_wave((uint8_t *)data, &wave)) {
        draw_wave(bar, &wave);
        return;
    }
    int32_t top = rect[0];
    rect[0] = top + LIFT;
    OSOS_CALL(OSOS_PROGRESS_BAR_DRAW, draw_fn)(bar, argument, dirty);
    rect[0] = top;
}
#endif
