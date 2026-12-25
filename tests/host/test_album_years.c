/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The albums' years (src/features/album_years.h). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int full;
static void *allocate(uint32_t bytes)
{
    void *memory = full ? 0 : malloc(bytes);
    return memory ? memset(memory, 0xa5, bytes) : 0; /* OSOS's is not cleared */
}
#define ALBUM_YEARS_ALLOC ((uintptr_t)allocate)
#include "../../src/features/album_years.h"

static int reads(unsigned int year, const char *text)
{
    uint16_t out[YEAR_UNITS + 1] = {0, 0, 0, 0, 0xffff};
    year_text(out, year);
    for (int i = 0; i < YEAR_UNITS; i++)
        if (out[i] != text[i])
            return 0;
    return out[YEAR_UNITS] == 0xffff;
}

int main(void)
{
    assert(reads(1977, "1977") && reads(2026, "2026") && reads(85, "0085") && reads(65535, "5535"));

    full = 1;
    add_year(1, 2000); /* no memory: nothing kept, nothing broken */
    assert(!find_year(1));
    full = 0;
    /* Tokens and small indexes alike, many more than one batch and the lists. */
    for (uint32_t i = 0; i < 5000; i++)
        add_year(i % 2 ? i : i * 0x10040u, 1900 + i % 120);
    for (uint32_t i = 0; i < 5000; i++) {
        const struct album_year *found = find_year(i % 2 ? i : i * 0x10040u);
        assert(found && found->year == 1900 + i % 120);
    }
    assert(!find_year(5001) && !find_year(0xffffffffu));
    puts("ok");
    return 0;
}
