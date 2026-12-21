/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar: Now Playing's position bar drawn as the playing track's waveform from the iPod's WaveformDB
 * (waveform.h), one mirrored column per screen column, from the stock bar's own images: the fill up to the playhead, the
 * unfilled bar after it; seeking fades it and adds the stock knob. Other tracks keep the stock bar.
 *
 * The database is read the way Apple reads artwork: on OSOS's artwork task, when it wakes for a track change, before
 * its own queue. The index is read once and stays in RAM until disk mode ends (a sync); the playing track's waveform
 * and its neighbours' in the play queue go into a small cache, by iTunesDB id, which the bar matches the playing track
 * on. A track change with no waveform to read doesn't touch the disk. A music track without a waveform learns one
 * from its playback (wavelearn.c, and "learning" below) and is added to the database.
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
#include "irq.h"
#include "wavelearn.h"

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
    uint32_t generation, records, total;   /* its header's generation; where its records start and end */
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

static void learner_clear(void);

void cfw_waveform_boot(void)
{
    for (volatile uint8_t *byte = (volatile uint8_t *)&cache; byte < (volatile uint8_t *)(&cache + 1); byte++)
        *byte = 0;
    learner_clear();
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
static struct osos_stream *open_database_file(void)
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

/* The WaveformDB open; a WaveformDB.tmp without a WaveformDB (the iPod went down between the two steps of a swap,
 * database_swap) is renamed to it first. */
static struct osos_stream *open_database(void)
{
    struct osos_stream *stream = open_database_file();
#if defined(OSOS_FS_RENAME)
    if (!stream && OSOS_CALL(OSOS_FS_EXISTS, int (*)(const char *, int))("iPod_Control/Waveforms/WaveformDB.tmp", 0) &&
        !OSOS_CALL(OSOS_FS_EXISTS, int (*)(const char *, int))("iPod_Control/Waveforms/WaveformDB", 0) &&
        OSOS_CALL(OSOS_FS_RENAME, int (*)(const char *, const char *, int))("iPod_Control/Waveforms/WaveformDB.tmp",
                                                                          "WaveformDB", 0) == 0)
        stream = open_database_file();
#endif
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
    if (ok) {
        cache.entries = entries, cache.entry_count = head.entries, cache.loaded = 1;
        cache.generation = head.generation, cache.total = head.total;
        cache.records = head.header + head.entries * head.entry_size;
    }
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


/* --- learning a waveform from playback (wavelearn.c) --------------------------------------------------------------
 * A music track without a waveform is listened to as it plays: the output's fill (cfw_waveform_audio_block, the I/O
 * task) sums the squares of what goes out, the learner task turns each 100 ms of them into a step at the track's
 * position, and the bar shows the bars so far in place of the stock bar. A track heard (nearly) to its end becomes an
 * NTWV record: into the cache, and into the WaveformDB (a new file written beside it, then swapped for it) on the
 * artwork task, the one that touches the database. */
#define LEARN_MIN_MS      10000u   /* shorter tracks aren't learnt */
#define LEARN_COVER       95u      /* percent of a track's bars that must have been heard */
#define LEARN_SUBSAMPLE   4u       /* every 4th frame is enough for a loudness */

static struct {
    /* the fill's sums since the learner last took them (taken with interrupts off) */
    volatile uint64_t squares;
    volatile uint32_t frames;
    volatile uint32_t listening;      /* the fill sums only while a track is being learnt */
    uint32_t task;                    /* the learner task was started */
    uint64_t seen;                    /* the playing track the artwork task was last asked about */
    volatile uint64_t candidate;      /* the artwork task's answer: this track has no waveform (interrupts off) */
    volatile uint64_t dbid;           /* the track being learnt, 0 none */
    struct cfw_learn learn;
    uint32_t published;               /* the step count `bars` was last made at */
    uint8_t bars[CFW_LEARN_BARS];     /* the bars so far, for the bar (UI task reads) */
    /* a finished record for the artwork task to keep and save */
    volatile uint32_t finished;
    uint64_t finished_dbid;
    uint8_t record[CFW_LEARN_RECORD];
} learner;

static void wake_artwork_task(void);

static void learner_clear(void)
{
    for (volatile uint8_t *byte = (volatile uint8_t *)&learner; byte < (volatile uint8_t *)(&learner + 1); byte++)
        *byte = 0;
}

/* The output's fill handed out `frames` frames of 16-bit stereo (usb_dac.c's fill wrapper, or ours): I/O task. */
__attribute__((target("arm"), optimize("O2"))) void cfw_waveform_audio_block(const int16_t *pcm, uint32_t frames)
{
    if (cache.live != LIVE || !learner.listening || !pcm)
        return;
    uint64_t squares = 0;
    uint32_t count = 0;
    for (uint32_t i = 0; i < frames; i += LEARN_SUBSAMPLE, count++) {
        int32_t left = pcm[2 * i], right = pcm[2 * i + 1];
        squares += (uint32_t)(left * left) + (uint64_t)(uint32_t)(right * right);
    }
    learner.squares += squares;
    learner.frames += count;
}

#if !defined(CFW_FEATURE_USBDAC) && !defined(CFW_PLUGIN)
/* Without the USB DAC, whose fill wrapper calls cfw_waveform_audio_block, ours goes between the I2S device and the
 * mixer's fill (waveform_hooks.c). A plugin is an observer of the core's (cfw_plugin_init). */
static void *volatile stock_fill;

PATCH_ARM void cfw_waveform_fill(uint32_t frames, void **out)
{
    void (*fill)(uint32_t, void **) = (void (*)(uint32_t, void **))stock_fill;
    if (!fill)
        return;
    fill(frames, out);
    cfw_waveform_audio_block(*out, frames);
}

PATCH_ARM int cfw_waveform_set_fill(void *device, void *fill)
{
    stock_fill = fill;
    return ((int (*)(void *, void *))OSOS_I2S_SET_FILL)(device, fill ? (void *)cfw_waveform_fill : 0);
}
#endif

static uint64_t take_candidate(void)
{
    uint32_t flags = cfw_irq_save();
    uint64_t dbid = learner.candidate;
    cfw_irq_restore(flags);
    return dbid;
}

/* Learner task: the track that plays, or 0 (and *playing whether it plays right now). */
static uint64_t learner_track(void **player_out, int *playing)
{
    void *player = osos_player_peek();
    *player_out = player;
    *playing = 0;
    if (!player)
        return 0;
    uint32_t state = osos_player_state(player);
    struct osos_media_item_value item;
    if (!state || !osos_player_current_item(player, &item))
        return 0;
    *playing = state == 1;
    return record_dbid(&item);
}

/* The track being learnt ended (or was left): a record of it when enough was heard, for the artwork task. */
static void learner_finish(void)
{
    uint64_t dbid = learner.dbid;
    learner.listening = 0;
    learner.dbid = 0;
    if (!dbid || learner.finished)
        return;
    uint32_t bars = learner.learn.steps < CFW_LEARN_BARS ? learner.learn.steps : CFW_LEARN_BARS;
    if (learner.learn.covered * 100u < bars * LEARN_COVER || cfw_learn_record(&learner.learn, learner.record) != 0)
        return;
    learner.finished_dbid = dbid;
    learner.finished = 1;
    wake_artwork_task();
}

static void learner_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint32_t last = osos_usec();
    for (;;) {
        osos_task_sleep(2);
        uint32_t now = osos_usec();
        if (now - last < CFW_LEARN_STEP_MS * 1000u)
            continue;
        last = now;
        uint32_t flags = cfw_irq_save();
        uint64_t squares = learner.squares;
        uint32_t frames = learner.frames;
        learner.squares = 0;
        learner.frames = 0;
        cfw_irq_restore(flags);

        void *player;
        int playing;
        uint64_t dbid = learner_track(&player, &playing);
        if (dbid != learner.dbid)
            learner_finish();
        if (!dbid)
            continue;
        if (dbid != learner.seen) {
            /* a new track: the artwork task says whether it has a waveform (it loads it then, too) */
            learner.seen = dbid;
            wake_artwork_task();
            continue;
        }
        if (!learner.dbid && take_candidate() == dbid && !slot_for(dbid) && playing) {
            uint32_t duration = osos_player_elapsed_ms(player) + osos_player_remaining_ms(player);
            if (duration >= LEARN_MIN_MS) {
                cfw_learn_reset(&learner.learn, duration);
                for (unsigned b = 0; b < CFW_LEARN_BARS; b++)
                    learner.bars[b] = 0;
                learner.published = 0;
                learner.dbid = dbid;
                learner.listening = 1;
            }
            continue;
        }
        if (learner.dbid != dbid || !playing || !frames)
            continue;
        /* LEARN_SUBSAMPLE frames stand behind each one summed: the mean square is the same */
        cfw_learn_step(&learner.learn, osos_player_elapsed_ms(player), squares, frames);
        if (++learner.published % 10 == 0)   /* the bar's view of it, about once a second */
            cfw_learn_heights(&learner.learn, learner.bars);
    }
}

static void learner_start(void)
{
    if (!learner.task)
        learner.task = osos_task_spawn("WVLN", learner_task, 0x20, 0x2000) != 0;
}

#if defined(OSOS_FILE_WRITE) && defined(OSOS_FS_RENAME)
static struct osos_path database_path;
static uint8_t database_piece[1024] __attribute__((aligned(32)));

static void legacy_path(const char *name)
{
    volatile char *text = database_path.text;
    for (uint32_t i = 0; i < sizeof database_path.text; i++)
        text[i] = 0;
    database_path.volume = 0;
    for (uint32_t i = 0; name[i]; i++)
        text[i] = name[i];
}

/* Bytes to the new database through `database_piece`: FS_Write reads the buffer by DMA, so its cache lines go to RAM
 * first. */
__attribute__((target("arm"), noinline)) static void piece_clean(uint32_t bytes)
{
    for (uintptr_t line = (uintptr_t)database_piece; line < (uintptr_t)database_piece + bytes; line += 32)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" ::"r"(line) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" ::"r"(0) : "memory");
}

struct writer {
    int handle;
    uint32_t fill;
    int failed;
};

static void writer_flush(struct writer *writer)
{
    if (writer->fill && !writer->failed) {
        piece_clean(writer->fill);
        writer->failed = osos_file_write(writer->handle, database_piece, writer->fill) != 0;
    }
    writer->fill = 0;
}

static void writer_put(struct writer *writer, const uint8_t *data, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; i++) {
        database_piece[writer->fill++] = data[i];
        if (writer->fill == sizeof database_piece)
            writer_flush(writer);
    }
}

static void writer_u32(struct writer *writer, uint32_t value)
{
    uint8_t bytes[4] = { (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24) };
    writer_put(writer, bytes, 4);
}

static void writer_entry(struct writer *writer, uint64_t dbid, uint32_t offset, uint32_t size)
{
    writer_u32(writer, (uint32_t)dbid);
    writer_u32(writer, (uint32_t)(dbid >> 32));
    writer_u32(writer, offset);
    writer_u32(writer, size);   /* the size's two bytes, then the reserved two */
}

#define DATABASE_FOLDER "iPod_Control/Waveforms"
#define DATABASE_FILE   "WaveformDB"

/* The finished WaveformDB.tmp in WaveformDB's place, the way OSOS replaces a file of its own: the old one deleted, the
 * new one renamed (a rename doesn't replace). Between the two there is only the .tmp: open_database finishes the
 * rename when it finds things so. 1 when WaveformDB is the new one. */
static int database_swap(void)
{
    int gone = OSOS_CALL(OSOS_FS_DELETE_FILE, int (*)(const char *, int))(DATABASE_FOLDER "/" DATABASE_FILE, 0);
    if (gone != 0 && gone != 7)   /* 7: there was none */
        return 0;
    return OSOS_CALL(OSOS_FS_RENAME, int (*)(const char *, const char *, int))(DATABASE_FOLDER "/" DATABASE_FILE ".tmp",
                                                                               DATABASE_FILE, 0) == 0;
}
#endif

/* A record added to the WaveformDB: a new database (its index with the record's entry in its place, the old one's
 * records, then the record) written to WaveformDB.tmp a piece at a time, then put in WaveformDB's place. The old
 * database stays as it is until the new one is complete. Artwork task; 1 when the database now has the record. */
static int database_add(uint64_t dbid, const uint8_t *record, uint32_t size)
{
#if defined(OSOS_FILE_WRITE) && defined(OSOS_FS_RENAME)
    struct osos_stream *old = open_database();
    if (old && !cache.loaded && !load_index(old)) {
        close_file(old);
        return 0;   /* a database we don't read: left alone */
    }
    if (!old && cache.loaded)
        return 0;
    uint32_t count = old ? cache.entry_count : 0;
    if (count >= CFW_WAVEDB_MAX_ENTRIES || (old && find_entry(dbid))) {
        if (old)
            close_file(old);
        return 0;
    }
    uint32_t old_records = old ? cache.records : 0, old_bytes = old ? cache.total - cache.records : 0;
    uint32_t records = 32 + (count + 1) * 16;
    struct writer writer = { -1, 0, 0 };
    OSOS_CALL(OSOS_FS_MAKE_DIRS, int (*)(const char *, int))(DATABASE_FOLDER, 0);
    legacy_path("iPod_Control\\Waveforms\\" DATABASE_FILE ".tmp");
    if (osos_file_open(&database_path, 2, &writer.handle) != 0) {
        if (old)
            close_file(old);
        return 0;
    }
    writer_put(&writer, (const uint8_t *)"mhwd", 4);
    writer_u32(&writer, 32);
    writer_u32(&writer, records + old_bytes + size);
    writer_u32(&writer, 2);
    writer_u32(&writer, count + 1);
    writer_u32(&writer, 16);
    writer_u32(&writer, old ? cache.generation + 1 : 1);
    writer_u32(&writer, 0);
    int placed = 0;
    for (uint32_t i = 0; i < count; i++) {
        const struct cfw_wavedb_entry *entry = &cache.entries[i];
        if (!placed && entry->dbid > dbid) {
            writer_entry(&writer, dbid, records + old_bytes, size);
            placed = 1;
        }
        writer_entry(&writer, entry->dbid, entry->offset - old_records + records, entry->size);
    }
    if (!placed)
        writer_entry(&writer, dbid, records + old_bytes, size);
    /* the old records as they are (the stream has its own buffer: a piece of our own for the read) */
    int ok = !old || old->vtable->seek(old, old_records, 0) == 0;
    for (uint32_t left = old_bytes; ok && left;) {
        uint8_t piece[256];
        uint32_t bytes = left < sizeof piece ? left : sizeof piece;
        ok = read_exact(old, piece, bytes);
        writer_put(&writer, piece, bytes);
        left -= bytes;
    }
    writer_put(&writer, record, size);
    writer_flush(&writer);
    osos_file_close(writer.handle);
    if (old)
        close_file(old);
    if (!ok || writer.failed)
        return 0;
    return database_swap();
#else
    (void)dbid, (void)record, (void)size;
    return 0;
#endif
}

/* Artwork task: a finished record into the cache and the database. */
static void learner_keep(void)
{
    uint64_t dbid = learner.finished_dbid;
    struct cfw_wave wave;
    if (cfw_wave_parse(learner.record, CFW_LEARN_RECORD, &wave) == 0 && !slot_for(dbid)) {
        struct slot *slot = &cache.slots[cache.next % CACHE_SLOTS];
        cache.next = (cache.next + 1) % CACHE_SLOTS;
        slot->full = 0;
        barrier();
        for (uint32_t i = 0; i < CFW_LEARN_RECORD; i++)
            slot->data[i] = learner.record[i];
        slot->dbid = dbid;
        slot->size = CFW_LEARN_RECORD;
        barrier();
        slot->full = 1;
        if (database_add(dbid, learner.record, CFW_LEARN_RECORD)) {
            /* the index is the old database's: read again at the next track change (the cached waveforms stay) */
            if (cache.entries)
                cfw_osos_delete(cache.entries);
            cache.entries = 0;
            cache.entry_count = 0;
            cache.loaded = 0;
            cache.absent = 0;
        }
    }
    learner.finished = 0;
}

/* Artwork task, at a track change: whether the playing track is one to learn (music, no waveform in the database). */
static void learner_answer(uint64_t playing)
{
    uint64_t candidate = (cache.loaded || cache.absent) && !slot_for(playing) && !(cache.loaded && find_entry(playing))
                             ? playing
                             : 0;
    uint32_t flags = cfw_irq_save();
    learner.candidate = candidate;
    cfw_irq_restore(flags);
}

void cfw_waveform_database_changed(void)
{
    learner_start();
    cache.stale = 1;
    cache.requested = 0;
}

#if !defined(CFW_LOAD_EXTRA) && !defined(CFW_PLUGIN)
/* Without Bluetooth, whose disk_mode.c wraps DiskMode_Exit's two calls and calls cfw_waveform_database_changed, ours
 * wrap them (waveform_hooks.c). A plugin hears of them from the core (cfw_plugin_init). */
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
    if (cache.live == LIVE && learner.finished)
        learner_keep();
    if (playing && playing != cache.handled) {
        cache.handled = playing;
        load_around(player, playing);
    }
    if (playing)
        learner_answer(playing);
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
    int32_t width, height;
    int32_t rows;             /* rows of bar: the image's top half, its bottom half is the bar's reflection */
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
    out->height = bounds[2] - bounds[0];
    out->rows = out->height / 2;
    out->pixels = out->palette = 0;
    out->indices = 0;
    if (out->width <= 0 || out->rows <= 0)
        return 0;
    /* What OSOS's image draw does first: the image's pixels loaded, into the context it draws them from. */
    OSOS_CALL(OSOS_IMAGE_LOAD, void (*)(void *))(image);
    const int32_t *context =
        FIELD(uint8_t, image, OSOS_IMAGE_LOADED) ? FIELD(const int32_t *, image, OSOS_IMAGE_CONTEXT) : 0;
    const struct pixmap *pixmap = context ? context_pixmap(context) : 0;
    if (!pixmap || !pixmap->base || out->width > DIRECT_IMAGE_WIDTH)
        return 1;
    int32_t row = pixmap->top + context[0xc], column = pixmap->left + context[0xb];
    if (row < pixmap->top || column < pixmap->left || row + out->height > pixmap->bottom ||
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

static int canvas_open(uint8_t *ctx, int width, int rows, struct canvas *canvas)
{
    struct pixmap *pixmap = context_pixmap(ctx);
    if (!is_8888(pixmap))
        return 0;
    const int32_t *context = (const int32_t *)ctx, *clip = context + 0xd;
    int32_t left = context[0xb], top = context[0xc];   /* the view in the pixmap */
    int32_t x0 = 0, x1 = width, y0 = 0, y1 = rows;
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
/* (no libc: a copy loop must stay a loop) */
#define HOT __attribute__((target("arm"), optimize("O2", "no-tree-loop-distribute-patterns")))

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

/* The chapter marks on the waveform, straight into the pixels: the stock call draws its ticks where the stock bar has
 * them (the bar's 14 rows and their reflection); each is then taken off again and drawn over the waveform's own
 * height at its column: the tick image's rows (a translucent line, all of its height) stretched over it and blended
 * on, as OSOS blends them on the bar. Where the ticks are is read off the centre row, which the stock ticks cross: the
 * columns the call changed. */
HOT static void marks_direct(void *bar, uint8_t *ctx, const uint8_t *height, int width, int played,
                             const struct bar_image *empty, const struct bar_image *full, int32_t *marks)
{
    struct canvas canvas;
    if (!canvas_open(ctx, width, STOCK_HEIGHT + LIFT, &canvas) || canvas.empty || canvas.y0 > CENTRE ||
        canvas.y1 <= CENTRE) {
        ((void (*)(void *, void *, int32_t *))osos_method(bar, OSOS_BAR_DRAW_CHAPTERS_SLOT))(bar, ctx, marks);
        return;
    }
    uint32_t before[MAX_WIDTH];
    const uint32_t *centre = canvas_row(&canvas, CENTRE);
    for (int x = canvas.x0; x < canvas.x1; x++)
        before[x] = centre[x];
    ((void (*)(void *, void *, int32_t *))osos_method(bar, OSOS_BAR_DRAW_CHAPTERS_SLOT))(bar, ctx, marks);
    struct bar_image tick;
    if (!bar_image(FIELD(void *, bar, OSOS_BAR_CHAPTER_IMAGE), &tick) || !image_direct(&tick))
        return;
    const uint32_t grey = 0xff000000u | OUTLINE_GREY << 16 | OUTLINE_GREY << 8 | OUTLINE_GREY;
    canvas_begin(&canvas);
    int32_t column = 0;   /* in the tick image: a tick's columns are next to each other */
    for (int x = canvas.x0; x < canvas.x1; x++) {
        if (centre[x] == before[x]) {
            column = 0;
            continue;
        }
        int reach_all = height[x];
        for (int y = canvas.y0; y < canvas.y1; y++) {
            /* what the waveform has here: nothing, the outline, or its image's pixel (a run's first column is the
             * image's first) */
            uint32_t pixel = 0;
            int reach = row_reach(y);
            int kind = y < CENTRE + HALF ? pixel_kind(height, width, played, x, reach) : OUTSIDE;
            if (kind == EDGE) {
                pixel = grey;
            } else if (kind != OUTSIDE) {
                const struct bar_image *image = kind == PLAYED ? full : empty;
                uint32_t row[DIRECT_IMAGE_WIDTH];
                int start = x;
                while (start > 0 && pixel_kind(height, width, played, start - 1, reach) == kind)
                    start--;
                image_pixels(image, image_row_for(image, y), row);
                pixel = row[(x - start) % image->width];
            }
            if (kind != OUTSIDE) {
                uint32_t rows[DIRECT_IMAGE_WIDTH];
                image_pixels(&tick, (y - (CENTRE - reach_all)) * tick.height / (2 * reach_all), rows);
                uint32_t mark = rows[column < tick.width ? column : tick.width - 1], alpha = mark >> 24;
                if (alpha == 0xff)
                    pixel = mark;
                else if (alpha && pixel >> 24 == 0xff)
                    pixel = 0xff000000u | blend_channel(pixel >> 16 & 0xff, mark >> 16 & 0xff, alpha) << 16 |
                            blend_channel(pixel >> 8 & 0xff, mark >> 8 & 0xff, alpha) << 8 |
                            blend_channel(pixel & 0xff, mark & 0xff, alpha);
            }
            canvas_row(&canvas, y)[x] = pixel;
        }
        column++;
    }
    canvas_end(&canvas);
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

/* The playhead's column: the bar's value on its `width` columns. */
static int bar_played(void *bar, int width)
{
    int32_t value = FIELD(int32_t, bar, OSOS_BAR_VALUE);
    int32_t low = FIELD(int32_t, bar, OSOS_BAR_MIN), high = FIELD(int32_t, bar, OSOS_BAR_MAX);
    if (high <= low || value <= low)
        return 0;
    return value >= high ? width : (int)((int64_t)(value - low) * width / (high - low));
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

    int played = bar_played(bar, width);

    /* No clearing: a new value redraws what lies under the whole bar first (the stock bar's reflection, which is
     * partly transparent, needs that too), so the columns go straight onto Now Playing's background. Straight into
     * the screen's pixels when they and both images' are 32-bit ones, through OSOS's calls otherwise. */
    struct canvas canvas;
    int direct = image_direct(&empty) && image_direct(&full) && canvas_open(ctx, width, CENTRE + HALF, &canvas);
    if (direct) {
        canvas_begin(&canvas);
        rows_direct(&canvas, height, width, played, &empty, &full);
        canvas_end(&canvas);
    } else {
        rows_by_calls(ctx, height, width, played, &empty, &full);
    }

    /* the stock chapter marks (ticks the bar's 14 rows tall), where the stock bar has them: its rows start LIFT down */
    int32_t marks[4] = { LIFT, bounds[1], bounds[2], bounds[3] };
    if (direct && FIELD(uint32_t, bar, OSOS_BAR_CHAPTERS))
        marks_direct(bar, ctx, height, width, played, &empty, &full, marks);   /* on the waveform's own height */
    else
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

/* The bar of a track being learnt: the columns heard so far take the stock bar's place. They need what lies under the
 * bar (Now Playing's background, redrawn before the bar is), so that is kept before the stock bar draws over it and put
 * back in the heard columns: transparent pixels there showed the display's grey through while a page slid in or out.
 * Only into 32-bit pixels, and not on the scrubbing bar. */
#define GROWING_ROWS (STOCK_HEIGHT + LIFT)
static uint32_t *under;   /* GROWING_ROWS rows of MAX_WIDTH: the pixels under the bar (OSOS's heap, made once) */

/* The heard columns' heights (0 where nothing was heard); 0 when the bar isn't a learning track's. */
static int growing_shape(void *bar, int width, uint8_t *height)
{
    if (cache.live != LIVE || !learner.dbid || FIELD(uint32_t, bar, OSOS_BAR_KNOB))
        return 0;
    void *player = osos_player_peek();
    struct osos_media_item_value item;
    if (!player || !osos_player_current_item(player, &item) || record_dbid(&item) != learner.dbid)
        return 0;
    const struct cfw_wave heard = { CFW_LEARN_BARS, CFW_LEARN_HALF, learner.bars };
    int any = 0;
    for (int x = 0; x < width; x++) {
        unsigned nearest = (unsigned)(2 * x + 1) * CFW_LEARN_BARS / (unsigned)(2 * width);
        height[x] = learner.bars[nearest < CFW_LEARN_BARS ? nearest : CFW_LEARN_BARS - 1]
                        ? (uint8_t)cfw_wave_column(&heard, (unsigned)x, (unsigned)width, HALF)
                        : 0;
        any |= height[x];
    }
    if (any && !under)
        under = cfw_osos_new(GROWING_ROWS * MAX_WIDTH * sizeof *under);
    return any && under;
}

/* Around the bar's pixels, in the view's rows and columns: `restore` 0 keeps them in `under`, 1 puts them back in the
 * heard columns and draws the waveform there. */
static void growing_pixels(void *bar, int width, const uint8_t *height, int restore)
{
    struct bar_image empty, full;
    if (restore && (!bar_image(FIELD(void *, bar, OSOS_BAR_EMPTY_IMAGE), &empty) ||
                    !bar_image(FIELD(void *, bar, OSOS_BAR_FULL_IMAGE), &full) || !image_direct(&empty) ||
                    !image_direct(&full)))
        return;
    uint32_t context[0x80 / 4];
    uint8_t *ctx = (uint8_t *)context;
    OSOS_CALL(OSOS_GFX_CONTEXT_INIT, void (*)(void *))(ctx);
    OSOS_CALL(OSOS_VIEW_PREPARE_CONTEXT, void (*)(void *, void *))(bar, ctx);
    uint8_t *surface = FIELD(uint8_t *, ctx, 0x1c);
    OSOS_CALL(OSOS_GFX_SURFACE_LOCK, void (*)(void *))(surface + 4);
    struct canvas canvas;
    if (canvas_open(ctx, width, GROWING_ROWS, &canvas)) {
        if (!restore) {
            for (int y = canvas.y0; y < canvas.y1; y++) {
                const uint32_t *row = canvas_row(&canvas, y);
                for (int x = canvas.x0; x < canvas.x1; x++)
                    under[y * MAX_WIDTH + x] = row[x];
            }
        } else {
            canvas_begin(&canvas);
            for (int y = canvas.y0; y < canvas.y1; y++) {
                uint32_t *row = canvas_row(&canvas, y);
                for (int x = canvas.x0; x < canvas.x1; x++)
                    if (height[x])
                        row[x] = under[y * MAX_WIDTH + x];
            }
            rows_direct(&canvas, height, width, bar_played(bar, width), &empty, &full);
            canvas_end(&canvas);
        }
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
    int32_t bounds[4];
    OSOS_CALL(OSOS_VIEW_LOCAL_BOUNDS, void (*)(void *, int32_t *))(bar, bounds);
    int width = bounds[3] - bounds[1];
    if (width > MAX_WIDTH)
        width = MAX_WIDTH;
    const uint8_t *height = width > 0 ? playing_shape((unsigned)width) : 0;
    if (height && draw_wave(bar, height, width))
        return;
    uint8_t growing[MAX_WIDTH];
    int learning = width > 0 && growing_shape(bar, width, growing);
    if (learning)
        growing_pixels(bar, width, growing, 0);   /* what lies under the bar, before the stock bar covers it */
    int32_t top = rect[0];
    rect[0] = top + LIFT;
    OSOS_CALL(OSOS_PROGRESS_BAR_DRAW, draw_fn)(bar, argument, dirty);
    rect[0] = top;
    if (learning)
        growing_pixels(bar, width, growing, 1);
}

#if defined(CFW_PLUGIN)
/* As a plugin (src/core/plugin.h): the audio blocks and disk mode's end come from the core's hooks
 * (src/core/plugin_shared.c), which other plugins share. The boot-time database load is among the ends it tells of, so
 * the learner starts at boot. */
#include "plugin.h"

static void event(uint32_t what)
{
    if (what == CFW_EVENT_DISK_MODE_EXIT)
        cfw_waveform_database_changed();   /* the iPod may have been synced: read the waveforms again */
}

int cfw_plugin_init(const struct cfw_core_api *api)
{
    cfw_waveform_boot();
    api->audio_observer(cfw_waveform_audio_block);
    api->events(event);
    return 0;
}
#endif
#endif
