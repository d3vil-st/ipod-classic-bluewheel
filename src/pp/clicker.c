/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings > Clicker cycles Off, Speaker, Headphones, On (both): the 1.3
 * side of src/features/clicker.c.
 *
 * OSOS 1.3 already has the four states, the bits they set and their names
 * (bindings.h OSOS_CLICKER_*), but selecting the row only steps On <-> Off.
 * Our set hands Apple's set a value that takes its direct branch instead,
 * so the state, the preference, the two gates and the row's redraw are all
 * Apple's. Apple's get names states 2 and 3 after the opposite bit, so the
 * value text comes from here, with Apple's (translated) strings. */

#include "pp.h"
#include "sites.h"

static const uint16_t names[4] = {
    OSOS_STR_CLICKER_ON,         /* 0: speaker and headphones */
    OSOS_STR_CLICKER_OFF,        /* 1 */
    OSOS_STR_CLICKER_HEADPHONES, /* 2: the headphones bit only */
    OSOS_STR_CLICKER_SPEAKER,    /* 3: the speaker bit only */
};
/* Off -> Speaker -> Headphones -> On -> Off. */
static const uint8_t next[4] = {1, 3, 0, 2};

static unsigned int state(void *self)
{
    return (unsigned int)*((int8_t *)self + OSOS_CLICKER_STATE) & 3;
}

static int clicker_get(void *self, uint32_t op, uint32_t key, void *out)
{
    uint16_t name = names[state(self)];
    if (op == OSOS_SETTINGS_OP_TEXT_ID) {
        uint16_t *id = (uint16_t *)((char *)self + 0x88);
        *id = name;
        *(void **)out = id;
        return 1;
    }
    if (op == OSOS_SETTINGS_OP_TEXT) {
        *(const char **)out = osos_string(name);
        return 1;
    }
    return OSOS_CALL(OSOS_SETTINGS_GET, cfw_settings_method)(self, op, key, out);
}

static int clicker_set(void *self, uint32_t op, uint32_t key, void *value)
{
    (void)value;
    int16_t direct = (int16_t)(next[state(self)] - OSOS_CLICKER_DIRECT);
    return OSOS_CALL(OSOS_SETTINGS_SET, cfw_settings_method)(self, op, key, &direct);
}

const struct cfw_row cfw_clicker_row = {
    .key = OSOS_SETTINGS_KEY_CLICKER & 0xffff, .get = clicker_get, .set = clicker_set,
};
