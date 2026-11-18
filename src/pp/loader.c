/* SPDX-License-Identifier: GPL-3.0-or-later */
/* CFW_EXTRA.BIN, once per boot: the 1.3 side of src/core/settings.S's
 * cfw_boot_test. The same file in the same place (the root of the rsrc
 * volume, OSOS volume 4; build.py writes it there), the same v1 header
 * checks (src/bt/extra.h), the body read to CFW_EXTRA_LOAD_ADDR and its
 * entry called. Only the file calls are OSOS 1.3's (bindings.h), and the
 * body is read in one go, as 1.3's read reports the end of the file
 * instead of the Classic's size call. It runs after the boot-time settings
 * load, as the Classic's runs after Preferences_LoadFile. */

#include "extra.h"
#include "extra_abi.h"
#include "pp.h"
#include "sites.h"

#define OSOS_FS_DATA 0x64617461u /* 'data': the only FourCC open takes */

/* OSOS 1.3's path record: a 32-bit volume, then the name, 0x108 bytes. */
struct osos_path {
    uint32_t volume;
    char text[0x104];
};
enum { VOLUME_RSRC = 4, HANDLE_BYTES = 0x30 };

typedef int (*file_open_fn)(struct osos_path *, void *handle, uint32_t flags, uint32_t fourcc);
typedef int (*file_read_fn)(void *handle, uint32_t *length, void *buffer);
typedef void (*file_close_fn)(void *handle);

static const char extra_name[] = "CFW_EXTRA.BIN";
static const char *status = "Not run";
static char failure[sizeof "Body -0000 00000000"];
uint8_t cfw_loader_ran; /* the boot got to the loader (the deck trace, lookup.c) */
#if defined(CFW_SCREENS_EXTRA)
const struct cfw_ui_engine *cfw_extra_ui;
#endif
#if defined(CFW_FEATURE_FLAC)
#include "flac_api.h"
extern const struct cfw_flac_media_api *volatile cfw_extra_flac; /* flac_hooks.c */
#endif

const char *cfw_loader_status(void) /* CFW Info, CFW Debug */
{
    return status;
}

/* "<step> <result> <bytes>", for a read that went wrong. */
static void failed(const char *step, int result, uint32_t bytes)
{
    char *out = failure;
    while (*step)
        *out++ = *step++;
    *out++ = ' ';
    if (result < 0) {
        *out++ = '-';
        result = -result;
    }
    for (int shift = 12; shift >= 0; shift -= 4)
        *out++ = "0123456789abcdef"[(result >> shift) & 0xf];
    *out++ = ' ';
    for (int shift = 28; shift >= 0; shift -= 4)
        *out++ = "0123456789abcdef"[(bytes >> shift) & 0xf];
    *out = 0;
    status = failure;
}

static void load_extra(void)
{
    /* The page after the image keeps the last boot's bytes: until the new
     * extra publishes its ABI, nothing may call through a stale one. */
    ((volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR)->magic = 0;

    unsigned char *scratch =
        OSOS_CALL(OSOS_ALLOC, void *(*)(uint32_t))(sizeof(struct osos_path) + HANDLE_BYTES);
    if (!scratch)
        return;
    for (unsigned int i = 0; i < sizeof(struct osos_path) + HANDLE_BYTES; i++)
        scratch[i] = 0;
    struct osos_path *path = (struct osos_path *)scratch;
    void *handle = scratch + sizeof(struct osos_path);
    path->volume = VOLUME_RSRC;
    for (unsigned int i = 0; i < sizeof extra_name; i++)
        path->text[i] = extra_name[i];

    status = "Not found";
    if (OSOS_CALL(OSOS_FILE_OPEN, file_open_fn)(path, handle, 0, OSOS_FS_DATA) == 0) {
        uint32_t header[CFW_EXTRA_HEADER_SIZE / 4];
        uint32_t length = CFW_EXTRA_HEADER_SIZE;
        int result = OSOS_CALL(OSOS_FILE_READ, file_read_fn)(handle, &length, header);
        uint32_t room = CFW_EXTRA_LIMIT - CFW_EXTRA_LOAD_ADDR;
        int good = result == 0 && length == CFW_EXTRA_HEADER_SIZE
                   && header[0] == CFW_EXTRA_MAGIC
                   && header[1] == (CFW_EXTRA_VERSION | CFW_EXTRA_HEADER_SIZE << 16)
                   && header[2] == CFW_EXTRA_LOAD_ADDR && header[3] < room;
        if (!good)
            failed("Head", result, length);
        if (good) {
            /* In pieces no bigger than the file's buffer (handle + 0x10): a
             * bigger read goes from the disk straight to the destination
             * (0x8f464 -> 0xa5894), which wants the physical address
             * (0x10000000 + ours), while through the buffer the CPU copies.
             * The read reports no end of file (whole pieces past it), so the
             * body says where it ends: the word after its first instruction
             * (src/pp/extra_entry.S). */
            uint32_t piece = *(uint32_t *)((char *)handle + 0x10);
            piece = piece < 0x200 ? 0x200 : piece > 0x2000 ? 0x2000 : piece;
            const uint32_t *body = (const uint32_t *)CFW_EXTRA_LOAD_ADDR;
            uint32_t loaded = 0, size = piece;
            do {
                length = size - loaded < piece ? size - loaded : piece;
                result = OSOS_CALL(OSOS_FILE_READ, file_read_fn)(
                    handle, &length, (void *)(CFW_EXTRA_LOAD_ADDR + loaded));
                loaded += length;
                if (loaded == length && loaded >= 8)
                    size = body[1] - CFW_EXTRA_LOAD_ADDR;
            } while ((result == 0 || result == OSOS_FILE_END) && length && loaded < size &&
                     size < room);
            /* A first piece past a short body is harmless: up to the BSS,
             * which the entry zeroes, or unused. */
            good = loaded >= size && size > 8 && size < room && header[3] < size;
            if (!good)
                failed("Body", result, loaded);
        }
        OSOS_CALL(OSOS_FILE_CLOSE, file_close_fn)(handle);
        if (good) {
            /* No cache maintenance: the PP502x cache is unified and the file
             * read copies with the CPU, so the code fetch sees what it wrote
             * (Rockbox's commit_discard_idcache is for DMA and the COP). */
            ((void (*)(void))(CFW_EXTRA_LOAD_ADDR + header[3]))();
            status = "Started";
            const volatile struct cfw_extra_abi *abi =
                (const volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
            if (abi->magic == CFW_EXTRA_ABI_MAGIC && abi->version == CFW_EXTRA_ABI_VERSION) {
#if defined(CFW_SCREENS_EXTRA)
                cfw_extra_ui = (const struct cfw_ui_engine *)abi->ui;
#endif
#if defined(CFW_FEATURE_BT)
                cfw_extra_radio_on = abi->bt_radio_on; /* sleep.c */
#endif
#if defined(CFW_FEATURE_FLAC)
                cfw_extra_flac = (const struct cfw_flac_media_api *)abi->flac; /* flac_hooks.c */
#endif
            } else
                status = "Old ABI";
        }
    }
    OSOS_CALL(OSOS_FREE, void (*)(void *))(scratch);
}

PATCH_ARM void cfw_settings_loaded(void *settings)
{
    /* The Preferences record for CFW_EXTRA (extra.h CFW_PREFS_ADDR), as
     * settings.S hands it over on the Classic. */
    uintptr_t record = (uintptr_t)settings + OSOS_PREFS_RECORD;
    volatile uintptr_t *slot = (volatile uintptr_t *)CFW_PREFS_ADDR;
    slot[0] = record;
    slot[1] = record ^ CFW_PREFS_KEY;
    /* The status bar's icon and provider (screens.c): RAM keeps the page
     * across a warm reset, and neither may come from the last boot, as the
     * Classic's cfw_statusbar_reset. */
    volatile uintptr_t *bar = (volatile uintptr_t *)CFW_STATUSBAR_ADDR;
    bar[0] = bar[1] = bar[2] = 0;
    OSOS_CALL(OSOS_SETTINGS_LOAD, void (*)(void *))(settings);
    cfw_loader_ran = 1;
    load_extra();
}

PATCH_CALL(OSOS_SETTINGS_LOAD_CALL, OSOS_SETTINGS_LOAD, cfw_settings_loaded);
