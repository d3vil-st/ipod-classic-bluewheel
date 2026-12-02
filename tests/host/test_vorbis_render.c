/* SPDX-License-Identifier: GPL-3.0-or-later */
/* For the Python test (tests/test_vorbis_host.py): what the DSP decoder's model made of a stream's packets - each
 * packet's residues and operation list - carried out by a float model of the program's renderer (vorbis_model.h)
 * and compared with a reference decode of the stream.
 *
 *   test_vorbis_render <model output> <reference s16le pcm>
 *
 * The model output, in 32-bit words, per packet: flags (1: it follows no other - a track's start, a seek), the
 * block's coefficients, the sample pairs its start hands over, the list's length, the list's halfwords (a word
 * each), the two channels' residues (2 * 1,024 words). A packet that follows no other must hand over SM1V_LEAD
 * pairs of silence; the others the stream's samples, where they belong. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vorbis_model.h"

static uint32_t *read_file(const char *path, long *words)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        model_fail("cannot open", 0, 0);
    fseek(f, 0, SEEK_END);
    long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t *data = malloc((size_t)bytes + 4);
    if (fread(data, 1, (size_t)bytes, f) != (size_t)bytes)
        model_fail("cannot read", 0, 0);
    fclose(f);
    *words = bytes / 4;
    return data;
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    long words = 0, ref_words = 0;
    const uint32_t *in = read_file(argv[1], &words), *end = in + words;
    const int16_t *ref = (const int16_t *)(const void *)read_file(argv[2], &ref_words);
    long ref_pairs = ref_words, packets = 0, position = 0, compared = 0, lead = 0, worst = 0, before = 0;
    double signal[2] = { 0, 0 }, noise[2] = { 0, 0 };
    while (in + 4 <= end) {
        uint32_t flags = in[0], count = in[1], pairs = in[2], length = in[3];
        in += 4;
        if (length > SM1V_LIST_MAX || in + length + 2048 > end)
            model_fail("a packet's record", packets, length);
        for (uint32_t k = 0; k < length; k++)
            y_memory[SM1V_Y_LIST + k] = (unsigned short)in[k];
        in += length;
        for (uint32_t k = 0; k < 2048; k++)
            x_memory[SM1V_X_DATA0 + k] = in[k];
        in += 2048;
        int first = flags & 1, ring = (int)(packets & 1);
        y_memory[ring ? 7 : 5] = 0;
        run_list();
        if (y_memory[1] != 2 || y_memory[2] != 0x800 || y_memory[4] != 0x10 || y_memory[ring ? 7 : 5] != 1 ||
            y_memory[ring ? 8 : 6] != 2 * pairs)
            model_fail("the ring's header", packets, y_memory[ring ? 8 : 6]);
        const unsigned short *pcm = y_memory + (ring ? SM1V_Y_PCM1 : SM1V_Y_PCM0);
        if (first) {
            if (pairs != SM1V_LEAD)
                model_fail("a lead-in's length", packets, pairs);
            for (uint32_t i = 0; i < 2 * pairs; i++)
                if (pcm[i])
                    model_fail("the lead-in is not silent", packets, i);
            lead++;
        } else {
            if (pairs != (before + count) / 2)
                model_fail("pairs handed over", pairs, (before + count) / 2);
            /* (the packets behind a seek's first give the stream's samples again, where they belong) */
            for (uint32_t i = 0; i < pairs && position + i < ref_pairs; i++) {
                for (int c = 0; c < 2; c++) {
                    long got = (int16_t)pcm[2 * i + c], want = ref[2 * (position + i) + c], e = labs(got - want);
                    signal[c] += (double)want * want;
                    noise[c] += (double)e * e;
                    if (e > worst)
                        worst = e;
                }
                compared++;
            }
        }
        if (before)
            position += (before + count) / 2;  /* (the stream's own count: a seek's first packet has its samples too) */
        before = count;
        packets++;
    }
    double snr[2];
    for (int c = 0; c < 2; c++)
        snr[c] = 10 * log10((signal[c] + 1e-9) / (noise[c] + 1e-9));
    printf("%ld packets, %ld lead-ins, %ld pairs compared, SNR %.1f / %.1f dB, largest error %ld\n", packets, lead,
           compared, snr[0], snr[1], worst);
    if (packets < 10 || compared < 1000 || snr[0] < 60 || snr[1] < 60 || worst > 3)
        model_fail("the output is not the reference's", (long)snr[0], worst);
    printf("ok\n");
    return 0;
}
