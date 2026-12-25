/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Format badge: under "1 of 13" on Now Playing, what the playing track is
 * and its details: FLAC 16-bit 44.1 kHz, MP3 320 kb/s.
 *
 * It comes with the title: from the track's record in the library, which is
 * in memory (badge_from_library). The file takes up to two seconds to open,
 * and then what it says is what plays; only the bit rate stays the
 * library's. OSOS opens a track with an audio source, which describes it in
 * one record whatever the format: codec, bits a second, a sample's bits,
 * channels, rate. Its loader copies that record once the track is open; our
 * hook in that copy keeps what the last tracks were, with the track's
 * database id, as the next one is opened while this one still plays. The
 * formats plugin's sources describe their tracks as AAC, which is how OSOS
 * plays them, so that plugin is asked what they are.
 *
 * The picture is an element of Now Playing's own (toolkit/now_playing.py),
 * an image that reads a property of the playback model we answer; OSOS
 * tells the views of every property of the model when the track changes, and
 * of ours after them. */
#include <stdint.h>
#include "badge.h"
#include "bindings.h"
#include "now_playing_ui.h"
#include "osos.h"
#include "patch.h"
#include "plugin.h"
#include "plugin_interfaces.h"
#include "sites.h"

#define BMAP_TYPE       0x424d6170u /* 'BMap' */
#define DRAW_TYPE       0x44726177u /* 'Draw' */
#define MESSAGE_BADGE   0x43465746u /* 'CFWF' */
#define FIELD(type, object, offset) (*(type *)((uint8_t *)(object) + (offset)))

/* The loader's record (its first 8 bytes are the kind and the length), and
 * what else the loader has. */
#define RECORD_CODEC    0x09
#define RECORD_BIT_RATE 0x0c
#define RECORD_BITS     0x10
#define RECORD_RATE     0x30
#define RECORD_ALAC_BITS 0x1ac /* a byte */
#define LOADER_RECORD   0x1088
#define LOADER_PATH     0x58
#define LOADER_ID       0x08  /* the track's database id */

struct opened {
    uint64_t id;
    struct badge_track track;
};
#define OPENED 64u /* a track played before has its details at once */
static volatile struct opened opened[OPENED];
static volatile uint32_t opens;
static const struct cfw_formats_interface *formats;
static void *volatile model;   /* the playback model, once a view read from it */
static void *volatile ui_port;
static volatile uint8_t queued;

static int extension_is(const char *path, char a, char b)
{
    uint32_t end = 0;
    while (end < 0x3ff && path[end])
        end++;
    while (end && path[end] != '.')
        end--;
    return path[end] == '.' && (path[end + 1] | 0x20) == a && (path[end + 2] | 0x20) == b;
}

static void describe(const uint8_t *record, const char *path, struct badge_track *track)
{
    static const uint8_t codecs[8] = {BADGE_AAC,  BADGE_MP3,     BADGE_WAV, BADGE_ALAC,
                                      BADGE_NONE, BADGE_AUDIBLE, BADGE_WAV, BADGE_HE_AAC};
    track->format = codecs[record[RECORD_CODEC] & 7];
    track->rate = FIELD(const uint32_t, record, RECORD_RATE);
    track->bits = FIELD(const uint32_t, record, RECORD_BITS);
    track->bit_rate = FIELD(const uint32_t, record, RECORD_BIT_RATE);
    if (track->format == BADGE_WAV && extension_is(path, 'a', 'i'))
        track->format = BADGE_AIFF;
    if (track->format == BADGE_ALAC)
        track->bits = record[RECORD_ALAC_BITS];
    struct cfw_formats_track ours;
    if (track->format == BADGE_AAC && formats &&
        formats->described(FIELD(const uint32_t, record, 4), track->bit_rate, &ours)) {
        track->format = ours.kind == CFW_FORMATS_FLAC   ? BADGE_FLAC
                        : ours.kind == CFW_FORMATS_OPUS ? BADGE_OPUS : BADGE_VORBIS;
        track->bits = ours.bits;
        track->bit_rate = ours.bit_rate;
    }
}

/* Any task: the views read the badge again, on the UI task. */
static void changed(void)
{
    if (!ui_port || queued)
        return;
    uint32_t message[7] = {MESSAGE_BADGE, 0, 0, 0, 0, 0, 0};
    queued = 1;
    if (!osos_message_post(ui_port, ui_port, message))
        queued = 0;
}

static int repaint(uint32_t *message, void *arg)
{
    (void)message;
    (void)arg;
    queued = 0;
    osos_model_notify(model, DRAW_TYPE, CFW_BADGE_PROPERTY);
    return 1;
}

/* The loader's copy of the record's four streams, 96 bytes each from its
 * byte 8: the first is the track's. The loader's task. */
PATCH_ARM void *cfw_badge_record(void *to, const uint8_t *from, uint32_t bytes)
{
    void *result = OSOS_CALL(OSOS_LOADER_COPY, void *(*)(void *, const void *, uint32_t))(to, from,
                                                                                         bytes);
    const uint8_t *record = from - 8, *loader = record - LOADER_RECORD;
    const char *path = (const char *)loader + LOADER_PATH;
    if (path[0] != 'i' || path[1] != 'P' || path[2] != 'o' || path[3] != 'd')
        return result; /* one of the other three: not at the path (iPod_Control/Music/...) */
    struct badge_track track;
    describe(record, path, &track);
    volatile struct opened *slot = &opened[opens % OPENED];
    slot->id = 0;
    slot->track.format = track.format;
    slot->track.rate = track.rate;
    slot->track.bits = track.bits;
    slot->track.bit_rate = track.bit_rate;
    slot->id = FIELD(const uint64_t, loader, LOADER_ID);
    opens++;
    changed();
    return result;
}
PATCH_CALL(OSOS_LOADER_COPY_CALL, OSOS_LOADER_COPY, cfw_badge_record);

static int playing(struct badge_track *track)
{
    void *player = osos_player_peek();
    struct osos_media_item_value item;
    if (!player || !osos_player_current_item(player, &item) || !item.word[2])
        return 0;
    const uint8_t *song = (const uint8_t *)item.word[2];
    uint64_t id = FIELD(const uint64_t, song, OSOS_RECORD_DBID);
    uint32_t kilobits = FIELD(const uint16_t, song, OSOS_RECORD_KILOBITS);
    for (uint32_t i = 0; i < OPENED; i++) {
        volatile struct opened *slot = &opened[(opens - 1 - i) % OPENED];
        if (id && slot->id == id) {
            track->format = slot->track.format;
            track->rate = slot->track.rate;
            track->bits = slot->track.bits;
            track->bit_rate = badge_bit_rate(slot->track.bit_rate, kilobits * 1000);
            return track->format != BADGE_NONE;
        }
    }
    return badge_from_library((const char *)song + OSOS_RECORD_FILE_NAME,
                              FIELD(const uint16_t, song, OSOS_RECORD_FILE_TYPE),
                              kilobits, formats != 0, track);
}

/* What a view gets for a property of type 'BMap': the bitmap as in OSOS's
 * resources (toolkit/bitmap.py), here ours, painted as it is asked for. Two,
 * the other one at each change: the view may still have the last. */
#define FORMAT_BGRA 0x1888u
static struct bitmap {
    uint16_t format, unused, stride, bits;
    uint32_t zero[2], height, width, bytes;
    uint32_t pixels[BADGE_HEIGHT][BADGE_WIDTH];
} images[2];
_Static_assert(sizeof(struct bitmap) == 28 + 4 * BADGE_HEIGHT * BADGE_WIDTH, "a BMap's header");

static void *badge_image(const struct badge_track *track)
{
    static struct badge_track shown;
    static uint32_t which;
    if (!images[which].format || shown.format != track->format || shown.rate != track->rate ||
        shown.bits != track->bits || shown.bit_rate != track->bit_rate) {
        shown = *track;
        which ^= 1;
        struct bitmap *image = &images[which];
        image->format = FORMAT_BGRA;
        image->stride = 4 * BADGE_WIDTH;
        image->bits = 32;
        image->height = BADGE_HEIGHT;
        image->width = BADGE_WIDTH;
        image->bytes = sizeof image->pixels;
        badge_picture(image->pixels, track);
    }
    return &images[which];
}

/* The playback model's properties, for Now Playing's views. UI task. */
PATCH_ARM int cfw_badge_property(void *provider, uint32_t type, uint32_t property, uintptr_t *out)
{
    if (!ui_port) {
        void *port = osos_task_port();
        if (port) {
            model = provider;
            osos_message_add_handler(MESSAGE_BADGE, repaint, 0);
            ui_port = port;
        }
    }
    if (property != CFW_BADGE_PROPERTY)
        return OSOS_CALL(OSOS_PLAYBACK_PROPERTY,
                         int (*)(void *, uint32_t, uint32_t, uintptr_t *))(provider, type, property,
                                                                           out);
    struct badge_track track;
    if (type != BMAP_TYPE || !playing(&track))
        return 0;
    *out = (uintptr_t)badge_image(&track);
    return 1;
}
PATCH_POINTER(OSOS_PLAYBACK_PROPERTY_SLOT, OSOS_PLAYBACK_PROPERTY, cfw_badge_property);

/* The end of the round in which the model tells its views of a new track. */
PATCH_ARM uint32_t cfw_badge_track_changed(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    if (model)
        osos_model_notify(model, DRAW_TYPE, CFW_BADGE_PROPERTY);
    return OSOS_CALL(OSOS_PLAYBACK_ROUND_END, uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t))(
        a, b, c, d);
}
PATCH_CALL(OSOS_PLAYBACK_ROUND_END_CALL, OSOS_PLAYBACK_ROUND_END, cfw_badge_track_changed);

void cfw_plugin_ready(const struct cfw_core_api *api)
{
    formats = api->lookup(CFW_ID_FORMATS);
}
