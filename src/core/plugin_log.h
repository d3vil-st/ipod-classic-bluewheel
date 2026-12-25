/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The base's log of what went wrong with plugins (plugin_log.c): a small text
 * file on the music partition, a line for a start that failed and for a plugin
 * the loader refused. */
#ifndef CFW_PLUGIN_LOG_H
#define CFW_PLUGIN_LOG_H
#include <stdint.h>
#include "plugin.h"

#define CFW_LOG_BYTES 2048u /* what is used of the file: the lines, then empty ones */
#define CFW_LOG_LINE  144u  /* room for one, with its end */

/* OSOS's date and time, as Clock_GetDateTime gives it: the iPod's local time. */
struct cfw_date {
    uint16_t year;
    uint8_t month, day; /* from 1 */
    uint16_t day_of_year;
    int8_t offset;
    uint8_t summer, hour, minute, second, flags;
};
_Static_assert(sizeof(struct cfw_date) == 12, "OSOS's date");

/* --- the text (host tests) --- */

/* "2026-12-25 21:32  " into `out`; the length. */
uint32_t cfw_log_date(char *out, const struct cfw_date *date);
/* "Clicker failed as it started (v1.2.3)", and what a refused plugin gets:
 * "Clicker was not loaded, reason 10 (v1.2.3)". At most CFW_LOG_LINE - 20. */
void cfw_log_failure(char *out, const char *title, const struct cfw_failure *failure,
                     const char *version);
void cfw_log_refusal(char *out, const char *title, uint32_t status, const char *version);
/* How much of a file's `size` bytes are lines: without the empty ones at the end. */
uint32_t cfw_log_length(const char *file, uint32_t size);
/* Whether a line says `text` after its date. */
int cfw_log_has(const char *file, uint32_t used, const char *text);
/* A line after the others; the oldest go when there is no room. The new length. */
uint32_t cfw_log_add(char *file, uint32_t size, uint32_t used, const char *line);

/* --- the file --- */

/* Once the plugins are loaded: what is to be written, `owed` being a failed
 * start's (kind 0: none), and cfw_core's refusals. */
void cfw_log_start(const struct cfw_failure *owed);
/* Before the disk is not OSOS's any more (disk mode, a restart): what is
 * still to be written, if it can be, and no one in the middle of it; then
 * nothing touches the file until cfw_log_release. */
void cfw_log_settle(void);
void cfw_log_release(void);
/* cfw_core_api.log_read. */
int cfw_log_read(char *out, uint32_t room);
/* plugins.c: the failed start is in the file. */
void cfw_trace_logged(void);

extern const char cfw_base_version[]; /* plugin_names.c */
#endif
