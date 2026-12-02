/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A Vorbis stream's setup as the DSP program's packet decoder reads it: one table of halfwords, made from the
   stream's identification and setup headers (Vorbis I, section 4.2) when a track is opened and when it is set up.

   The table (every "->" counts from its start):
     [0] modes  [1] bits of a mode number  [2] -> modes: (block flag, -> mapping) each
     [3] coefficients of a short block  [4] of a long one  [5] channels
     [6] -> books (SM1V_BOOKS_AT): (-> root, dimension (0: a book without vectors), -> fast table) each
     mapping: [0] coupling steps (0 / 1)  [1] magnitude channel  [2] angle channel  [3] [4] the channels' submaps
              [5] submaps, then (-> floor, -> residue) each
     floor:   [0] multiplier  [1] bits of a post's value  [2] the values' range  [3] partitions  [4] posts
              [5] -> partition classes  [6] -> classes: (dimension, subclass bits, master book, 8 books (0xffff:
              none)) each  [7] -> posts' places  [8] -> low neighbours  [9] -> high neighbours
              [10] -> posts in rising order
     residue: [0] type  [1] begin  [2] end  [3] partition size  [4] classes  [5] the class book  [6] stages
              [7] classes a codeword  [8] class words (classes ^ [7])  [9] -> stage bits of a class
              [10] -> books (class * 8 + stage, 0xffff: none)  [11] -> the class words' digits ([7] each)
     a book's tree: nodes of two halfwords (bit 0, bit 1), from its root: 0x8000 | payload = a leaf, else the
              node's number in the book (* 2 + root). A leaf's payload: the entry (books without vectors), or
              where its vector starts in the table (whole numbers of 16 bits; they lie behind the tree).
     a book's fast table: for each value of the next SM1V_FAST bits (the first bit lowest) two halfwords: the leaf
              those bits reach and its code's length, or the node they lead to and SM1V_FAST. */
#ifndef VORBIS_SETUP_H
#define VORBIS_SETUP_H
#include <stdint.h>

struct vorbis_setup {
    uint32_t words;           /* the table's halfwords */
    uint32_t modes;           /* the modes, and which use the long blocks (bit m: mode m) */
    uint64_t mode_long;
};

/* What the reader keeps past the table's limit while it reads: the books' sizes (table holds limit +
   VORBIS_SETUP_SCRATCH halfwords; limit even). */
#define VORBIS_SETUP_SCRATCH (3u * 256u)

/* The table of a stream into table[0 .. limit - 1], from its identification header (30 bytes) and its setup
   header. 1, or 0 for a stream the DSP's decoder does not take: other than mono or stereo or blocks of 256 /
   2,048, a floor of type 0, more than one coupling step, a book of one entry or with vectors that are not whole
   numbers of 16 bits, a table over the limit; and a header that is not well formed. */
int vorbis_setup_read(const uint8_t *id, uint32_t id_bytes, const uint8_t *setup, uint32_t setup_bytes,
                      unsigned short *table, uint32_t limit, struct vorbis_setup *out);
#endif
