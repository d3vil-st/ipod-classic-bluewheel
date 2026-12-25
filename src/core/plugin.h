/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Plugins: features as files on the rsrc volume, loaded at boot.
 *
 * A plugin is one file, plugins/<name>.bwp (toolkit/plugin.py makes it,
 * src/core/plugins.c loads it):
 *
 *   header      struct cfw_plugin_header
 *   image       code and data, linked at 0
 *   relocations uint32_t offsets into the image of the words that hold an
 *               address inside the plugin: the loader adds where it put the
 *               image
 *   hooks       struct cfw_plugin_hook, the plugin's PATCH_* records
 *               (patch.h): the loader checks every site holds what the
 *               record expects, then writes them all, or none
 *
 * The loader puts the image, its zeroed BSS and the hook records into one
 * block of OSOS's heap, so a plugin that is not loaded takes no RAM.
 *
 * OSOS can't write the rsrc volume, so which of the plugins there are
 * switched off is kept in the store (struct cfw_store): a record in a block
 * of the firmware partition that nothing else uses, which a computer never
 * sees and every flash writes anew (the installer's choice; all zero: none
 * switched off). The loader's watchdog keeps its flags there too.
 *
 * A feature is compiled once, the same for every iPod. What only a developer
 * wants of it is a second file, its sidecar plugins/<name>-debug.bwp, built
 * from the feature's debug sources against that very feature file (the
 * header's parent is the feature file's crc32). Sidecars have no id of their
 * own: the loader loads a feature's sidecar right after the feature, when the
 * debug plugin (CFW_PLUGIN_DEBUG in the name table) is loaded. */
#ifndef CFW_PLUGIN_H
#define CFW_PLUGIN_H
#include <stdint.h>

#define CFW_PLUGIN_MAGIC  0x4c505742u /* 'BWPL' */
#define CFW_PLUGIN_FORMAT 1
/* struct cfw_core_api's version: a plugin built for another one is refused. */
#define CFW_PLUGIN_API    1
#define CFW_PLUGIN_NONE   0xffffffffu /* init / ready / resources: the plugin has none */
#define CFW_PLUGIN_IDS    32          /* ids 0..31: the feature's bit (build.py PROFILE_BITS) */
/* header flags */
#define CFW_PLUGIN_SIDECAR 1u         /* a feature's debug sidecar; `parent` is that file's crc32 */

struct cfw_plugin_header {
    uint32_t magic;
    uint16_t format, header_size;
    uint32_t firmware;    /* the stock osos it was built for (build.py firmware_tag) */
    uint32_t api;
    uint32_t id;          /* a sidecar's: its feature's */
    uint32_t image_size;  /* bytes, a multiple of 4 */
    uint32_t bss_size;    /* bytes, a multiple of 4 */
    /* Offsets into the image (bit 0: Thumb) of cfw_plugin_init and
     * cfw_plugin_ready, or CFW_PLUGIN_NONE. */
    uint32_t init, ready;
    /* Offset into the image of its struct cfw_plugin_resources (the symbol
     * cfw_plugin_resources), or CFW_PLUGIN_NONE. */
    uint32_t resources;
    uint32_t reloc_count, hook_count;
    uint32_t crc32;       /* zlib's, of everything after the header */
    uint32_t flags, parent;
};
_Static_assert(sizeof(struct cfw_plugin_header) == 60, "toolkit/plugin.py HEADER");

/* A hook as the file holds it: patch.h's kinds; `value` is the word to write
 * (kind 1) or the offset into the image of the ARM code the site goes to. */
struct cfw_plugin_hook {
    uint32_t kind, address, before, before2, value;
};
_Static_assert(sizeof(struct cfw_plugin_hook) == 20, "toolkit/plugin.py HOOK");

/* Why a plugin is not loaded (cfw_core_api.status, by id). */
enum {
    CFW_PLUGIN_ABSENT = 0,    /* no file in plugins/ */
    CFW_PLUGIN_LOADED = 1,
    CFW_PLUGIN_BAD_HEADER,    /* short, or not a plugin of this format */
    CFW_PLUGIN_BAD_FIRMWARE,  /* built for another firmware */
    CFW_PLUGIN_BAD_API,       /* built for another core */
    CFW_PLUGIN_BAD_ID,        /* not the id its name has, or loaded already */
    CFW_PLUGIN_NO_MEMORY,
    CFW_PLUGIN_BAD_FILE,      /* cut short, or the checksum differs */
    CFW_PLUGIN_BAD_RELOC,
    CFW_PLUGIN_BAD_HOOK,      /* a site holds something else, or no trampoline is left */
    CFW_PLUGIN_REFUSED,       /* its cfw_plugin_init returned non-zero */
    CFW_PLUGIN_DISABLED,      /* switched off in the store, or safe mode */
    CFW_PLUGIN_BAD_PARENT,    /* a sidecar of another build of its feature */
};

/* The store, at CFW_STORE_OFFSET of the firmware partition (of the bundle a
 * flash writes there): the header's and the directory's blocks are at 0 and
 * 0x5000, and Apple's bundles leave what is between zero. */
#define CFW_STORE_MAGIC   0x54535742u /* 'BWST' */
#define CFW_STORE_VERSION 1
#define CFW_STORE_OFFSET  0x2000u
#define CFW_STORE_BYTES   0x1000u     /* ours from the offset on */
/* flags: the watchdog. LOADING is set while the plugins load and for OSOS's
 * first half minute with them; a start that finds it set follows one that
 * did not get that far, and loads only what is CFW_PLUGIN_ALWAYS (the Plugins
 * menu, to switch the culprit off) under SAFE_LOADING. A start that finds
 * that one set loads nothing at all. */
#define CFW_STORE_LOADING      1u
#define CFW_STORE_SAFE_LOADING 2u

struct cfw_store {
    uint32_t magic;
    uint16_t version, size;
    uint32_t disabled;    /* bit per plugin id that has a file and is not to be loaded */
    uint32_t flags;
    uint32_t crc32;       /* zlib's, of what is before it */
};
_Static_assert(sizeof(struct cfw_store) == 20, "toolkit/plugin.py STORE");

/* Where the loader is, kept in RAM that nothing else uses and no start clears
 * (between OSOS's data and its heap, which starts CFW_TRACE_ROOM later), so
 * that a start that follows a crash can say what was running. A restart
 * leaves RAM as it is; without power it is noise, and the checksum says so. */
#define CFW_TRACE_MAGIC 0x52544c50u /* 'PLTR' */
#define CFW_TRACE_ROOM  0x100u
enum {
    CFW_PHASE_NONE = 0,
    CFW_PHASE_LOAD,    /* reading a plugin's file into place */
    CFW_PHASE_INIT,    /* in its cfw_plugin_init */
    CFW_PHASE_HOOKS,   /* its hooks and menus going in */
    CFW_PHASE_READY,   /* in its cfw_plugin_ready */
    CFW_PHASE_RUN,     /* everything loaded: OSOS runs with it, watched */
    CFW_PHASE_DONE,    /* the watchdog was satisfied */
};

/* What the last start failed at (cfw_core_api.failed), known to the start that
 * follows it: the store's flags say that it failed, the trace what it was at. */
enum {
    CFW_FAILED_NO = 0,
    CFW_FAILED_UNKNOWN, /* everything was loaded, or the trace is gone */
    CFW_FAILED_PLUGIN,  /* `id` (its debug sidecar), in `phase` */
};
struct cfw_failure {
    uint8_t kind, id, sidecar, phase;
} __attribute__((aligned(4))); /* a word, to copy as one */

struct cfw_trace {
    uint32_t magic;
    uint8_t phase, id, sidecar, safe; /* of LOAD to READY: which plugin, or its debug sidecar */
    uint32_t starts; /* since the RAM last lost it, this one included */
    struct cfw_failure owed; /* a failed start's that is not in the log yet (plugin_log.c) */
    uint32_t crc32;  /* zlib's, of what is before it */
};
_Static_assert(sizeof(struct cfw_trace) == 20, "one cache line has it");

/* cfw_core_api.safe */
enum {
    CFW_SAFE_NO = 0,
    CFW_SAFE_MENU,     /* after a start that failed: only CFW_PLUGIN_ALWAYS plugins */
    CFW_SAFE_NOTHING,  /* after a safe start that failed too, or iPod_Control/Device/NoPlugins */
};

/* A plugin's handler for the Settings actions of its menus (those whose names
 * start with the prefix it registered): UI task. */
typedef int (*cfw_action_fn)(void *controller, const char *action, uint32_t argument);
/* A plugin's answer to a property read of the Settings model (a row's
 * binding to a value that is no resource): `type` is what is asked for
 * ('BMap': *out takes the image, osos_ui_bitmap). 1 when the property is the
 * plugin's, read or not; 0 for the next handler and OSOS. UI task. */
typedef int (*cfw_property_fn)(uint32_t type, uint32_t property, uintptr_t *out);
/* The audio output's fill, from a plugin instead of OSOS's mixer: *out takes
 * a block of `frames` frames of 16-bit stereo and 1 is returned, or 0 for
 * the mixer to give this one. I/O task. */
typedef int (*cfw_audio_source_fn)(uint32_t frames, void **out);
/* A block the mixer gave the output: I/O task. */
typedef void (*cfw_audio_block_fn)(const int16_t *pcm, uint32_t frames);
/* What happens to the iPod as a whole (cfw_core_api.events). */
enum {
    CFW_EVENT_DISK_MODE_ENTER = 1, /* the computer is about to take the disk */
    CFW_EVENT_DISK_MODE_EXIT,      /* the iPod has it back, the database is loaded:
                                    * at boot too, and it may have been synced */
};
typedef void (*cfw_event_fn)(uint32_t event);

/* What the core hands a plugin. Append only; a change of what is there is a
 * new CFW_PLUGIN_API. */
struct cfw_core_api {
    uint32_t version;                    /* CFW_PLUGIN_API */
    void *preferences;                   /* the Preferences record OSOS loaded */
    uint32_t loaded;                     /* bit per loaded plugin's id */
    uint8_t status[CFW_PLUGIN_IDS];      /* CFW_PLUGIN_*, by id */
    /* Bit per plugin with a file on the volume (loaded, or not: status says
     * why), and per plugin the store has switched off. */
    uint32_t installed, disabled;
    uint32_t safe;                       /* CFW_SAFE_* */
    /* What the base itself has built in, by the same bits (lba48, the
     * developer flags: build.py base_features). */
    uint32_t builtin;
    /* Bit per loaded plugin whose debug sidecar is loaded with it, and per
     * plugin that can't be switched off (CFW_PLUGIN_ALWAYS). */
    uint32_t debugged, always;
    /* Switch plugins off for the starts to come: the store's mask
     * (CFW_PLUGIN_ALWAYS plugins are left out of it). `disabled` has it at
     * once and a task writes it to the disk; a restart and disk mode wait for
     * that. Not 0: it can't be written. This start's plugins stay as they
     * are. */
    int (*set_disabled)(uint32_t mask);
    /* One interface per plugin id, for the other plugins: what a feature
     * offers (its sidecar finds its state there, another feature its calls).
     * A plugin publishes in cfw_plugin_init and looks others up from
     * cfw_plugin_ready on; 0 while nothing is published. */
    void (*publish)(uint32_t id, const void *interface);
    const void *(*lookup)(uint32_t id);
    /* Menus. The actions of a plugin's pages and rows go to the handler
     * registered for their prefix ("CFW_BT_"). settings_model is the Settings
     * model once OSOS has read a property through it (0 before): a plugin
     * that rewrote a value Str notifies it (osos_model_notify, '****', the
     * Str's id) and the views bound to it repaint. */
    void (*actions)(const char *prefix, cfw_action_fn handler);
    void *settings_model;
    /* Restart the iPod now, as it restarts after a firmware update: what is
     * not saved yet is lost, as with the reset keys. The watchdog is stood
     * down first, so a restart in its half minute is no failed start. Does
     * not return. */
    void (*restart)(void);
    /* The Settings model's property reads go through `handler` first. */
    void (*properties)(cfw_property_fn handler);
    /* The places of OSOS more than one plugin wants, which are the base's
     * hooks (plugin_shared.c); a plugin with a hook of its own there is not
     * built. The audio output's fill: one plugin's `source` in place of the
     * mixer (0 takes it away), and the blocks the mixer gives, to every
     * observer. The iPod's events (CFW_EVENT_*), to every listener. */
    void (*audio_source)(cfw_audio_source_fn source);
    void (*audio_observer)(cfw_audio_block_fn observer);
    void (*events)(cfw_event_fn listener);
    /* What the last start failed at, and the trace as this start found it
     * (zero when it was gone): for sysinfo and CFW Info. */
    struct cfw_failure failed;
    struct cfw_trace found;
    /* The log of failed starts and refused plugins (plugin_log.c): its last
     * `room` - 1 bytes into `out` with a 0 after them, and how many, or -1
     * when the disk can't be used now. Not on the UI task: the disk may have
     * to start. log_changes counts what was written since the start. */
    int (*log_read)(char *out, uint32_t room);
    volatile uint32_t log_changes;
};

/* A plugin may define these (toolkit/plugin.py finds them by name).
 * cfw_plugin_init runs once the image is in place, before its hooks are
 * installed: non-zero refuses the load. cfw_plugin_ready runs after every
 * plugin is loaded (api->loaded, status and installed are final). */
int cfw_plugin_init(const struct cfw_core_api *api);
void cfw_plugin_ready(const struct cfw_core_api *api);

/* The base's: the store's changes are on the disk when it returns
 * (plugins.c; before disk mode, plugin_shared.c). */
void cfw_plugins_store_settle(void);

/* --- the loader's parts that need no OSOS (plugins.c; host tests) --- */

#define CFW_TRAMPOLINES 64 /* one per PATCH_CALL / PATCH_BRANCH of the loaded plugins */

uint32_t cfw_plugin_crc(uint32_t crc, const void *data, uint32_t size);
/* `parent`: 0 for a feature, which must not be loaded yet (`loaded`); for a
 * sidecar, the crc32 of the feature file it is loaded after. */
int cfw_plugin_header_check(const struct cfw_plugin_header *header, uint32_t firmware,
                            uint32_t id, uint32_t loaded, const uint32_t *parent);
int cfw_plugin_relocate(uint32_t *image, uint32_t image_size, uint32_t base,
                        const uint32_t *relocs, uint32_t count);
/* `trampoline`: the address of the pool, CFW_TRAMPOLINES slots of two words;
 * `used`: how many of them are taken. apply returns the new count. */
int cfw_plugin_hooks_check(const struct cfw_plugin_hook *hooks, uint32_t count,
                           uint32_t image_size, uint32_t trampoline, uint32_t used);
uint32_t cfw_plugin_hooks_apply(const struct cfw_plugin_hook *hooks, uint32_t count,
                                uint32_t base, uint32_t trampoline, uint32_t used);
int cfw_store_valid(const struct cfw_store *store);
void cfw_store_seal(struct cfw_store *store);
int cfw_store_block_ours(const uint8_t *block, uint32_t size);
/* What a start loads, from the store's flags as it found them and whether the
 * NoPlugins file is there: CFW_SAFE_*, and in *flags what the store's flags
 * are to be while it loads. */
uint32_t cfw_store_start(uint32_t found, int no_plugins, uint32_t *flags);
/* Whether a start loads a plugin that has a file: its name-table flags, whether
 * the store has it off, CFW_SAFE_*, and whether the last start failed in it. */
int cfw_plugin_wanted(uint32_t flags, int disabled, uint32_t safe, int failed);
int cfw_trace_valid(const struct cfw_trace *trace);
void cfw_trace_seal(struct cfw_trace *trace);
/* What the last start failed at, from the store's flags and the trace (0: not
 * valid) as this start found them. */
struct cfw_failure cfw_failure_of(uint32_t found, const struct cfw_trace *trace);
/* Whether a status (cfw_core_api.status) is a plugin the loader refused. */
static inline int cfw_plugin_refused(uint32_t status)
{
    return status != CFW_PLUGIN_ABSENT && status != CFW_PLUGIN_LOADED &&
           status != CFW_PLUGIN_DISABLED;
}

/* The name table build.py generates (plugin_names.c): the plugins this
 * firmware has, in load order. */
#define CFW_PLUGIN_ALWAYS 1u /* loads in safe mode too, can't be switched off: the Plugins menu */
/* While it is loaded, the features' sidecars are loaded; it loads in safe mode
 * too, to show what failed, but without them and not if it was itself. */
#define CFW_PLUGIN_DEBUG  2u
struct cfw_plugin_name {
    uint32_t id;
    const char *name;
    uint32_t flags;
    const char *title; /* as Settings > Plugins calls it */
};
extern const struct cfw_plugin_name cfw_plugin_names[];
extern const uint32_t cfw_plugin_name_count;

void cfw_plugins_load(void);
void cfw_cache_flush(void); /* plugin_cache.S */

#endif
