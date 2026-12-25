/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The keys the sysinfo plugin adds to SysInfoExtended (src/features/sysinfo.c),
 * above all BluewheelFailed. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static char written[512];
static void add_string(void *writer, const char *key, const char *value, int depth)
{
    assert(!writer && depth == 1);
    strcat(strcat(strcat(strcat(written, key), "="), value), ";");
}
static void close_dict(void *writer, int depth) { assert(!writer && !depth); strcat(written, "end"); }
#define OSOS_PLIST_ADD_STRING ((uintptr_t)add_string)
#define OSOS_PLIST_CLOSE_DICT ((uintptr_t)close_dict)
#define CFW_PATCH_H /* the host has no ARM mode, and no hooks */
#define PATCH_ARM
#define PATCH_CALL(site, callee, function) extern int cfw_no_hook
#define CFW_PLUGIN 1
#define CFW_SYSINFO_HEAD "v9.8.7"
#define CFW_SYSINFO_TAIL ""
#include "../../src/features/sysinfo.c"

static void keys(struct cfw_core_api api, const char *expected)
{
    char all[512];
    api.loaded = 256;
    api.installed = 272;
    written[0] = 0;
    cfw_plugin_ready(&api);
    cfw_sysinfo_close(0, 0);
    snprintf(all, sizeof all, "Bluewheel=v9.8.7+256;BluewheelInstalled=272;%s%s%send",
             *expected ? "BluewheelFailed=" : "", expected, *expected ? ";" : "");
    if (strcmp(written, all)) {
        printf("%s\nnot\n%s\n", written, all);
        assert(0);
    }
}

int main(void)
{
    struct cfw_core_api api = {.status = {[4] = CFW_PLUGIN_LOADED, [5] = CFW_PLUGIN_DISABLED}};
    keys(api, "");
    api.failed = (struct cfw_failure){CFW_FAILED_UNKNOWN, 0, 0, 0};
    keys(api, "unknown");
    api.failed = (struct cfw_failure){CFW_FAILED_PLUGIN, 4, 0, CFW_PHASE_INIT};
    keys(api, "4:init");
    api.failed = (struct cfw_failure){CFW_FAILED_PLUGIN, 31, 1, CFW_PHASE_READY};
    api.status[9] = CFW_PLUGIN_BAD_PARENT;
    api.status[2] = CFW_PLUGIN_BAD_HEADER;
    keys(api, "31d:ready,2:refused-2,9:refused-12");
    api.failed.kind = CFW_FAILED_NO;
    keys(api, "2:refused-2,9:refused-12");
    for (int id = 0; id < CFW_PLUGIN_IDS; id++)
        api.status[id] = CFW_PLUGIN_BAD_PARENT;
    keys(api, "0:refused-12,1:refused-12,2:refused-12,3:refused-12"); /* whole ones only */
    puts("ok");
    return 0;
}
