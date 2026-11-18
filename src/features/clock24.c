/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The NowPlaying_Idle clock (the black-and-white screen with the big digits
 * and the battery) ignores Settings > Date & Time > 24 Hour Clock: it formats
 * the time with the LanguageProvider's format 0x12, and 24-hour only ever
 * replaces format 0x11 (bindings.h). Activate runs at boot and again on every
 * 24-hour toggle, always through its vtable slot, so wrapping that slot keeps
 * 0x12 in step: "%H:%M" with 24-hour on. With it off, Activate has just
 * reloaded the locale's own 0x12. The idle font has digits and ':' only, so
 * "%H:%M" draws as it is. */
#include <stdint.h>
#include "bindings.h"
#include "patch.h"
#include "sites.h"

#if defined(OSOS_LANGUAGE_ACTIVATE_SLOT)
PATCH_ARM int cfw_language_activate(void *provider, uint32_t a1, uint32_t a2, uint32_t a3)
{
    int result = ((int (*)(void *, uint32_t, uint32_t, uint32_t))OSOS_LANGUAGE_ACTIVATE)(
        provider, a1, a2, a3);
    uint8_t *language = provider;
    if (language[OSOS_LANGUAGE_24_HOUR]) {
        static const char format[] = "%H:%M";
        char *slot = (char *)language + OSOS_LANGUAGE_IDLE_TIME_FORMAT;
        for (unsigned i = 0; i < sizeof(format); i++)
            slot[i] = format[i];
    }
    return result;
}

PATCH_POINTER(OSOS_LANGUAGE_ACTIVATE_SLOT, OSOS_LANGUAGE_ACTIVATE, cfw_language_activate);
#endif
