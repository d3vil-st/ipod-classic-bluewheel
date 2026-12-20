/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/remote_msos.c on the host: the BOS descriptor and the
 * Microsoft OS 2.0 descriptor set, each on a line in hex, for
 * tests/test_plugins.py to hold against the specification's layout. */
#include <stdio.h>
#include <string.h>

#include "remote_msos.h"

static void print(const unsigned char *data, unsigned int bytes)
{
    for (unsigned int i = 0; i < bytes; i++)
        printf("%02x", data[i]);
    printf("\n");
}

int main(void)
{
    unsigned char out[512];
    memset(out, 0xa5, sizeof out);
    unsigned int bytes = cfw_remote_bos(out);
    if (bytes != REMOTE_BOS_BYTES || out[bytes] != 0xa5)
        return 1;
    print(out, bytes);
    memset(out, 0xa5, sizeof out);
    bytes = cfw_remote_msos_set(out);
    if (bytes != REMOTE_MSOS_BYTES || out[bytes] != 0xa5)
        return 2;
    print(out, bytes);
    return 0;
}
