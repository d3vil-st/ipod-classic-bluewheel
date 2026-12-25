/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The debug plugin: a developer's switch and page.
 *
 * While it is loaded the loader loads each feature's debug sidecar after the
 * feature (plugin.h), under Settings > Debug, its menu (src/ui/debug.ui),
 * where the sidecars put their pages; and Debug > CFW Info says what
 * this start loaded: the masks the core hands every plugin, one bit per
 * plugin id (build.py PROFILE_BITS), in hex. The page's text is resources,
 * fixed when the plugin is built; its numbers are written into the bank's
 * copy of them once every plugin is loaded, over the placeholders the text
 * has for them: "@@BW", a letter, three more characters, eight in all for
 * eight digits.
 *
 * Debug > Plugin Errors has the last lines of the plugins' log, the newest
 * first (plugin_log.c: the starts that failed and the plugins that were
 * refused). It is loaded after a failed start too, unless it was what failed.
 * Its task reads the file once the disk can be used, and again when the base
 * has written a line. */
#include "osos.h"
#include "plugin.h"
#include "plugin_debug.h"

#ifndef CFW_PLUGIN_FIRST_ID
#error "build.py defines CFW_PLUGIN_FIRST_ID, the first of the plugin's resource IDs"
#endif

static void fill(char letter, uint32_t value)
{
    const char tag[3] = {'B', 'W', letter};
    cfw_debug_hex(cfw_debug_slot(CFW_PLUGIN_FIRST_ID, tag), value);
}

/* The page's paragraphs: "@@BW1" to "@@BW5" in as many characters as a line has. */
#define LINES 5u
#define LINE_ROOM 143u
static volatile char *lines[LINES];
static const struct cfw_core_api *core;

static void show(uint32_t line, const char *text, uint32_t length)
{
    volatile char *slot = lines[line];
    if (!slot)
        return;
    for (uint32_t i = 0; i < length && i < LINE_ROOM - 1; i++)
        slot[i] = text[i];
    slot[length < LINE_ROOM - 1 ? length : LINE_ROOM - 1] = 0;
}

static void show_log(const char *log, uint32_t used)
{
    for (uint32_t line = 0; line < LINES; line++) {
        uint32_t start = used;
        while (start && log[start - 1] != '\n')
            start--;
        if (used)
            show(line, log + start, used - start);
        else
            show(line, line ? " " : "None", line ? 1 : 4);
        used = start ? start - 1 : 0;
    }
}

static void log_task(int argc, char **argv)
{
    static char log[LINES * LINE_ROOM];
    uint32_t seen = 0, shown = 0;
    (void)argc;
    (void)argv;
    for (;;) {
        osos_task_sleep(200);
        uint32_t changes = core->log_changes;
        if (shown && changes == seen)
            continue;
        int used = core->log_read(log, sizeof log);
        if (used < 0)
            continue;
        show_log(log, (uint32_t)used);
        seen = changes;
        shown = 1;
    }
}

void cfw_plugin_ready(const struct cfw_core_api *api)
{
    core = api;
    for (uint32_t line = 0; line < LINES; line++) {
        const char tag[3] = {'B', 'W', (char)('1' + line)};
        lines[line] = cfw_debug_slot(CFW_PLUGIN_FIRST_ID, tag);
        show(line, line ? " " : "Not read yet", line ? 1 : 12);
    }
    osos_task_spawn("CFWD", log_task, 0x20, 0x2000);
    fill('L', api->loaded);
    fill('I', api->installed);
    fill('X', api->disabled);
    fill('D', api->debugged);
    fill('B', api->builtin);
    fill('S', api->safe);
    /* The loader's trace as this start found it: how many starts before this
     * one it lasted through (0: it was gone), and where the last one got to,
     * plugin.h's CFW_PHASE_*, plugin id, sidecar and safe mode, two digits
     * each. */
    fill('T', api->found.starts);
    fill('P', (uint32_t)api->found.phase << 24 | (uint32_t)api->found.id << 16 |
                  (uint32_t)api->found.sidecar << 8 | api->found.safe);
}
