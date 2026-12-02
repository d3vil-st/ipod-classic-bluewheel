/* SPDX-License-Identifier: GPL-3.0-or-later */
/* For the Python test (tests/test_vorbis_host.py): a stream's setup table for the DSP program's decoder, as the
 * firmware makes it (src/formats/vorbis_setup.c), and its audio packets.
 *
 *   test_vorbis_table <in.ogg> <out>
 *
 * The file, in 32-bit words: the table's halfwords and those words; then for each audio packet its bytes and
 * those bytes, padded to words. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vorbis_layout.h"
#include "vorbis_setup.h"

static void fail(const char *what, long a, long b)
{
    fprintf(stderr, "FAIL: %s (%ld, %ld)\n", what, a, b);
    exit(1);
}

static void word(FILE *out, unsigned v)
{
    uint32_t w = v;
    fwrite(&w, 4, 1, out);
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    FILE *f = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    if (!f || !out)
        fail("cannot open", 0, 0);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *file = malloc((size_t)size + 1);
    if (fread(file, 1, (size_t)size, f) != (size_t)size)
        fail("cannot read", 0, 0);
    static unsigned char packet[1 << 16], id[64];
    static unsigned short table[SM1V_TABLE_WORDS + VORBIS_SETUP_SCRATCH];
    long at = 0, bytes = 0, packets = 0, id_bytes = 0;
    int headers = 0;
    while (at + 27 <= size) {
        if (memcmp(file + at, "OggS", 4))
            fail("not a page", at, 0);
        int segments = file[at + 26];
        const unsigned char *lacing = file + at + 27;
        at += 27 + segments;
        for (int s = 0; s < segments; s++) {
            memcpy(packet + bytes, file + at, lacing[s]);
            bytes += lacing[s];
            at += lacing[s];
            if (lacing[s] == 255)
                continue;
            if (headers < 3) {
                if (headers == 0 && bytes <= (long)sizeof id) {
                    memcpy(id, packet, (size_t)bytes);
                    id_bytes = bytes;
                }
                if (++headers == 3) {
                    struct vorbis_setup setup;
                    if (!vorbis_setup_read(id, (uint32_t)id_bytes, packet, (uint32_t)bytes, table, SM1V_TABLE_WORDS, &setup))
                        fail("no table", 0, 0);
                    word(out, setup.words);
                    for (unsigned k = 0; k < setup.words; k++)
                        word(out, table[k]);
                }
                bytes = 0;
                continue;
            }
            word(out, (unsigned)bytes);
            fwrite(packet, 1, (size_t)bytes, out);
            fwrite("\0\0\0", 1, (size_t)(-bytes & 3), out);
            packets++;
            bytes = 0;
        }
    }
    fclose(out);
    printf("%ld packets\nok\n", packets);
    return 0;
}
