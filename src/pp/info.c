/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings > CFW Info (--debug), the 1.3 side of the Classic's page
 * (src/ui/cfw_info.ui, a clone of Legal after Legal), the payload's part: a
 * copy of the Legal row, its label, and the build's revision and hash,
 * which build.py stamps into the osos image. The page itself is a text page
 * of the engine's (info_page.c), in the payload or in CFW_EXTRA. */

#include "pp.h"
#include "sites.h"

#ifndef CFW_REVISION
#define CFW_REVISION "unversioned"
#endif
#ifndef CFW_BUILD_HASH
#define CFW_BUILD_HASH "unstamped"
#endif

/* Legal's key too: its handler draws the row as Legal's, ">" included. */
PATCH_SETTINGS_ITEM(0, CFW_INFO_LABEL, CFW_ROW_LABEL(OSOS_SETTINGS_LABEL_LEGAL),
                    CFW_ROW_LABEL(OSOS_SETTINGS_LABEL_LEGAL));

_Static_assert(sizeof(CFW_REVISION) <= 25, "CFW_REVISION too long for CFW Info");
const char cfw_build_revision[] = CFW_REVISION;
const char cfw_build_hash[] = CFW_BUILD_HASH;

__attribute__((weak)) const char *cfw_loader_status(void)
{
    return "Not in this build";
}

/* The row in Settings: only its label is ours. */
const struct cfw_row cfw_info_row = {
    .label = CFW_INFO_LABEL, .label_text = "CFW Info",
};
