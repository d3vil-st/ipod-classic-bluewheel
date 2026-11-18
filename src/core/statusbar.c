/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The Bluetooth icon in the status bar. toolkit/statusbar.py
 * adds a slot next to Play to the status-bar templates, bound to
 * (Power model, CFW_STATUSBAR_PROPERTY) on the white bars and
 * CFW_STATUSBAR_DARK_PROPERTY on the near-black one; this getter answers
 * them the way the stock one answers the Hold padlock: a bitmap, or 0 for an
 * empty slot. The
 * icon comes from bt_menu.c in CFW_EXTRA through CFW_STATUSBAR_ADDR (extra.h). */
#include "extra.h"
#if defined(CFW_LOAD_EXTRA)
#include "extra_abi.h"
#endif
#include "osos.h"
#include "patch.h"
#include "sites.h"
#include "statusbar_ui.h"

#define BMAP_TYPE 0x424d6170u /* 'BMap' */

/* Glossy sprites for the white bars, flat ones for the near-black bar. */
static const uint32_t icon_bitmaps[2][CFW_STATUSBAR_ICONS] = {
    {
        [CFW_STATUSBAR_ON] = CFW_STATUSBAR_ON_BMAP,
        [CFW_STATUSBAR_CONNECTED] = CFW_STATUSBAR_CONNECTED_BMAP,
        [CFW_STATUSBAR_MISSING] = CFW_STATUSBAR_MISSING_BMAP,
    },
    {
        [CFW_STATUSBAR_ON] = CFW_STATUSBAR_DARK_ON_BMAP,
        [CFW_STATUSBAR_CONNECTED] = CFW_STATUSBAR_DARK_CONNECTED_BMAP,
        [CFW_STATUSBAR_MISSING] = CFW_STATUSBAR_DARK_MISSING_BMAP,
    },
};

/* `provider` is the Power controller's +0x48 sub-object, what the UI
 * resource service calls and what the Hold handler notifies. */
PATCH_ARM int cfw_power_property(void *provider, uint32_t type, uint32_t property,
                                 uintptr_t *out)
{
    if (property != CFW_STATUSBAR_PROPERTY && property != CFW_STATUSBAR_DARK_PROPERTY)
        return ((int (*)(void *, uint32_t, uint32_t, uintptr_t *))OSOS_POWER_PROPERTY_THUNK)(
            provider, type, property, out);
#if defined(CFW_LOAD_EXTRA)
    /* The UI task, early: hand it to the Bluetooth worker once CFW_EXTRA is
     * up (bt_menu.c "CFW_BT_Link"), so its state reaches the menu and this
     * icon from boot, not from the first Bluetooth action. */
    static int ui_linked;
    if (!ui_linked) {
        volatile struct cfw_extra_abi *abi =
            (volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
        if (abi->magic == CFW_EXTRA_ABI_MAGIC && abi->bt_action)
            ui_linked = abi->bt_action("CFW_BT_Link", 0);
    }
#endif
    volatile uintptr_t *slot = (volatile uintptr_t *)CFW_STATUSBAR_ADDR;
    slot[1] = (uintptr_t)provider;
    slot[2] = (uintptr_t)provider ^ CFW_STATUSBAR_PROVIDER_KEY;
    uintptr_t word = slot[0];
    uint32_t icon = word & ~CFW_STATUSBAR_MAGIC_MASK;
    const uint32_t *bitmaps = icon_bitmaps[property == CFW_STATUSBAR_DARK_PROPERTY];
    if (type != BMAP_TYPE || (word & CFW_STATUSBAR_MAGIC_MASK) != CFW_STATUSBAR_MAGIC ||
        icon >= CFW_STATUSBAR_ICONS || !bitmaps[icon])
        return 0;
    void *bitmap = ((void *(*)(void *, uint32_t, uint32_t))OSOS_UI_RESOURCE_LOOKUP)(
        osos_ui_resources(), BMAP_TYPE, bitmaps[icon]);
    if (!bitmap)
        return 0;
    *out = (uintptr_t)bitmap;
    return 1;
}

/* At resource-bank init, before any bar is drawn: RAM keeps the page across a
 * warm restart, and a stale icon must not show before CFW_EXTRA runs. */
void cfw_statusbar_reset(void)
{
    volatile uintptr_t *slot = (volatile uintptr_t *)CFW_STATUSBAR_ADDR;
    slot[0] = slot[1] = slot[2] = 0;
}

PATCH_POINTER(OSOS_POWER_PROPERTY_SLOT, OSOS_POWER_PROPERTY_THUNK, cfw_power_property);
