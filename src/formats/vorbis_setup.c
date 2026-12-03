/* SPDX-License-Identifier: GPL-3.0-or-later */
/* See vorbis_setup.h. The setup header is read in its own order - books, time placeholders, floors, residues,
 * mappings, modes - and the table is written as it goes: a book's tree as its code lengths come, its vectors from
 * the header's bits when its leaves are known. Nothing but the table is kept. */
#include <stdint.h>
#include "vorbis_layout.h"
#include "vorbis_setup.h"

#define NONE 0xffffu
#define LEAF 0x8000u
#define WORD_MAX 0x7fffu                      /* what a halfword of the table may hold as a number or a place */
#define POSTS 65                              /* a floor's posts at most, the two implicit ones included */

/* --- the header's bits (Vorbis packs them from each byte's low end) --------------------------------------------- */
struct bits {
    const uint8_t *data;
    uint32_t bytes, at;                       /* at: the next bit */
    int failed;                               /* a read past the end */
};

static uint32_t read_at(struct bits *b, uint32_t at, unsigned count)
{
    uint32_t v = 0;
    if (count > 32 || at + count > b->bytes * 8u) {
        b->failed = 1;
        return 0;
    }
    for (unsigned i = 0; i < count; i++, at++)
        v |= (uint32_t)(b->data[at >> 3] >> (at & 7) & 1) << i;
    return v;
}

static uint32_t read(struct bits *b, unsigned count)
{
    uint32_t v = read_at(b, b->at, count);
    b->at += count;
    return v;
}

static int ilog(uint32_t v)
{
    int n = 0;
    for (; v; v >>= 1)
        n++;
    return n;
}

/* --- the table -------------------------------------------------------------------------------------------------- */
struct table {
    unsigned short *words;
    unsigned count, limit;
    int refused;
};

static void refuse(struct table *t)
{
    t->refused = 1;
}

/* A halfword at the table's end: where it went. */
static unsigned put(struct table *t, long value)
{
    unsigned at = t->count;
    if (at >= t->limit) {
        refuse(t);
        return 0;
    }
    t->words[at] = (unsigned short)value;
    t->count = at + 1;
    return at;
}

static unsigned room(struct table *t, unsigned n)
{
    unsigned at = t->count;
    for (unsigned k = 0; k < n; k++)
        put(t, 0);
    return at;
}

static void set(struct table *t, unsigned at, long value)
{
    if (at < t->count)
        t->words[at] = (unsigned short)value;
}

static unsigned get(const struct table *t, unsigned at)
{
    return at < t->count ? t->words[at] : 0;
}

/* A number that the decoder reads as it is. */
static long plain(struct table *t, long value)
{
    if (value < 0 || value > (long)WORD_MAX)
        refuse(t);
    return value;
}

/* --- the books ------------------------------------------------------------------------------------------------------ */
struct book {                                 /* (kept past the table's limit: see vorbis_setup.h) */
    unsigned short entries, dim, maptype;
};

/* An entry of `length` bits into the book's decode tree at root: the entries take their codes in order, each the
 * lowest one free at its length (next[n] is that code for the length n). */
static void tree_add(struct table *t, unsigned root, uint32_t next[33], uint32_t entry, uint32_t length)
{
    if (length > 32 || (length < 32 && (next[length] >> length))) {
        refuse(t);                            /* more codes than the tree has room for */
        return;
    }
    uint32_t code = next[length], top = code;
    /* the lengths up to this one: their next code is this node's neighbour, or the one above's */
    for (uint32_t n = length; n > 0; n--) {
        if (next[n] & 1) {
            if (n == 1)
                next[1]++;
            else
                next[n] = next[n - 1] << 1;
            break;
        }
        next[n]++;
    }
    /* the longer lengths whose next code hung below this node: below its neighbour now */
    for (uint32_t n = length + 1; n < 33; n++) {
        if ((next[n] >> 1) != top)
            break;
        top = next[n];
        next[n] = next[n - 1] << 1;
    }
    /* the code's path, its first bit the highest: nodes are made as it meets none */
    unsigned node = 0;
    for (uint32_t bit = length - 1; bit > 0; bit--) {
        unsigned at = root + 2 * node + (code >> bit & 1);
        unsigned child = get(t, at);
        if (child & LEAF) {
            refuse(t);
            return;
        }
        if (!child) {
            child = (room(t, 2) - root) / 2;
            set(t, at, child);
        }
        node = child;
    }
    unsigned at = root + 2 * node + (code & 1);
    if (get(t, at)) {
        refuse(t);
        return;
    }
    set(t, at, (long)(LEAF | entry));
}

/* A float32 of the setup header (21-bit mantissa, 10-bit exponent, sign) times 2^24, exactly; 0 when it is not a
 * multiple of 2^-24 or too large to matter here. */
static int fixed24(uint32_t v, int64_t *out)
{
    int64_t mant = v & 0x1fffff;
    int shift = (int)((v >> 21) & 0x3ff) - 788 + 24;
    if (mant && shift > 30)
        return 0;
    if (shift < 0) {
        if (shift < -21 || (mant & ((1 << -shift) - 1)))
            return mant == 0;
        mant >>= -shift;
    } else {
        mant <<= shift;
    }
    *out = v & 0x80000000u ? -mant : mant;
    return 1;
}

/* Lookup type 1's values per dimension: the largest n with n^dim <= entries. */
static uint32_t quantvals(uint32_t entries, uint32_t dim)
{
    uint32_t n = 0;
    for (;;) {
        uint64_t acc = 1;
        for (uint32_t d = 0; d < dim && acc <= entries; d++)
            acc *= n + 1;
        if (acc > entries)
            return n;
        n++;
    }
}

/* A codebook: its tree, its vectors behind it, its fast table; its numbers into the books' list at entry_at. */
static void book(struct table *t, struct bits *b, unsigned entry_at, struct book *k)
{
    if (read(b, 24) != 0x564342) {
        refuse(t);
        return;
    }
    uint32_t dim = read(b, 16), entries = read(b, 24);
    if (b->failed || entries > LEAF || dim < 1 || dim > WORD_MAX || ilog(dim) + ilog(entries) > 24) {
        refuse(t);
        return;
    }
    k->dim = (unsigned short)dim;
    k->entries = (unsigned short)entries;
    /* the code lengths: the tree is made as they come */
    uint32_t next[33], used = 0;
    for (unsigned n = 0; n < 33; n++)
        next[n] = 0;
    unsigned root = room(t, 2);
    if (read(b, 1)) {                         /* ordered: runs of one length, the lengths rising */
        uint32_t length = read(b, 5) + 1;
        for (uint32_t entry = 0; entry < k->entries && !t->refused && !b->failed; length++) {
            uint32_t run = read(b, (unsigned)ilog(k->entries - entry));
            if (length > 32 || run > k->entries - entry) {
                refuse(t);
                break;
            }
            for (uint32_t r = 0; r < run && !t->refused; r++, used++)
                tree_add(t, root, next, entry++, length);
        }
    } else {
        int sparse = (int)read(b, 1);
        for (uint32_t entry = 0; entry < k->entries && !t->refused && !b->failed; entry++) {
            if (sparse && !read(b, 1))
                continue;
            tree_add(t, root, next, entry, read(b, 5) + 1);
            used++;
        }
    }
    /* codes that do not fill the tree leave a branch with no end */
    for (unsigned at = root; at < t->count; at++)
        if (!t->words[at])
            refuse(t);
    if (used < 2 || b->failed)
        refuse(t);
    k->maptype = (unsigned short)read(b, 4);
    if (t->refused || k->maptype > 2)
        return refuse(t);
    unsigned nodes_end = t->count;
    if (k->maptype) {
        /* the vectors behind the tree, in the order of their leaves in it; a leaf's payload: its vector's place.
         * A value is min + delta * q (+ the one before in the vector, for a sequence), q read where the stream
         * lists it; the decoder takes whole numbers of 16 bits. */
        int64_t min = 0, delta = 0;
        int ok = fixed24(read(b, 32), &min) & fixed24(read(b, 32), &delta);
        uint32_t quant = read(b, 4) + 1, sequence = read(b, 1);
        uint32_t values = k->maptype == 1 ? quantvals(k->entries, k->dim) : k->entries * k->dim;
        uint32_t list = b->at;
        b->at += values * quant;
        if (!ok || b->failed || b->at > b->bytes * 8u || (delta > ((int64_t)1 << 40) || delta < -((int64_t)1 << 40)))
            return refuse(t);
        for (unsigned at = root; at < nodes_end && !t->refused; at++) {
            unsigned word = t->words[at];
            if (!(word & LEAF))
                continue;
            uint32_t entry = word & WORD_MAX, divisor = 1;
            if (t->count > WORD_MAX)
                refuse(t);
            t->words[at] = (unsigned short)(LEAF | t->count);
            int64_t last = 0;
            for (uint32_t d = 0; d < k->dim; d++) {
                uint32_t index = k->maptype == 1 ? entry / divisor % values : entry * k->dim + d;
                int64_t value = last + min + delta * (int64_t)read_at(b, list + index * quant, quant);
                if (sequence)
                    last = value;
                if ((value & 0xffffff) || value < -((int64_t)32768 << 24) || value > ((int64_t)32767 << 24))
                    refuse(t);
                put(t, (long)(value >> 24));
                divisor *= values;
            }
        }
    }
    /* the fast table: where the next SM1V_FAST bits lead */
    unsigned fast = t->count;
    for (unsigned bits = 0; bits < 1u << SM1V_FAST; bits++) {
        unsigned node = 0, depth = 0, word = 0;
        while (depth < SM1V_FAST) {
            word = get(t, root + 2 * node + (bits >> depth & 1));
            depth++;
            if (word & LEAF)
                break;
            node = word;
        }
        put(t, (long)word);
        put(t, (long)depth);
    }
    set(t, entry_at, (long)root);
    set(t, entry_at + 1, k->maptype ? (long)k->dim : 0);
    set(t, entry_at + 2, (long)fast);
}

/* --- floors, residues, mappings ------------------------------------------------------------------------------------ */
static unsigned floor1(struct table *t, struct bits *b, uint32_t books)
{
    static const unsigned short ranges[4] = { 256, 128, 86, 64 };
    unsigned at = room(t, 11);
    uint32_t partitions = read(b, 5), classes = 0, posts = 2;
    uint8_t partition_class[32], dim[16];
    set(t, at + 5, (long)t->count);
    for (uint32_t k = 0; k < partitions; k++) {
        partition_class[k] = (uint8_t)read(b, 4);
        if (partition_class[k] >= classes)
            classes = partition_class[k] + 1u;
        put(t, partition_class[k]);
    }
    set(t, at + 6, (long)t->count);
    for (uint32_t c = 0; c < classes && !b->failed; c++) {
        dim[c] = (uint8_t)(read(b, 3) + 1);
        uint32_t subs = read(b, 2), master = subs ? read(b, 8) : 0;
        if (master >= books)
            refuse(t);
        put(t, dim[c]);
        put(t, subs);
        put(t, master);
        for (uint32_t k = 0; k < 8; k++) {
            uint32_t sub = k < 1u << subs ? read(b, 8) : 0;
            if (sub > books)
                refuse(t);
            put(t, sub ? sub - 1 : (long)NONE);
        }
    }
    uint32_t mult = read(b, 2) + 1, range_bits = read(b, 4);
    int32_t place[POSTS];
    place[0] = 0;
    place[1] = 1 << range_bits;
    for (uint32_t k = 0; k < partitions; k++) {
        for (uint32_t p = 0; p < dim[partition_class[k]] && !b->failed; p++) {
            if (posts >= POSTS) {
                refuse(t);
                return at;
            }
            place[posts++] = (int)read(b, range_bits);
        }
    }
    if (b->failed) {
        refuse(t);
        return at;
    }
    unsigned range = ranges[mult - 1];
    set(t, at, mult);
    set(t, at + 1, ilog(range - 1));
    set(t, at + 2, (long)range);
    set(t, at + 3, (long)partitions);
    set(t, at + 4, (long)posts);
    set(t, at + 7, (long)t->count);
    for (uint32_t k = 0; k < posts; k++)
        put(t, plain(t, place[k]));
    /* for every post from the third on: its neighbours among the posts before it, the nearest below and above;
     * two posts at one place: refused */
    uint8_t low[POSTS], high[POSTS];
    for (uint32_t k = 2; k < posts; k++) {
        int below = -1, above = -1;
        for (uint32_t j = 0; j < k; j++) {
            if (place[j] == place[k])
                refuse(t);
            if (place[j] < place[k] && (below < 0 || place[j] > place[below]))
                below = (int)j;
            if (place[j] > place[k] && (above < 0 || place[j] < place[above]))
                above = (int)j;
        }
        if (below < 0 || above < 0) {
            refuse(t);
            return at;
        }
        low[k] = (uint8_t)below;
        high[k] = (uint8_t)above;
    }
    set(t, at + 8, (long)t->count);
    for (uint32_t k = 2; k < posts; k++)
        put(t, low[k]);
    set(t, at + 9, (long)t->count);
    for (uint32_t k = 2; k < posts; k++)
        put(t, high[k]);
    /* the posts in rising order of their places */
    uint8_t order[POSTS];
    for (uint32_t k = 0; k < posts; k++) {
        uint32_t j = k;
        for (; j > 0 && place[order[j - 1]] > place[k]; j--)
            order[j] = order[j - 1];
        order[j] = (uint8_t)k;
    }
    set(t, at + 10, (long)t->count);
    for (uint32_t k = 0; k < posts; k++)
        put(t, order[k]);
    return at;
}

static unsigned residue(struct table *t, struct bits *b, uint32_t type, const struct book *books, uint32_t count)
{
    unsigned at = room(t, 12);
    uint32_t begin = read(b, 24), end = read(b, 24), grouping = read(b, 24) + 1, partitions = read(b, 6) + 1;
    uint32_t groupbook = read(b, 8), stages = 0;
    uint8_t stage_bits[64];
    for (uint32_t c = 0; c < partitions; c++) {
        stage_bits[c] = (uint8_t)read(b, 3);
        if (read(b, 1))
            stage_bits[c] |= (uint8_t)(read(b, 5) << 3);
        if ((uint32_t)ilog(stage_bits[c]) > stages)
            stages = (uint32_t)ilog(stage_bits[c]);
    }
    if (b->failed || groupbook >= count) {
        refuse(t);
        return at;
    }
    /* a class word stands for `per` partitions; the class book must have room for all such words */
    long per = (long)books[groupbook].dim, total = 1;
    for (long k = 0; k < per && total * per <= 4096; k++)
        total *= (long)partitions;
    if (per < 1 || total * per > 4096 || total > (long)books[groupbook].entries) {
        refuse(t);
        return at;
    }
    set(t, at, (long)type);
    set(t, at + 1, plain(t, begin));
    set(t, at + 2, plain(t, end));
    set(t, at + 3, plain(t, grouping));
    set(t, at + 4, (long)partitions);
    set(t, at + 5, (long)groupbook);
    set(t, at + 6, (long)stages);
    set(t, at + 7, per);
    set(t, at + 8, total);
    set(t, at + 9, (long)t->count);
    for (uint32_t c = 0; c < partitions; c++)
        put(t, (long)stage_bits[c]);
    /* a class's books by stage; the stream lists those its stage bits name, class after class */
    set(t, at + 10, (long)t->count);
    for (uint32_t c = 0; c < partitions; c++)
        for (uint32_t s = 0; s < 8; s++) {
            if (!(stage_bits[c] >> s & 1)) {
                put(t, (long)NONE);
                continue;
            }
            uint32_t k = read(b, 8);
            if (k >= count || !books[k].maptype)
                refuse(t);
            put(t, (long)k);
        }
    /* a class word's digits: the classes of the partitions it stands for, the first one the highest digit */
    set(t, at + 11, (long)t->count);
    for (long word = 0; word < total; word++) {
        long left = word, weight = total / (long)partitions;
        for (long k = 0; k < per; k++) {
            put(t, left / weight);
            left %= weight;
            weight /= (long)partitions;
        }
    }
    return at;
}

static unsigned mapping(struct table *t, struct bits *b, uint32_t channels, const unsigned short *floors,
                        uint32_t floor_count, const unsigned short *residues, uint32_t residue_count)
{
    uint32_t submaps = read(b, 1) ? read(b, 4) + 1 : 1, steps = 0, magnitude = 0, angle = 0, mux[2] = { 0, 0 };
    if (read(b, 1)) {
        steps = read(b, 8) + 1;
        for (uint32_t s = 0; s < steps; s++) {
            uint32_t m = read(b, (unsigned)ilog(channels - 1)), a = read(b, (unsigned)ilog(channels - 1));
            if (m == a || m >= channels || a >= channels)
                refuse(t);
            magnitude = m;
            angle = a;
        }
    }
    if (steps > 1 || read(b, 2) != 0)
        refuse(t);
    if (submaps > 1)
        for (uint32_t c = 0; c < channels; c++)
            if ((mux[c] = read(b, 4)) >= submaps)
                refuse(t);
    unsigned at = put(t, (long)steps);
    put(t, (long)magnitude);
    put(t, (long)angle);
    put(t, (long)mux[0]);
    put(t, (long)mux[1]);
    put(t, (long)submaps);
    for (uint32_t s = 0; s < submaps && !t->refused; s++) {
        read(b, 8);                           /* (the time placeholder) */
        uint32_t f = read(b, 8), r = read(b, 8);
        if (f >= floor_count || r >= residue_count) {
            refuse(t);
            break;
        }
        put(t, (long)floors[f]);
        put(t, (long)residues[r]);
    }
    return at;
}

/* --- the headers ---------------------------------------------------------------------------------------------------- */
int vorbis_setup_read(const uint8_t *id, uint32_t id_bytes, const uint8_t *setup, uint32_t setup_bytes,
                      unsigned short *table, uint32_t limit, struct vorbis_setup *out)
{
    static const uint8_t magic[7] = { 5, 'v', 'o', 'r', 'b', 'i', 's' };
    /* identification: version 0, mono or stereo, blocks of 256 and 2,048 samples, the framing bit */
    if (id_bytes < 30 || id[7] | id[8] | id[9] | id[10] || id[11] < 1 || id[11] > 2 || id[28] != 0xb8 || !(id[29] & 1) ||
        setup_bytes < 7)
        return 0;
    for (int k = 0; k < 7; k++)
        if (setup[k] != magic[k] || id[k] != (k ? magic[k] : 1))
            return 0;
    uint32_t channels = id[11];
    struct table tab = { table, 0, limit < WORD_MAX + 1 ? limit : WORD_MAX + 1, 0 }, *t = &tab;
    struct bits bits = { setup, setup_bytes, 7 * 8, 0 }, *b = &bits;
    struct book *books = (struct book *)(void *)(table + limit);
    unsigned short floors[64], residues[64], mappings[64];
    room(t, SM1V_BOOKS_AT);
    uint32_t book_count = read(b, 8) + 1;
    room(t, 3 * book_count);
    for (uint32_t k = 0; k < book_count && !t->refused; k++)
        book(t, b, SM1V_BOOKS_AT + 3 * k, &books[k]);
    uint32_t times = read(b, 6) + 1;
    for (uint32_t k = 0; k < times; k++)
        if (read(b, 16) != 0)
            refuse(t);
    uint32_t floor_count = read(b, 6) + 1;
    for (uint32_t k = 0; k < floor_count && !t->refused; k++) {
        if (read(b, 16) != 1)
            refuse(t);                        /* (floor 0, of encoders before 2001: the program draws floor 1) */
        else
            floors[k] = (unsigned short)floor1(t, b, book_count);
    }
    uint32_t residue_count = read(b, 6) + 1;
    for (uint32_t k = 0; k < residue_count && !t->refused; k++) {
        uint32_t type = read(b, 16);
        if (type > 2)
            refuse(t);
        else
            residues[k] = (unsigned short)residue(t, b, type, books, book_count);
    }
    uint32_t mapping_count = read(b, 6) + 1;
    for (uint32_t k = 0; k < mapping_count && !t->refused; k++) {
        if (read(b, 16) != 0)
            refuse(t);
        else
            mappings[k] = (unsigned short)mapping(t, b, channels, floors, floor_count, residues, residue_count);
    }
    uint32_t modes = read(b, 6) + 1;
    uint64_t mode_long = 0;
    set(t, 2, (long)t->count);
    for (uint32_t k = 0; k < modes && !t->refused; k++) {
        uint32_t flag = read(b, 1), window = read(b, 16), transform = read(b, 16), map = read(b, 8);
        if (window || transform || map >= mapping_count) {
            refuse(t);
            break;
        }
        mode_long |= (uint64_t)flag << k;
        put(t, (long)flag);
        put(t, (long)mappings[map]);
    }
    if (read(b, 1) != 1 || b->failed || t->refused)
        return 0;
    set(t, 0, (long)modes);
    set(t, 1, ilog(modes - 1));
    set(t, 3, 128);
    set(t, 4, 1024);
    set(t, 5, (long)channels);
    set(t, 6, SM1V_BOOKS_AT);
    out->words = t->count;
    out->modes = modes;
    out->mode_long = mode_long;
    return 1;
}
