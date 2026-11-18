/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The parts of the 1.3 osos.h that are not inline: the Classic's resources
 * as the page engine's texts and messages to the UI task. In CFW_EXTRA, with
 * the engine. */

#include "irq.h"
#include "osos.h"
#include "pp.h"

void *cfw_osos_resource(uint32_t type, uint32_t id, uint32_t *size)
{
    static uint32_t source[5];
    if (type == OSOS_TYPE_SORC) {
        source[0] = 1;              /* blocks */
        source[1] = sizeof source;  /* size */
        source[2] = OSOS_TYPE_SORC;
        source[3] = 0x80;           /* a 'Str ' */
        source[4] = id;
        if (size)
            *size = sizeof source;
        return source;
    }
    if (type == OSOS_TYPE_STR) {
        const char *text = cfw_ui_text((uint16_t)id);
        if (text && size) {
            uint32_t n = 0;
            while (text[n])
                n++;
            *size = n + 1;
        }
        return (void *)text;
    }
    return 0;
}

const char *cfw_osos_string(uint32_t id)
{
    const char *text = cfw_ui_text((uint16_t)id);
    /* Apple's through the global lookup: the same string table as
     * osos_string, but 0 on a task that has none (the worker's) instead of a
     * lookup from a null provider. */
    return text ? text
                : OSOS_CALL(OSOS_RESOURCE_GLOBAL, const char *(*)(uint32_t, uint32_t))(
                      CFW_TYPE_STR, id);
}

unsigned cfw_osos_ipod_name(uint16_t *out, unsigned max)
{
    static uint16_t name[1 + 255]; /* the count, then the name: UI task only */
    char *provider = *(char *volatile *)OSOS_APP_POINTER;
    void *library = provider ? *(void **)(provider + OSOS_PROVIDER_LIBRARY) : 0;
    if (!cfw_database_ready || !library ||
        OSOS_CALL(OSOS_PLAYLIST_NAME, int (*)(void *, int, uint16_t *))(library, 0, name))
        return 0;
    unsigned units = name[0] < max ? name[0] : max;
    for (unsigned i = 0; i < units; i++)
        out[i] = name[1 + i];
    return units;
}

/* --- messages to the UI task -------------------------------------------- */

enum { HANDLERS = 8, EVENTS = 8, WORDS = 7 };

/* What 0x13d6d4 follows from a target to its task: target + 0xc → link,
 * link + 0xc → the task's context, context + 0x1c → its port. */
struct link {
    uint32_t unused[3];
    void *context;
};
struct target {
    const void *const *vtable;
    uint32_t unused[2];
    struct link *link;
};
struct event {
    const void *const *vtable;
    uint32_t message[WORDS];
    volatile uint8_t busy;
};

static struct {
    uint32_t type;
    osos_message_handler handler;
    void *arg;
} handlers[HANDLERS];
static struct event events[EVENTS];
static struct link link;
static struct target target;
struct cfw_message_trace cfw_message_trace;

/* On the target's task (0x13d368): the message's handler. */
static int deliver(struct target *to, struct event *event)
{
    (void)to;
    cfw_message_trace.delivered++;
    for (unsigned int i = 0; i < HANDLERS; i++)
        if (handlers[i].handler && handlers[i].type == event->message[0])
            return handlers[i].handler(event->message, handlers[i].arg), 1;
    return 1;
}

static void release(struct event *event)
{
    event->busy = 0;
}

static const void *const target_vtable[0x34 / 4] = {[0x30 / 4] = (const void *)deliver};
static const void *const event_vtable[2] = {[1] = (const void *)release};

static void *context(void)
{
    return OSOS_CALL(OSOS_TASK_CONTEXT, void *(*)(void))();
}

void *osos_task_port(void)
{
    void *now = context();
    if (!now || !*(void **)((char *)now + 0x1c))
        return 0;
    link.context = now;
    target.vtable = target_vtable;
    target.link = &link;
    return &target;
}

void osos_message_add_handler(uint32_t type, osos_message_handler handler, void *arg)
{
    unsigned int free = HANDLERS;
    for (unsigned int i = 0; i < HANDLERS; i++) {
        if (handlers[i].handler && handlers[i].type == type)
            free = i;
        else if (!handlers[i].handler && free == HANDLERS)
            free = i;
    }
    if (free < HANDLERS) {
        handlers[free].type = type;
        handlers[free].arg = arg;
        handlers[free].handler = handler;
    }
}

/* Queue a copy of the 7-word `message` for `to`'s task; 1 when queued. Any
 * task: the sender is the target's own port. */
int osos_message_post(void *sender, void *to, const uint32_t *message)
{
    (void)sender;
    struct target *where = to;
    if (!where || !where->link || !where->link->context) {
        cfw_message_trace.refused++;
        return 0;
    }
    void *port = *(void **)((char *)where->link->context + 0x1c);
    struct event *event = 0;
    uint32_t flags = cfw_irq_save(); /* the BT and render tasks both post */
    for (unsigned int i = 0; i < EVENTS && !event; i++)
        if (!events[i].busy) {
            events[i].busy = 1;
            event = &events[i];
        }
    cfw_irq_restore(flags);
    if (!event) {
        cfw_message_trace.refused++;
        return 0;
    }
    event->vtable = event_vtable;
    for (unsigned int i = 0; i < WORDS; i++)
        event->message[i] = message[i];
    /* On failure 0x13d6d4 releases the event itself. */
    int posted = OSOS_CALL(OSOS_EVENT_POST, int (*)(void *, void *, int, void *, int))(
                     event, where, 1, port, 0) != 0;
    if (posted)
        cfw_message_trace.posted++;
    else
        cfw_message_trace.refused++;
    return posted;
}
