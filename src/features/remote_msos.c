/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The remote plugin's interface for Windows: Microsoft OS 2.0 descriptors
 * (Microsoft's "Microsoft OS 2.0 Descriptors Specification"), so Windows 8.1
 * and later bind their own WinUSB driver to the interface by themselves.
 *
 * In Screen Sharing the device descriptor says USB 2.01 (remote.c), so Windows
 * asks for the BOS descriptor; its platform capability with the Microsoft OS
 * 2.0 UUID names the vendor request that gives the descriptor set and the
 * set's length; the set says WINUSB for interface 1 and the interface GUID a
 * client opens it by. Not Microsoft OS 1.0 (string descriptor 0xEE): Windows
 * asks for that only the first time it sees a vendor, product and release,
 * and every computer that has seen an iPod remembers "none".
 *
 * Little-endian throughout. OSOS-free: the host tests build it. */
#include "remote_msos.h"

/* The Microsoft OS 2.0 platform capability's UUID,
 * D8DD60DF-4589-4CC7-9CD2-659D9E648A9F, in its bytes' order. */
static const uint8_t ms_os_20_uuid[16] = {0xdf, 0x60, 0xdd, 0xd8, 0x89, 0x45, 0xc7, 0x4c,
                                          0x9c, 0xd2, 0x65, 0x9d, 0x9e, 0x64, 0x8a, 0x9f};
#define WINDOWS_8_1 0x06030000u
/* Bluewheel's own: the remote plugin's interface, for clients to find it. */
static const char interface_guid[] = "{6B7E832C-96F2-4B1C-95F8-9227524D464D}";

static uint8_t *put8(uint8_t *at, uint32_t value)
{
    *at = (uint8_t)value;
    return at + 1;
}

static uint8_t *put16(uint8_t *at, uint32_t value)
{
    return put8(put8(at, value), value >> 8);
}

static uint8_t *put32(uint8_t *at, uint32_t value)
{
    return put16(put16(at, value), value >> 16);
}

/* ASCII as UTF-16, its NUL included; `extra` more NULs after it. */
static uint8_t *put_utf16(uint8_t *at, const char *text, uint32_t extra)
{
    do
        at = put16(at, (uint8_t)*text);
    while (*text++);
    while (extra--)
        at = put16(at, 0);
    return at;
}

uint32_t cfw_remote_bos(uint8_t *out)
{
    uint8_t *at = out;
    at = put8(at, 5), at = put8(at, 0x0f);            /* BOS */
    at = put16(at, REMOTE_BOS_BYTES), at = put8(at, 2);
    at = put8(at, 7), at = put8(at, 0x10);            /* USB 2.0 Extension: no LPM */
    at = put8(at, 0x02), at = put32(at, 0);
    at = put8(at, 28), at = put8(at, 0x10);           /* platform: Microsoft OS 2.0 */
    at = put8(at, 0x05), at = put8(at, 0);
    for (uint32_t i = 0; i < sizeof ms_os_20_uuid; i++)
        at = put8(at, ms_os_20_uuid[i]);
    at = put32(at, WINDOWS_8_1), at = put16(at, REMOTE_MSOS_BYTES);
    at = put8(at, REMOTE_MS_VENDOR_CODE), at = put8(at, 0);   /* no alternate enumeration */
    return (uint32_t)(at - out);
}

uint32_t cfw_remote_msos_set(uint8_t *out)
{
    static const char name[] = "DeviceInterfaceGUIDs";
    const uint32_t name_bytes = 2 * sizeof name;                  /* its NUL included */
    const uint32_t data_bytes = 2 * (sizeof interface_guid + 1);  /* a REG_MULTI_SZ: two NULs */
    const uint32_t property = 10 + name_bytes + data_bytes, compatible = 20;
    const uint32_t function = 8 + compatible + property, configuration = 8 + function;
    uint8_t *at = out;
    at = put16(at, 10), at = put16(at, 0x00);                     /* the set's header */
    at = put32(at, WINDOWS_8_1), at = put16(at, 10 + configuration);
    at = put16(at, 8), at = put16(at, 0x01);                      /* configuration subset: the */
    at = put8(at, 0), at = put8(at, 0), at = put16(at, configuration);   /* first (its index) */
    at = put16(at, 8), at = put16(at, 0x02);                      /* function subset */
    at = put8(at, REMOTE_INTERFACE), at = put8(at, 0), at = put16(at, function);
    at = put16(at, compatible), at = put16(at, 0x03);             /* compatible ID */
    static const char winusb[16] = "WINUSB";                      /* and a sub-ID of zeros */
    for (uint32_t i = 0; i < sizeof winusb; i++)
        at = put8(at, (uint8_t)winusb[i]);
    at = put16(at, property), at = put16(at, 0x04);               /* registry property */
    at = put16(at, 7), at = put16(at, name_bytes);                /* REG_MULTI_SZ */
    at = put_utf16(at, name, 0);
    at = put16(at, data_bytes);
    at = put_utf16(at, interface_guid, 1);
    return (uint32_t)(at - out);
}
