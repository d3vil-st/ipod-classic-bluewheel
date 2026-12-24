/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Additional formats: Ogg Opus tracks rendered by the audio DSP - and Ogg Vorbis ones (the end of this comment).
 *
 * An audio source with Apple's source contract (see source_flac.c) that does not decode: it describes the
 * track as an AAC stream at 48 kHz with 960-sample packets and gives the player each Opus packet of the Ogg file as
 * one packet, a prefix in front of it (source_ogg.h): a mark the submit hook knows the track by, a flag word and
 * where in the track the packet is, for a start and an end to the sample (gapless.h). The
 * hook (formats.c) puts the packet into the DSP's memory, where the program parses and renders it; the DSP gets
 * no input.
 *
 * Ogg here is just pages and lacing: a packet is the run of segments up to one shorter than 255 bytes, across page
 * borders when a page ends in a 255. The first packet is OpusHead, the second OpusTags (skipped, however long);
 * sound starts on the page after. A page's granule position is the 48 kHz sample count at its last packet's end,
 * the pre-skip included; the last page's gives the length. Seeking lands on a page boundary at or before the time.
 *
 * Streams the DSP program takes: channel mapping family 0 (mono or stereo); what it does with a packet's frames
 * is the hook's and the program's business.
 *
 * Vorbis: the same file format with three header packets (identification, comments, setup; sound starts on the
 * page after) and the stream's own sample rate. The track is described with 1,024-sample packets; each Vorbis
 * packet is one packet (mark SM1VORB_MARK), and every packet that follows no other (the track's first, a seek's)
 * carries the identification and setup headers in front of it, from which the hook starts its decoder. A packet
 * gives (the block before + its block) / 4 samples; which of the two block sizes it has is its mode's flag. The
 * modes come from the setup header, read when the track is opened (vorbis_setup.c): a stream whose setup table the
 * DSP program's decoder cannot take does not open. */
#if defined(CFW_HOST_TEST) || defined(CFW_FEATURE_FORMATS)
#include <stdint.h>
#if !defined(CFW_HOST_TEST)
#include "patch.h"
#include "bindings.h"
#include "sites.h"
#endif
#if defined(CFW_HOST_TEST) || (defined(OSOS_SOURCE_FACTORY) && defined(OSOS_SM1_SUBMIT))
#include "osos_stream.h"
#include "source_ogg.h"
#include "seek_index.h"
#include "pace.h"
#if defined(CFW_PLUGIN)
#include "formats.h"
#include "plugin_interfaces.h"
#endif
#include "vorbis_layout.h"
#include "vorbis_setup.h"

enum {
    SOURCE_OK = 0,
    SOURCE_END = 1,      /* Read: the stream ended in this buffer */
    SOURCE_SKIPPED = 2,  /* Read: the caller's flag asked for no data */
    SOURCE_FAIL = 3,
};
#define OPUS_RATE       48000u
#define PACKET_FRAMES   960u
#define VORBIS_FRAMES   1024u
#define VORBIS_ID_BYTES 30u
#define VORBIS_SETUP_MAX 0x8000u  /* a setup header is a few KB (4.3 KB for libvorbis -q 5) */
#define AAC_CODEC_ID    0u
/* Per Read: as many packets as the player's buffer takes, up to Apple's own limit (its MP4 source stops at 0x600
 * packets or the buffer's end). The player keeps a few buffers ahead: with 12 packets a Read (as this was) that is
 * a few seconds, so it came back to the file every ~3 s for the whole track - and OSOS stops the disk 0.3 s after
 * each read, so the drive spun down and up every few seconds (log kinds 25 / 26, 2026-11-30). With full buffers
 * the track is read in its first seconds, as Apple's AAC is, and the disk rests. */
#define READ_PACKETS    0x600u
#define PROBE_PACKETS   16u       /* Opus: the packets looked at when a track is opened (a third of a second) */
#define MAX_PACKET      0x2000u   /* an Opus packet is at most 61 frames of 1275 bytes; none that long is handed on */

/* Input window, as flac/flac_core.h keeps it: every byte at an address congruent to its file offset modulo
 * INPUT_ALIGN and whole INPUT_CHUNK reads, because the file stream may DMA straight into the buffer. */
#define INPUT_BYTES     0x10000u
#define INPUT_KEEP      0x8000u
#define INPUT_ALIGN     64u
#define INPUT_CHUNK     0x200u
#define RESYNC_LIMIT    0x40000u
#define TAIL_BYTES      0xff00u   /* looked through for the last page (a page is at most 65,307 bytes) */
#define SEEK_LOOKS      16u
#define SEEK_GUESSES    4u
#define SEEK_EARLY      0x2000u   /* a guess looks this much before where the time points (a page or two) */
#define SEEK_NEAR_MS    1500u

struct sm1opus_source {
    const void *const *vtable;
    struct osos_stream *stream;
    uint32_t file_size, data_start;
    uint32_t channels, pre_skip, serial;
    uint32_t rate;            /* 48,000 for Opus, the stream's for Vorbis */
    uint8_t vorbis;           /* the stream is Vorbis */
    uint8_t vorbis_id[VORBIS_ID_BYTES];
    uint8_t *setup;           /* Vorbis: the setup header (heap) */
    uint32_t setup_bytes;
    uint64_t mode_long;       /* Vorbis: bit m = mode m's blocks are the long ones */
    uint8_t mode_bits;        /* Vorbis: bits of a packet's mode number */
    uint32_t last_block;      /* Vorbis: the samples of the block before (0: none - open, seek) */
    uint64_t total;           /* samples (at 48 kHz for Opus), the pre-skip not counted */
    uint32_t duration_ms;
    uint8_t *input_memory;
    uint8_t *input;
    uint32_t input_file;      /* file offset of input[0], a multiple of INPUT_ALIGN */
    uint32_t input_len, input_at;
    uint8_t input_eof;
    /* The page being read: its lacing values, the next one to take, its granule position. */
    uint8_t lacing[255];
    uint32_t segments, segment;
    uint8_t in_page, continued;
    uint8_t drop_partial;     /* after a seek: the rest of a packet begun before the page is not a packet */
    uint8_t fresh;            /* the next packet handed out does not follow the one before (open, seek) */
    uint8_t speed;            /* Opus: the DSP's speed this stream needs (pace.h): every packet says so */
    uint64_t page_granule;
    uint64_t sample;          /* granule position (pre-skip included) at the start of the next packet */
    uint32_t seek_ms;         /* a Seek not done yet: its time (seek_pending), done by the next Read */
    uint8_t seek_pending;
    uint32_t page_at;         /* file offset of the page page_open found last */
    uint64_t next_start;      /* granule position at the start of the next page read in order */
    struct seek_index index;  /* pages read in order: where each starts and its first sample (seek_index.h) */
};

#if defined(CFW_HOST_TEST)
#define OPUS_ARMED() 1
#define VORBIS_ARMED() 1
#else
/* a source for each format whose DSP program is built in (formats.c) */
#include "formats.h"
#define OPUS_ARMED() cfw_formats_opus()
#define VORBIS_ARMED() cfw_formats_vorbis()
#endif

static void zero(void *memory, uint32_t size)
{
    uint8_t *bytes = memory;
    while (size--)
        *bytes++ = 0;
}

static void copy(void *to, const void *from, uint32_t size)
{
    uint8_t *out = to;
    const uint8_t *in = from;
    if (out > in && out < in + size) {
        while (size--)
            out[size] = in[size];
        return;
    }
    while (size--)
        *out++ = *in++;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p)
{
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

/* --- input ---------------------------------------------------------------- */

static int input_seek(struct sm1opus_source *source, uint32_t offset)
{
    source->input_file = offset & ~(INPUT_ALIGN - 1);
    source->input_len = source->input_at = offset - source->input_file;
    source->input_eof = 0;
    source->in_page = 0;
    return source->stream->vtable->seek(source->stream, offset, 0);
}

/* Back (or on) to a file offset: inside the window when it is there (no disk access), else a seek. */
static int input_rewind(struct sm1opus_source *source, uint32_t offset)
{
    if (offset >= source->input_file && offset - source->input_file <= source->input_len) {
        source->input_at = offset - source->input_file;
        source->in_page = 0;
        return 0;
    }
    return input_seek(source, offset);
}

/* At least `need` bytes at input_at, or 0 at the end of the file. */
static int input_need(struct sm1opus_source *source, uint32_t need)
{
    if (source->input_len - source->input_at >= need)
        return 1;
    if (!source->input_eof) {
        uint32_t from = source->input_at & ~(INPUT_ALIGN - 1);
        copy(source->input, source->input + from, source->input_len - from);
        source->input_file += from;
        source->input_at -= from;
        source->input_len -= from;
        for (;;) {
            uint32_t room = (INPUT_BYTES - source->input_len) & ~(INPUT_CHUNK - 1);
            if (room == 0)
                break;
            int32_t got = source->stream->vtable->read(source->stream, source->input + source->input_len, room, 2);
            if (got <= 0) {
                source->input_eof = 1;
                break;
            }
            source->input_len += (uint32_t)got;
            if (source->input_len - source->input_at >= INPUT_KEEP)
                break;
        }
    }
    return source->input_len - source->input_at >= need;
}

static uint32_t input_offset(const struct sm1opus_source *source)
{
    return source->input_file + source->input_at;
}

/* Over n bytes that need not be read (a page's body can be longer than the window). */
static int input_skip(struct sm1opus_source *source, uint32_t n)
{
    if (source->input_len - source->input_at >= n) {
        source->input_at += n;
        return 1;
    }
    uint32_t to = input_offset(source) + n;
    return to <= source->file_size && input_seek(source, to) == 0;
}

/* --- Ogg -------------------------------------------------------------------- */

/* A page header at p (`left` bytes there)? Its size, lacing table included, or 0. */
static uint32_t page_header(const uint8_t *p, uint32_t left)
{
    if (left < 27 || p[0] != 'O' || p[1] != 'g' || p[2] != 'g' || p[3] != 'S' || p[4] != 0)
        return 0;
    return left >= 27u + p[26] ? 27u + p[26] : 0;
}

/* The next page of the stream opened: input_at at its first segment. Bytes that are no page are passed over.
 * 0 at the end of the file. */
static int page_open(struct sm1opus_source *source)
{
    uint32_t skipped = 0;
    for (;;) {
        if (!input_need(source, 27 + 255) && source->input_len - source->input_at < 27)
            return 0;
        const uint8_t *p = source->input + source->input_at;
        uint32_t head = page_header(p, source->input_len - source->input_at);
        if (head && (!source->serial || le32(p + 14) == source->serial)) {
            source->continued = p[5] & 1;
            source->page_granule = le64(p + 6);
            source->segments = p[26];
            copy(source->lacing, p + 27, source->segments);
            source->segment = 0;
            source->page_at = source->input_file + source->input_at;
            source->input_at += head;
            source->in_page = 1;
            return 1;
        }
        if (head) {
            /* another stream's page: over it whole */
            uint32_t body = 0;
            for (uint32_t i = 0; i < p[26]; i++)
                body += p[27 + i];
            if (!input_skip(source, head + body))
                return 0;
            continue;
        }
        source->input_at++;
        if (++skipped > RESYNC_LIMIT)
            return 0;
    }
}

/* The next packet: copied to out (up to max bytes; out may be 0 to pass over it), its size in *size. 1 for a
 * packet, 0 at the end of the stream, -1 for one longer than max (passed over). */
static int next_packet(struct sm1opus_source *source, uint8_t *out, uint32_t max, uint32_t *size)
{
    uint32_t bytes = 0;
    int started = 0, too_long = 0;
    for (;;) {
        if (!source->in_page || source->segment >= source->segments) {
            if (!page_open(source))
                return 0;
            /* read in order: the page goes into the seek index with the granule position it starts at */
            seek_index_add(&source->index, source->page_at, source->next_start);
            if (source->vorbis && source->page_granule != ~(uint64_t)0)
                source->sample = source->next_start;
            if (source->page_granule != ~(uint64_t)0)
                source->next_start = source->page_granule;
            if (!started && source->continued && source->drop_partial) {
                /* the tail of a packet that began before where a seek landed */
                while (source->segment < source->segments) {
                    uint32_t n = source->lacing[source->segment++];
                    if (!input_need(source, n))
                        return 0;
                    source->input_at += n;
                    if (n < 255) {
                        /* Opus: the time went from the page before, where the dropped packet starts; it is one
                           20 ms frame (the only kind the source takes), so the next packet starts after it */
                        if (!source->vorbis)
                            source->sample += PACKET_FRAMES;
                        break;
                    }
                }
                if (source->segment >= source->segments)
                    continue;
            }
            source->drop_partial = 0;
            if (source->segment >= source->segments)
                continue;                       /* a page without segments */
        }
        started = 1;
        uint32_t n = source->lacing[source->segment++];
        if (!input_need(source, n))
            return 0;
        if (bytes + n > max)
            too_long = 1;
        else if (out)
            copy(out + bytes, source->input + source->input_at, n);
        bytes += n;
        source->input_at += n;
        if (n < 255)
            break;
    }
    *size = bytes;
    return too_long ? -1 : 1;
}

/* The 48 kHz samples a packet holds, from its first byte (and the frame count byte of code 3); 0 for none. */
static uint32_t packet_samples(const uint8_t *packet, uint32_t size)
{
    if (size < 1)
        return 0;
    uint32_t config = packet[0] >> 3, frame;
    if (config < 12) {
        static const uint16_t silk[4] = { 480, 960, 1920, 2880 };
        frame = silk[config & 3];
    } else if (config < 16) {
        frame = config & 1 ? 960 : 480;
    } else {
        frame = 120u << (config & 3);
    }
    uint32_t code = packet[0] & 3;
    uint32_t count = code == 0 ? 1 : code < 3 ? 2 : size >= 2 ? packet[1] & 0x3fu : 0;
    return frame * count <= 5760 ? frame * count : 0;
}

/* Vorbis packs bits from each byte's low end. */
static uint32_t bits_at(const uint8_t *data, uint32_t at, uint32_t count)
{
    uint32_t v = 0;
    for (uint32_t i = 0; i < count; i++)
        v |= (uint32_t)(data[(at + i) >> 3] >> ((at + i) & 7) & 1) << i;
    return v;
}

/* The setup header's modes (which use the long blocks), read with the whole header: 0 for a stream the DSP's
 * decoder does not take. */
static int vorbis_setup(struct sm1opus_source *source)
{
    struct vorbis_setup setup;
    unsigned short *table = cfw_osos_new((SM1V_TABLE_WORDS + VORBIS_SETUP_SCRATCH) * 2u);
    int ok = table && vorbis_setup_read(source->vorbis_id, VORBIS_ID_BYTES, source->setup, source->setup_bytes, table,
                                        SM1V_TABLE_WORDS, &setup);
    if (table)
        cfw_osos_delete(table);
    if (!ok)
        return 0;
    source->mode_long = setup.mode_long;
    source->mode_bits = 0;
    while ((1u << source->mode_bits) < setup.modes)
        source->mode_bits++;
    return 1;
}

static uint32_t ms_of(const struct sm1opus_source *source, uint64_t granule)
{
    uint64_t sample = granule > source->pre_skip ? granule - source->pre_skip : 0;
    return (uint32_t)(sample * 1000u / source->rate);
}

/* The sample pairs of the track before the next packet. After a Vorbis seek it is up to 1024 too few (the block
 * before is not known) until the next page puts it right: a seek into the last page may let some of the last
 * packet's filling be heard, and never cuts the track. */
static uint32_t pairs_before(const struct sm1opus_source *source)
{
    uint64_t pairs = source->sample > source->pre_skip ? source->sample - source->pre_skip : 0;
    return (uint32_t)(pairs < source->total ? pairs : source->total);
}

static void put_word(uint8_t *to, uint32_t value)
{
    to[0] = (uint8_t)value;
    to[1] = (uint8_t)(value >> 8);
    to[2] = (uint8_t)(value >> 16);
    to[3] = (uint8_t)(value >> 24);
}

static uint64_t granule_of(const struct sm1opus_source *source, uint32_t ms)
{
    return (uint64_t)ms * source->rate / 1000u + source->pre_skip;
}

/* --- the file ----------------------------------------------------------------- */

static void source_release(struct sm1opus_source *source)
{
    if (source->stream) {
        source->stream->vtable->close(source->stream);
        source->stream->vtable->destroy(source->stream);
        source->stream = 0;
    }
    if (source->input_memory)
        cfw_osos_delete(source->input_memory);
    source->input_memory = 0;
    source->input = 0;
    if (source->setup)
        cfw_osos_delete(source->setup);
    source->setup = 0;
    source->setup_bytes = 0;
}

/* The granule position of the last page with one, from the file's tail. */
static int find_length(struct sm1opus_source *source)
{
    uint32_t from = source->file_size > TAIL_BYTES ? source->file_size - TAIL_BYTES : 0;
    if (from < source->data_start)
        from = source->data_start;
    if (input_seek(source, from) != 0)
        return 0;
    uint64_t last = 0;
    int found = 0;
    while (page_open(source)) {
        uint32_t body = 0;
        for (uint32_t i = 0; i < source->segments; i++)
            body += source->lacing[i];
        if (source->page_granule != ~(uint64_t)0) {
            last = source->page_granule;
            found = 1;
        }
        if (!input_skip(source, body))
            break;
        source->in_page = 0;
    }
    if (!found || last <= source->pre_skip)
        return 0;
    source->total = last - source->pre_skip;
    source->duration_ms = (uint32_t)(source->total * 1000u / source->rate);
    return 1;
}

/* The AAC sampling-frequency index of a rate the iPod plays, 0 for any other: its codec has clocks for these nine
 * (OSOS's track bind takes any rate of 8,000..48,000; the codec's clock table has only these). */
static uint32_t rate_index(uint32_t rate)
{
    static const uint16_t rates[9] = { 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000 };
    for (uint32_t i = 0; i < 9; i++)
        if (rates[i] == rate)
            return i + 3;
    return 0;
}

static int parse_header(struct sm1opus_source *source)
{
    uint8_t head[64];
    uint32_t size = 0;
    source->serial = 0;
    if (input_seek(source, 0) != 0 || !page_open(source))
        return 0;
    source->serial = le32(source->input + source->input_at - 27 - source->segments + 14);
    if (next_packet(source, head, sizeof head, &size) != 1 || size < 19)
        return 0;
    source->vorbis = 0;
    source->speed = SPEED_27;
    source->rate = OPUS_RATE;
    static const char vorbis[7] = { 1, 'v', 'o', 'r', 'b', 'i', 's' };
    int is_vorbis = size == VORBIS_ID_BYTES;
    for (int i = 0; i < 7 && is_vorbis; i++)
        is_vorbis = head[i] == (uint8_t)vorbis[i];
    if (is_vorbis) {
        /* version 0, mono or stereo, a rate the iPod plays, blocks of 256 and 2,048 samples (the DSP program's), the framing bit */
        if (!VORBIS_ARMED() || le32(head + 7) != 0 || head[11] < 1 || head[11] > 2 || !rate_index(le32(head + 12)) ||
            head[28] != 0xb8 || !(head[29] & 1))
            return 0;
        source->vorbis = 1;
        source->channels = 2;
        source->pre_skip = 0;
        source->rate = le32(head + 12);
        copy(source->vorbis_id, head, VORBIS_ID_BYTES);
        /* the comments, whatever their length; the setup header, kept for the hook; sound starts on the page after */
        if (next_packet(source, 0, 0, &size) == 0)
            return 0;
        source->setup = cfw_osos_new(VORBIS_SETUP_MAX);
        if (!source->setup || next_packet(source, source->setup, VORBIS_SETUP_MAX, &size) != 1 || size < 8 || source->setup[0] != 5 ||
            source->segment < source->segments)
            return 0;
        source->setup_bytes = size;
        if (!vorbis_setup(source))
            return 0;
        source->last_block = 0;
        source->data_start = input_offset(source);
        return find_length(source);
    }
    if (!OPUS_ARMED())
        return 0;
    static const char magic[8] = { 'O', 'p', 'u', 's', 'H', 'e', 'a', 'd' };
    for (int i = 0; i < 8; i++)
        if (head[i] != (uint8_t)magic[i])
            return 0;
    if ((head[8] & 0xf0) != 0 || head[18] != 0 || head[9] < 1 || head[9] > 2)
        return 0;                               /* version 0.x, mapping family 0 */
    source->channels = head[9];
    source->pre_skip = head[10] | (uint32_t)head[11] << 8;
    /* OpusTags, whatever its length; sound starts on the page after it */
    int tags = next_packet(source, 0, 0, &size);
    if (tags == 0 || source->segment < source->segments)
        return 0;
    source->data_start = input_offset(source);
    /* What the DSP program renders is one CELT frame of 20 ms a packet, stereo or mono. Anything else would play as
     * silence, so a stream that begins otherwise is refused: speech modes (SILK, hybrid), shorter frames, several
     * frames a packet. A packet's first byte says it: configuration 5 bits, stereo 1, frame count code 2. */
    uint8_t *probe = cfw_osos_new(MAX_PACKET);
    int takes = probe != 0;
    for (uint32_t i = 0; takes && i < PROBE_PACKETS; i++) {
        int got = next_packet(source, probe, MAX_PACKET, &size);
        if (got == 0)
            break;
        takes = got == 1 && size >= 1 && (probe[0] >> 3) >= 16 && ((probe[0] >> 3) & 3) == 3 && (probe[0] & 3) == 0;
    }
    if (probe)
        cfw_osos_delete(probe);
    if (!takes || !find_length(source))
        return 0;
    /* The DSP's time grows with a frame's bytes (pace.h): a stream above OPUS_MAX_RATE on average would fall behind
     * and break up; one above OPUS_RATE_27 plays with the DSP faster. */
    uint64_t bits = (uint64_t)(source->file_size - source->data_start) * 8u;
    source->speed = (uint8_t)opus_speed(bits, source->total);
    return bits * OPUS_RATE <= (uint64_t)OPUS_MAX_RATE * source->total;
}

static int open_track(struct sm1opus_source *source, const char *path)
{
    source_release(source);
    void *memory = cfw_osos_new(CFW_OSOS_STREAM_BYTES);
    source->stream = memory ? cfw_osos_file_stream(memory, path) : 0;
    if (!source->stream)
        return SOURCE_FAIL;
    if (source->stream->vtable->open(source->stream) != 0) {
        source->stream->vtable->destroy(source->stream);
        source->stream = 0;
        return SOURCE_FAIL;
    }
    source->file_size = source->stream->vtable->size(source->stream);
    source->input_memory = cfw_osos_new(INPUT_BYTES + INPUT_ALIGN);
    source->input = (uint8_t *)(((uintptr_t)source->input_memory + INPUT_ALIGN - 1) &
                                ~(uintptr_t)(INPUT_ALIGN - 1));
    if (!source->input_memory || !parse_header(source) || input_seek(source, source->data_start) != 0) {
        source_release(source);
        return SOURCE_FAIL;
    }
    source->sample = 0;
    source->drop_partial = 0;
    source->fresh = 1;
    source->next_start = 0;
    seek_index_reset(&source->index);
    return SOURCE_OK;
}

/* The first page from the input's place on that carries a granule position: 1 with *end = the file offset just after
 * it and *granule = its granule position; 0 if none is found. */
static int granule_page(struct sm1opus_source *source, uint32_t *end, uint64_t *granule)
{
    while (page_open(source)) {
        uint32_t body = 0;
        for (uint32_t i = 0; i < source->segments; i++)
            body += source->lacing[i];
        uint64_t page = source->page_granule;
        if (!input_skip(source, body))
            return 0;
        source->in_page = 0;
        if (page != ~(uint64_t)0) {
            *end = input_offset(source);
            *granule = page;
            return 1;
        }
    }
    return 0;
}

/* A seek to ms (asked by source_seek, done at the next Read): to the start of the last page that ends before the
 * time (the first one, for none).
 * [low, high): file offsets - the pages from low on end after low_granule, and from high on every page with a
 * granule position ends at or after the target. A look goes where the time says the target should be (an Opus
 * track's bit rate varies little), SEEK_EARLY before it; a page found there ending within SEEK_NEAR_MS before the
 * target ends the search, and the rest is read forward page by page. After SEEK_GUESSES looks that did not get
 * there the range is halved instead. (The pure halving this replaces took up to ~11 disk seeks with a 64 KB
 * refill each, and a page that ran past `high` could put low above high and send the next look anywhere.) */
static int seek_track(struct sm1opus_source *source, uint32_t ms)
{
    if (!source->stream)
        return SOURCE_FAIL;
    uint64_t target = granule_of(source, ms);
    uint32_t low = source->data_start, high = source->file_size;
    uint64_t low_granule = 0, high_granule = source->total + source->pre_skip;
    /* audio already read: the index's pages around the time (one page apart: no search at all) */
    seek_index_bounds(&source->index, target, &low, &low_granule, &high, &high_granule);
    if (target <= low_granule)
        high = low;                          /* at or before the first page (a Vorbis track's start): no search */
    for (uint32_t look = 0; look < SEEK_LOOKS && high > low && high - low > INPUT_KEEP; look++) {
        uint32_t at = low + (high - low) / 2;
        if (look < SEEK_GUESSES && high_granule > low_granule && target > low_granule) {
            at = low + (uint32_t)((uint64_t)(high - low) * (target - low_granule) / (high_granule - low_granule));
            at = at > low + SEEK_EARLY ? at - SEEK_EARLY : low + 1;
            if (at >= high)
                at = high - 1;
        }
        if (input_seek(source, at) != 0)
            return SOURCE_FAIL;
        uint32_t end = 0;
        uint64_t granule = 0;
        if (!granule_page(source, &end, &granule) || granule >= target) {
            high = at;
            if (end)
                high_granule = granule;
            continue;
        }
        if (end <= low)
            break;                           /* the look fell into the page we have */
        low = end;
        low_granule = granule;
        if (low >= high || target - granule < (uint64_t)SEEK_NEAR_MS * source->rate / 1000u)
            break;
    }
    if (input_seek(source, low) != 0)
        return SOURCE_FAIL;
    /* page by page while the next one still ends before the time */
    for (;;) {
        uint32_t at = input_offset(source);
        if (!page_open(source))
            break;
        uint32_t body = 0;
        for (uint32_t i = 0; i < source->segments; i++)
            body += source->lacing[i];
        uint64_t page = source->page_granule;
        if (page != ~(uint64_t)0 && page >= target) {
            if (input_rewind(source, at) != 0)
                return SOURCE_FAIL;
            break;
        }
        if (!input_skip(source, body))
            break;
        source->in_page = 0;
        if (page != ~(uint64_t)0)
            low_granule = page;
    }
    source->sample = low_granule;
    source->next_start = low_granule;
    source->drop_partial = 1;
    source->fresh = 1;
    return SOURCE_OK;
}

/* Slot 5: Read. The buffer gets the packets from its start and, from its end down, a record {data, size, ms}
 * per packet under a trailer {duration ms, start ms, packets, 0}. */
static int read_packets(struct sm1opus_source *source, uint8_t *buf, int32_t size, int mode, const uint8_t *flag)
{
    if (mode != 0 || !buf || !source->stream || size < 0x1c)
        return SOURCE_FAIL;
    uint32_t *record = (uint32_t *)(buf + ((uint32_t)(size - 0x1c) & ~3u));
    uint32_t *end = (uint32_t *)(buf + ((uint32_t)size & ~3u));
    uint32_t start = ms_of(source, source->sample), packets = 0;
    uint8_t *data = buf;
    int result = SOURCE_OK;
    if (*flag == 1) {
        result = SOURCE_SKIPPED;
    } else {
        while (packets < READ_PACKETS) {
            if (*flag == 1) {
                /* the player wants no more of this Read (a seek, another track): what is in the buffer stays, as
                   in Apple's MP4 source, which looks at the flag before every packet */
                result = SOURCE_SKIPPED;
                break;
            }
            /* Vorbis: the two headers in front of a packet that follows no other */
            uint32_t id_room = (VORBIS_ID_BYTES + 3) & ~3u, setup_room = (source->setup_bytes + 3) & ~3u;
            uint32_t head = source->vorbis && source->fresh ? 8 + id_room + setup_room : 0;
            if (data + SM1OPUS_PREFIX + head + MAX_PACKET + 4 > (uint8_t *)(record - 3))
                break;                               /* the next Read takes it */
            uint8_t *packet = data + SM1OPUS_PREFIX + head;
            uint32_t bytes = 0;
            int got = next_packet(source, packet, MAX_PACKET, &bytes);
            if (got == 0) {
                result = SOURCE_END;
                break;
            }
            uint32_t samples, mark = SM1OPUS_MARK, flags = (source->fresh ? SM1OPUS_FRESH : 0) |
                                                           ((uint32_t)source->speed << SM1OPUS_SPEED_SHIFT);
            if (source->vorbis) {
                if (got < 0 || bytes < 1 || (packet[0] & 1))
                    continue;                        /* not an audio packet */
                /* the samples it gives: (the block before + its own) / 4 */
                uint32_t mode = bits_at(packet, 1, source->mode_bits);
                uint32_t block = source->mode_long >> mode & 1 ? 2048u : 256u;
                uint32_t last = source->fresh ? 0 : source->last_block;
                samples = last ? (last + block) / 4 : 0;
                source->last_block = block;
                mark = SM1VORB_MARK;
                if (head) {
                    uint8_t *h = data + SM1OPUS_PREFIX;
                    zero(h, head);
                    h[0] = (uint8_t)VORBIS_ID_BYTES;
                    copy(h + 4, source->vorbis_id, VORBIS_ID_BYTES);
                    h += 4 + id_room;
                    h[0] = (uint8_t)source->setup_bytes;
                    h[1] = (uint8_t)(source->setup_bytes >> 8);
                    copy(h + 4, source->setup, source->setup_bytes);
                    flags |= SM1VORB_HEADERS;
                }
            } else {
                samples = got > 0 ? packet_samples(packet, bytes) : 0;
                if (!samples)
                    continue;                        /* nothing to play in it */
            }
            /* not the track's: Opus's pre-skip, or the pairs of silence the Vorbis program gives for a block that
               follows no other */
            uint32_t skip = 0;
            if (source->fresh)
                skip = source->vorbis ? SM1V_LEAD
                       : source->sample < source->pre_skip ? source->pre_skip - (uint32_t)source->sample : 0;
            source->fresh = 0;
            put_word(data, mark);
            put_word(data + 4, flags);
            put_word(data + SM1OPUS_SKIP, skip);
            put_word(data + SM1OPUS_PLAYED, pairs_before(source));
            put_word(data + SM1OPUS_TOTAL, (uint32_t)source->total);
            record[0] = (uint32_t)(uintptr_t)data;
            record[1] = SM1OPUS_PREFIX + head + bytes;
            record[2] = ms_of(source, source->sample);
            record -= 3;
            packets++;
            data += (SM1OPUS_PREFIX + head + bytes + 3) & ~3u;
            source->sample += samples;
        }
    }
    uint32_t stop = ms_of(source, source->sample);
    end[-1] = 0;
    end[-2] = packets;
    end[-3] = start;
    end[-4] = stop - start;
    return result;
}

/* The slots as the player calls them. */
static struct sm1opus_source *source_destruct(struct sm1opus_source *source)
{
    source_release(source);
    return source;
}

static void source_delete(struct sm1opus_source *source)
{
    if (!source)
        return;
    source_release(source);
    cfw_osos_delete(source);
}

static int source_open(struct sm1opus_source *source, const char *path)
{
    return open_track(source, path);
}

/* Slot 4: Seek(ms) only takes the time, as Apple's MP4 source moves no more than the stream's position (its disk work
 * comes with the next Read): the search reads the file, and with the disk asleep that is a spin-up (~1.7 s). The
 * player shows the old position until Seek returns - the seek bar jumped back and forth. 3 past the end, as Apple's. */
static int source_seek(struct sm1opus_source *source, uint32_t ms)
{
    if (!source->stream || ms > source->duration_ms)
        return SOURCE_FAIL;
    source->seek_ms = ms;
    source->seek_pending = 1;
    return SOURCE_OK;
}

static int source_read(struct sm1opus_source *source, uint8_t *buf, int32_t size, int mode, const uint8_t *flag)
{
    if (source->seek_pending) {
        source->seek_pending = 0;
        int sought = seek_track(source, source->seek_ms);
        if (sought != SOURCE_OK)
            return sought;
    }
    return read_packets(source, buf, size, mode, flag);
}

/* Slot 6: GetFormat(out), as Apple's MP4 source describes an AAC-LC track (see source_flac.c), at 48 kHz with 960
 * frames per packet. */
static int source_format(struct sm1opus_source *source, uint8_t *out)
{
    uint32_t *words = (uint32_t *)out;
    uint32_t config = (2u << 11) | (rate_index(source->rate) << 7) | (2u << 3);   /* AAC-LC, the rate, stereo */
    uint8_t *blob = cfw_osos_new(2);
    if (!blob)
        return SOURCE_FAIL;
    blob[0] = (uint8_t)(config >> 8);
    blob[1] = (uint8_t)config;
    uint64_t bits = source->total ? (uint64_t)(source->file_size - source->data_start) * 8u * source->rate / source->total : 0;
    words[0] = 1;                                  /* streams */
    words[1] = source->duration_ms;
    out[8] = 0;
    out[9] = AAC_CODEC_ID;
    words[3] = bits < 0x8000 ? 0x8000u : (uint32_t)bits;   /* +0x0c bit rate */
#if defined(CFW_PLUGIN)
    cfw_formats_describe(source->vorbis ? CFW_FORMATS_VORBIS : CFW_FORMATS_OPUS, 0, (uint32_t)bits, words[1],
                         words[3]);
#endif
    words[4] = 0;
    words[11] = 2;                                 /* +0x2c channels (the DSP program puts out stereo) */
    words[12] = source->rate;                      /* +0x30 */
    words[13] = source->vorbis ? VORBIS_FRAMES : PACKET_FRAMES;   /* +0x34 frames per packet */
    out[0x38] = 0;
    words[0x18] = 0;                               /* +0x60..0x67: the gapless numbers */
    words[0x19] = 0;
    words[0x62] = (uint32_t)(uintptr_t)blob;       /* +0x188 decoder configuration */
    words[0x63] = 2;
    out[0x1b0] = 2;
    out[0x1b1] = 0xff;
    out[0x1b2] = 0xff;
    out[0x1b3] = 0;
    return SOURCE_OK;
}

static int source_accept(void)
{
    return SOURCE_OK;
}

static int source_unsupported(void)
{
    return SOURCE_FAIL;
}

static const void *const source_vtable[16] = {
    (const void *)source_destruct, (const void *)source_delete,
    (const void *)source_open, 0,
    (const void *)source_seek, (const void *)source_read,
    (const void *)source_format, (const void *)source_accept,
    (const void *)source_unsupported, (const void *)source_unsupported,
    (const void *)source_unsupported, (const void *)source_unsupported,
    (const void *)source_unsupported, (const void *)source_unsupported,
    (const void *)source_unsupported, (const void *)source_unsupported,
};

static int ends_with(const char *path, uint32_t length, const char *ext, uint32_t n)
{
    if (length < n + 1 || path[length - n - 1] != '.')
        return 0;
    for (uint32_t i = 0; i < n; i++) {
        char c = path[length - n + i];
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c != ext[i])
            return 0;
    }
    return 1;
}

/* ".opus", ".ogg" or ".oga": an Ogg file (what is in it, open_track finds out). */
int cfw_formats_ogg_is_path(const char *path)
{
    uint32_t length = 0;
    while (path[length])
        length++;
    return ends_with(path, length, "opus", 4) || ends_with(path, length, "ogg", 3) || ends_with(path, length, "oga", 3);
}

void *cfw_formats_ogg_source_new(void)
{
    struct sm1opus_source *source = cfw_osos_new(sizeof *source);
    if (source) {
        zero(source, sizeof *source);
        source->vtable = source_vtable;
    }
    return source;
}

#endif
#endif
