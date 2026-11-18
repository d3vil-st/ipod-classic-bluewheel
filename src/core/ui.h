/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Menu rows the payload changes while they are on the screen. UI task. */
#ifndef CFW_UI_H
#define CFW_UI_H
#include <stdint.h>

/* A row, as the generator describes it (toolkit/menus.py Binding, by
 * position). An action's label is one of several, by its status; a sub-menu's
 * row has none and is only shown or hidden. */
struct cfw_ui_action {
    uint32_t table;         /* the ITEM resource it is in */
    uint32_t index;         /* its place there */
    uint32_t item;          /* the item OSOS knows it by */
    uint32_t count;         /* how many labels, */
    const uint32_t *labels; /* the text sources (SORC) */
};

/* The label for `status`; nothing for a status it has none for. */
void cfw_ui_status(const struct cfw_ui_action *action, unsigned int status);
void cfw_ui_show(const struct cfw_ui_action *action, int visible);
#endif
