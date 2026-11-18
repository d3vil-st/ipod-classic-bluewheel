/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CFW_PP_H
#define CFW_PP_H

/* The iPod Video framework (firmware 1.3): Settings
 * rows whose label and value text come from the payload, through the
 * resource lookup hook (lookup.c) and the settings object's get / set hooks
 * (settings.c). The rows themselves are copies of a stock Menu item that the
 * build splices into the Settings menu. */

#include <stdint.h>
#include "patch.h"
#include "bindings.h"

#define OSOS_CALL(address, type) ((type)(address))

#define CFW_TYPE_STR  0x53747220u /* 'Str ' */
#define CFW_TYPE_MENU 0x4d656e75u /* 'Menu' */
#define CFW_TYPE_VIEW 0x56696577u /* 'View' */
#define CFW_TYPE_BMAP 0x424d6170u /* 'BMap' */
#define CFW_TYPE_CNTL 0x436e746cu /* 'Cntl' */

/* The Now Playing rating's star slots (rating.c): 'BMap' IDs of the five
 * picture elements the build adds under the album (build.py RATING_SLOTS),
 * beside the cover from CFW_RATING_COVER, without it from CFW_RATING_CENTRED.
 * Ours, past the generated 'Str ' IDs. */
#define CFW_RATING_COVER   0x7ed1u
#define CFW_RATING_CENTRED 0x7ed9u
#define CFW_RATING_SLOTS   5u
const void *cfw_rating_slot(void *context, uint32_t id);

/* The status-bar icons' BMap IDs: CFW_STATUSBAR_BMAP + the icon (extra.h
 * CFW_STATUSBAR_ON..), generated from src/ui by toolkit/pp_statusbar.py into
 * CFW_EXTRA, where the page engine serves them. */
#define CFW_STATUSBAR_BMAP 0x7b00u
const void *cfw_statusbar_bitmap(uint32_t id);

/* A Settings row: the build (toolkit/pp502x.py) copies the Settings item
 * `template_key`, gives it `key` and the label `label`, and puts it after the
 * item `after_key` (at the end if the menu has none). Either may name the
 * item by its label instead, CFW_ROW_LABEL(label), when a key is shared.
 * Key 0 keeps the template's key (and its settings handler), for a row
 * that only opens what the template opens. */
#define PATCH_SETTINGS_ITEM(key, label, template_key, after_key)                   \
    CFW_HOOK(6, key, template_key, after_key, label, "")
#define CFW_ROW_LABEL(label) (0x80000000u | (uint16_t)(label))

/* Our row keys are 0x60007exx and our 'Str ' IDs 0x7exx: Apple uses neither.
 * An ID must not equal a key's low 16 bits, because the list also asks the
 * lookup for ('Str ', key). */
#define CFW_INFO_KEY      0x60007ec0u
#define CFW_INFO_LABEL    0x7eb0
#define CFW_INFO_TEXT     0x7eb1
/* Our View IDs are 0x7e80 on (Apple's end at 0x7803), four per text screen. */
#define CFW_INFO_VIEWS    0x7e80

/* The settings object's get / set (stock: OSOS_SETTINGS_GET / _SET). */
typedef int (*cfw_settings_method)(void *self, uint32_t op, uint32_t key, void *arg);
#define OSOS_SETTINGS_OP_TEXT_ID 0x70724944u /* 'prID': the 'Str ' ID of the value text */
#define OSOS_SETTINGS_OP_TEXT    0x53747220u /* 'Str ': the value text itself */
#define OSOS_SETTINGS_NOTIFY_BOOL 0x426f6f6cu /* 'Bool': the notice after a change */

/* One row. `key` is the low 16 bits of its item key, as the settings object
 * passes it. A row of ours has `label` and `value` 'Str ' IDs, answered by
 * the lookup, and value_text / select. A stock row we take over keeps
 * Apple's label (label 0) and has `get` / `set` instead, which see every
 * get and set of its key. */
struct cfw_row {
    uint16_t key, label, value;
    const char *label_text;
    const char *(*value_text)(void);
    void (*select)(void);
    cfw_settings_method get, set;
};

/* Every row of this build, ended by a null (settings.c). */
extern const struct cfw_row *const cfw_rows[];

/* Pages of our own (screens.c). OSOS makes every screen at start-up from the
 * deck View, fetching each View through the lookup; the lookup adds ours,
 * made of copies of a stock screen's Views: a text page's of Settings >
 * Legal's, a list page's of Settings > Main Menu's ("List screens"). The row that opens a page is a copy of the
 * stock row that opens that screen, whose script action pushes it by its
 * View ID; the display service's find then gives our screen for the stock
 * one's ID, and so it does when OSOS goes back to it, which it does by ID.
 * Rows are told apart by their label (the activate hook). */
enum { CFW_PAGE_TEXT = 1, CFW_PAGE_LIST };

/* A text page written in C, as the Classic's src/ui/cfw_info.ui (a clone of
 * Legal): one text, 'Str ' `text`, which its label looks up before each
 * paint. Its Views are `views` .. `views` + 3. */
struct cfw_text_screen {
    uint16_t opener; /* its row's label */
    uint16_t views;
    uint16_t text;
    const char *title;
    const char *(*body)(void);
};
extern const struct cfw_text_screen *const cfw_text_screens[];

/* Pages generated from a .ui file (toolkit/pp_menus.py), as the Classic's
 * menus are: the same bluetooth.ui, here flat pages without the right panel.
 * A list page's rows are Menu items the lookup makes (4 + 40 bytes each):
 * a toggle or an action is a copy of the Settings menu's Sound Check row
 * with our key (the settings object asks our get / set for it), a row that
 * opens a list page a copy of the Main Menu row, one that opens a text page
 * a copy of Legal's (both keep their key). A list page's Views are `views`
 * .. `views` + 2, the last also its list's Menu. */
enum { CFW_ROW_TOGGLE = 1, CFW_ROW_ACTION, CFW_ROW_MENU, CFW_ROW_TEXT };
struct cfw_ui_row {
    uint16_t label;   /* its label's 'Str ' */
    uint16_t value;   /* a toggle's value 'Str ', a MENU / TEXT row's page */
    uint16_t key;     /* a toggle's or action's settings key, low half */
    uint8_t kind;
    uint8_t page;     /* the page it is on */
    uint8_t back;     /* an action that then goes back (bluetooth.ui back="true") */
};
struct cfw_ui_page {
    uint16_t opener;  /* the label of the row that opens it */
    uint16_t views;
    uint16_t title;   /* 'Str ' */
    uint16_t text;    /* a text page's 'Str ' */
    uint8_t kind, first, count; /* its rows: first .. first + count - 1 */
    uint8_t level; /* 0 a text page; a list page's depth, 1..3 (screens.c) */
    uint8_t per_row; /* the cursor resting on row n sends refresh + n (from 1) */
    const char *open, *back; /* actions sent when it opens / is left */
    const char *refresh; /* sent when the cursor rests on a row, or 0 */
    const char *hold;    /* sent on a hold of Select (bluetooth.ui hold), or 0 */
    uint8_t hold_page;   /* the page the hold may open (hold-opens) */
};
/* A 'Str ' of the pages: its text, or another 'Str ' it shows (a row's label
 * shows the label of its current status, cfw_ui_status). `size` > 0: `text`
 * is a buffer of ours that big (cfw_ui_set_text). `stock` > 0: Apple's 'Str '
 * with this English text (its low half; screens.c sign-extends it for the
 * lookup), which shows in the iPod's language instead. */
struct cfw_ui_text {
    uint16_t id, alias, size, stock;
    const char *text;
};
/* A translation of a text of ours, and a language's (<ui>.l10n): `key` is
 * the FNV-1a hash of Apple's Date & Time title in that language, how the
 * engine knows it is the iPod's (screens.c locale). */
struct cfw_ui_translation {
    uint16_t id;
    const char *text;
};
struct cfw_ui_locale {
    uint32_t key;
    const struct cfw_ui_translation *texts;
    uint32_t count;
};
struct cfw_ui {
    uint16_t page_count, row_count, text_count, locale_count;
    const struct cfw_ui_page *pages;
    const struct cfw_ui_row *rows;
    const char *const *actions; /* per row: what selecting it sends, or 0 */
    struct cfw_ui_text *texts;
    uint8_t *hidden;            /* per row */
    unsigned char **menus;      /* per page: its Menu, made at first use */
    const struct cfw_ui_locale *locales;
};
extern const struct cfw_ui cfw_ui; /* generated; screens.c has an empty one */

/* The page engine (screens.c), as the payload's hooks call it: what the
 * lookup answers for (provider, type, id) or 0; the ID find should search
 * for instead of `id`; the row the owner selected (its label, and its list's
 * Menu ID); Select held on the page on top (its hold); Select pressed (the
 * hold mode it should have, key_down); the
 * settings object's get / set for a key, or -1 when the key is not ours.
 * It is CFW_EXTRA's (CFW_SCREENS: pages do not fit the payload's area),
 * which publishes it in its ABI (src/bt/extra_abi.h) when it starts; the
 * payload's hooks call it from then on (CFW_SCREENS_EXTRA). */
struct cfw_ui_engine {
    void *(*resource)(void *provider, uint32_t type, uint32_t id);
    int (*find)(int id);
    void (*selected)(uint16_t label, uint16_t list);
    int (*get)(void *self, uint32_t op, uint32_t key, void *out);
    int (*set)(void *self, uint32_t op, uint32_t key, void *value);
    void (*rested)(uint16_t list, int row);
    void (*held)(void);
    void (*key_down)(void);
};
#if defined(CFW_SCREENS)
extern const struct cfw_ui_engine cfw_ui_engine; /* screens.c, for extra.c */
#endif
#if defined(CFW_SCREENS_EXTRA)
/* Set by the loader once this boot's CFW_EXTRA has started and published
 * it (loader.c); 0 before. Not the ABI page itself: after a warm reset that
 * still holds the last boot's, whose heap is gone, and the lookup runs from
 * early in the boot. The payload's own data is loaded afresh each boot. */
extern const struct cfw_ui_engine *cfw_extra_ui;
#define cfw_engine() (cfw_extra_ui)
/* The boot got to the loader (loader.c), for CFW Info's deck trace. */
extern uint8_t cfw_loader_ran;
/* CFW_EXTRA's bt_radio_on, once started (loader.c), for the sleep wrapper. */
extern int (*volatile cfw_extra_radio_on)(void);
#endif

/* The generated pages at run time (screens.c), for the Bluetooth code as the
 * Classic's resources are: a new text for a 'Str ' (copied), a row redrawn,
 * and the actions the pages send, which the Bluetooth code defines. */
void cfw_ui_set_text(uint16_t id, const char *text);
/* The page the last hold may open (cfw_ui_page hold_page) opens now, over
 * the page the hold was on: the Classic's controller event (osos.h). */
void cfw_ui_open_hold(void);
const char *cfw_ui_text(uint16_t id);
char *cfw_ui_text_room(uint16_t id, unsigned int size);
void cfw_ui_redraw(uint16_t label);
void cfw_ui_event(const char *action, uint32_t argument);

/* The dock UART's interrupt handler while the driver has the port (uart.c),
 * else 0: Apple's (ser0.c). */
extern int (*volatile cfw_ser0_handler)(void);

/* CFW_EXTRA's state for CFW Info (loader.c; without it, "Not in this build"). */
const char *cfw_loader_status(void);

/* --debug: what the page engine saw, for Settings > CFW Info (info_page.c):
 * opener matches, texts of our pages answered and Views answered (bit 0 the
 * deck asked for, 1 the deck made, 2 a View of ours made). */
struct cfw_page_trace {
    uint32_t matches, texts;
    uint8_t views;
};
extern struct cfw_page_trace cfw_page_trace;
/* The status bar's Bluetooth slot (screens.c, for CFW Info): the bars made
 * with it (bits), the lookups of its properties, those answered with a
 * bitmap, and the last type asked for. */
struct cfw_statusbar_trace {
    uint16_t calls, bitmaps;
    uint8_t bars;
    uint32_t type;
};
extern struct cfw_statusbar_trace cfw_statusbar_trace;
/* ... and what the payload's hooks saw (ui_hooks.c): the deck asked for
 * before the boot got to the loader (CFW_EXTRA not read yet) and after,
 * finds the engine sent to a page of ours and, of them, found. */
struct cfw_boot_trace {
    uint8_t deck_before, deck_after, shows, found;
};
extern struct cfw_boot_trace cfw_boot_trace;
/* Messages to the UI task (osos13.c, for CFW Info): queued, refused (no
 * free event, no port, or 0x13d6d4 said no) and handled there. */
struct cfw_message_trace {
    uint16_t posted, refused, delivered;
};
extern struct cfw_message_trace cfw_message_trace;

/* Apple's string for a stock 'Str ' ID, in the current language. */
static inline const char *osos_string(uint32_t id)
{
    void *table = OSOS_CALL(OSOS_STRING_TABLE, void *(*)(void))();
    return OSOS_CALL(OSOS_STRING_LOOKUP, const char *(*)(void *, uint32_t))(table, id);
}

#endif
