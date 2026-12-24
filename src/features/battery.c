/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Battery percent: the status bar's battery with the number in it, as iOS
 * has it, in the stock battery's colours, with a bolt on external power.
 *
 * OSOS's battery (TPowerStatusView) is a view with 31 pictures in it, of
 * which it shows two: one for the level (0..22) and one over it (23..29: a
 * bolt or a plug), 30 being none. The view is as large as what it shows. Here
 * every battery on a screen shows picture 26, which stock never does, with a
 * transparent image of the same size in it, and the view's own draw, which
 * has nothing to draw in stock, draws battery.h's picture under that. So the
 * bars' layout stays as it is, and without the plugin the pictures are
 * Apple's.
 *
 * The view asks for its pictures whenever something redraws it, on the UI
 * task, where OSOS reads the battery's voltage too. */
#include <stdint.h>
#include "battery.h"
#include "bindings.h"
#include "osos.h"
#include "patch.h"
#include "sites.h"
#include "statusbar_ui.h"

#if defined(OSOS_BATTERY_SHOW_CALL)
#define PICTURE_NONE    30u /* on battery: nothing over the level's */
#define PICTURE_BLANK   26u /* ours */
#define PICTURE_CHARGED 27u /* the plug */

typedef void (*view_fn)(void *view);

static struct battery_state battery;

/* What each battery view has drawn, to redraw one only when that changes. */
#define VIEWS 8u
static struct {
    void *view;
    uint32_t shown;
} views[VIEWS];
static uint32_t next_view;

static uint32_t shown_now(void)
{
    return battery.percent | (uint32_t)battery.external << 8 | 0x10000u;
}

/* In place of the call that shows a view's pictures, for each battery view. */
PATCH_ARM void cfw_battery_show(void *view, uint32_t level, uint32_t over)
{
    (void)level;
    int external = over != PICTURE_NONE;
    uint32_t raw = 0;
    static uint32_t last_usec, wrapped; /* the clock's microseconds go round after 71 minutes */
    uint32_t usec = osos_usec();
    if (usec < last_usec)
        wrapped += 4294967u;
    last_usec = usec;
    uint32_t now = usec / 1000u + wrapped;
    if (battery_due(&battery, external, now) &&
        OSOS_CALL(OSOS_BATTERY_READ_ADC, int (*)(uint32_t *))(&raw) == 0)
        battery_reading(&battery, raw, external, over == PICTURE_CHARGED, now,
                        OSOS_CALL(OSOS_BATTERY_THRESHOLDS, const uint16_t *(*)(void))());
    OSOS_CALL(OSOS_BATTERY_SHOW, void (*)(void *, uint32_t, uint32_t))(view, PICTURE_BLANK,
                                                                        PICTURE_NONE);
    for (uint32_t i = 0; i < VIEWS; i++)
        if (views[i].view == view && views[i].shown == shown_now())
            return;
    OSOS_CALL(OSOS_VIEW_INVALIDATE, view_fn)(view);
}
PATCH_CALL_COND(OSOS_BATTERY_SHOW_CALL, 0x1, OSOS_BATTERY_SHOW, cfw_battery_show);
PATCH_WORD(OSOS_BATTERY_PICTURE_WHITE, OSOS_BATTERY_WHITE_IMAGE, CFW_STATUSBAR_BLANK_BMAP);
PATCH_WORD(OSOS_BATTERY_PICTURE_WHITE + 8, OSOS_BATTERY_WHITE_IMAGE, CFW_STATUSBAR_BLANK_BMAP);
PATCH_WORD(OSOS_BATTERY_PICTURE_BLACK, OSOS_BATTERY_BLACK_IMAGE, CFW_STATUSBAR_BLANK_BMAP);
PATCH_WORD(OSOS_BATTERY_PICTURE_BLACK + 8, OSOS_BATTERY_BLACK_IMAGE, CFW_STATUSBAR_BLANK_BMAP);

/* OSOS's pixmap, as its blits use it (waveform.c). */
struct pixmap {
    uint8_t *base;
    int32_t stride, bits, shift;
    uint16_t format, unused;
    int32_t top, left, bottom, right;
};
#define FORMAT_8888 0x1888u

static uint32_t blend(uint32_t under, uint32_t over)
{
    uint32_t alpha = over >> 24, out = 0xff000000u;
    if (alpha == 255)
        return over;
    for (int shift = 16; shift >= 0; shift -= 8)
        out |= (((over >> shift & 0xff) * alpha + (under >> shift & 0xff) * (255 - alpha)) / 255)
               << shift;
    return out;
}

static uint32_t picture[BATTERY_HEIGHT][BATTERY_WIDTH];

/* Straight into the screen's 32-bit pixels, inside the context's clip. The
 * bar behind the battery's corner says which bar it is. */
static int draw_pixels(uint8_t *ctx)
{
    uint8_t *surface = *(uint8_t **)(ctx + 0x1c);
    struct pixmap *map = surface ? (struct pixmap *)(surface + 4) : 0;
    if (!map || !map->base || map->bits != 32 || map->format != FORMAT_8888)
        return 0;
    const int32_t *context = (const int32_t *)ctx, *clip = context + 0xd;
    int32_t left = context[0xb], top = context[0xc];
    int32_t x0 = 0, x1 = BATTERY_WIDTH, y0 = 0, y1 = BATTERY_HEIGHT;
    int32_t limit[4] = {clip[1] - left, clip[3] - left, clip[0] - top, clip[2] - top};
    int32_t edge[4] = {-left, map->right - map->left - left, -top, map->bottom - map->top - top};
    for (int i = 0; i < 2; i++) {
        const int32_t *box = i ? edge : limit;
        x0 = x0 < box[0] ? box[0] : x0;
        x1 = x1 > box[1] ? box[1] : x1;
        y0 = y0 < box[2] ? box[2] : y0;
        y1 = y1 > box[3] ? box[3] : y1;
    }
    if (x0 >= x1 || y0 >= y1)
        return 1;
    uint8_t *origin = map->base + (map->top + top) * map->stride + (map->left + left) * 4;
    uint32_t corner = *(uint32_t *)(origin + y0 * map->stride + x0 * 4);
    battery_picture(picture, battery.percent, battery.external, (corner >> 8 & 0xff) < 0x60);
    int32_t area[4] = {map->top + top + y0, map->left + left + x0, map->top + top + y1,
                       map->left + left + x1};
    OSOS_CALL(OSOS_PIXMAP_BEGIN, void (*)(void *, int32_t *))(map, area);
    for (int32_t y = y0; y < y1; y++) {
        uint32_t *row = (uint32_t *)(origin + y * map->stride);
        for (int32_t x = x0; x < x1; x++)
            if (picture[y][x])
                row[x] = blend(row[x], picture[y][x]);
    }
    OSOS_CALL(OSOS_PIXMAP_END, void (*)(void *, int32_t *))(map, area);
    return 1;
}

/* Any other pixels: through OSOS's lines, the half-transparent corners left out. */
static void draw_lines(uint8_t *ctx)
{
    battery_picture(picture, battery.percent, battery.external, 0);
    for (int y = 0; y < BATTERY_HEIGHT; y++)
        for (int x = 0, end; x < BATTERY_WIDTH; x = end + 1) {
            uint32_t pixel = picture[y][x];
            for (end = x; end + 1 < BATTERY_WIDTH && picture[y][end + 1] == pixel;)
                end++;
            if (pixel >> 24 < 200)
                continue;
            ctx[0x11] = (uint8_t)(pixel >> 16);
            ctx[0x12] = (uint8_t)(pixel >> 8);
            ctx[0x13] = (uint8_t)pixel;
            ctx[0x14] = 255;
            OSOS_CALL(OSOS_GFX_DRAW_LINE, void (*)(void *, int, int, int, int))(ctx, x, y, end, y);
        }
}

PATCH_ARM void cfw_battery_draw(void *view)
{
    OSOS_CALL(OSOS_VIEW_DRAW, view_fn)(view);
    if (!battery.valid || !OSOS_CALL(OSOS_VIEW_IS_VISIBLE, int (*)(void *))(view))
        return;
    uint32_t context[0x80 / 4];
    uint8_t *ctx = (uint8_t *)context;
    OSOS_CALL(OSOS_GFX_CONTEXT_INIT, view_fn)(ctx);
    OSOS_CALL(OSOS_VIEW_PREPARE_CONTEXT, void (*)(void *, void *))(view, ctx);
    uint8_t *surface = *(uint8_t **)(ctx + 0x1c);
    if (!surface)
        return;
    OSOS_CALL(OSOS_GFX_SURFACE_LOCK, view_fn)(surface + 4);
    if (!draw_pixels(ctx))
        draw_lines(ctx);
    OSOS_CALL(OSOS_GFX_SURFACE_UNLOCK, view_fn)(surface + 4);
    uint32_t slot = 0;
    while (slot < VIEWS && views[slot].view != view)
        slot++;
    if (slot == VIEWS)
        slot = next_view++ % VIEWS;
    views[slot].view = view;
    views[slot].shown = shown_now();
}
PATCH_POINTER(OSOS_BATTERY_DRAW_SLOT, OSOS_VIEW_DRAW, cfw_battery_draw);
#endif
