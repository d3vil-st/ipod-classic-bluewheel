/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CFW_H
#define CFW_H

/* Whether `text`, an action OSOS hands us or 0, is exactly `wanted`. */
static inline int cfw_string_equal(const char *text, const char *wanted)
{
    for (unsigned int i = 0; text && text[i] == wanted[i]; i++)
        if (!wanted[i])
            return 1;
    return 0;
}

#endif
