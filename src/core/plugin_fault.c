/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A plugin that fails, for testing the loader and what it reports: build.py
 * --plugin-fault puts it in a feature's place. Never in a release. */
#include "plugin.h"

#if defined(CFW_FAULT_INIT) || defined(CFW_FAULT_READY)
static void crash(void)
{
    __asm__ volatile(".inst.n 0xde00"); /* no instruction, in Thumb */
    for (;;)
        ;
}
#endif

int cfw_plugin_init(const struct cfw_core_api *api)
{
    (void)api;
#if defined(CFW_FAULT_INIT)
    crash();
#endif
#if defined(CFW_FAULT_REFUSE)
    return 1;
#else
    return 0;
#endif
}

#if defined(CFW_FAULT_READY)
void cfw_plugin_ready(const struct cfw_core_api *api)
{
    (void)api;
    crash();
}
#endif
