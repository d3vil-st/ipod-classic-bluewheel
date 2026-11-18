/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings > CFW Info's page (info.c has its row): a text page of the
 * engine's (screens.c), with the Classic's cfw_info.txt (build, hash and
 * what became of CFW_EXTRA) and, last, what the page machinery saw (pp.h):
 * "D<deck asked before><after the loader point> H<page rows selected>
 * S<finds of ours> F<of them found> V<Views answered, bits> T<texts
 * answered>"; with Bluetooth, the messages to the UI task: "P<posted>
 * R<refused> D<delivered>" (osos13.c). With the engine in CFW_EXTRA, the
 * strings and the loader's status are the payload's (linked by its
 * symbols). */

#include "extra.h"
#include "pp.h"

extern const char cfw_build_revision[], cfw_build_hash[];
/* osos13.c's and screens.c's status bar, in a build with Bluetooth. */
extern struct cfw_message_trace cfw_message_trace __attribute__((weak));
extern struct cfw_statusbar_trace cfw_statusbar_trace __attribute__((weak));

static char *append(char *out, const char *text)
{
    while (*text)
        *out++ = *text++;
    return out;
}

static char *hex(char *out, uint32_t value, int digits)
{
    while (digits--)
        *out++ = "0123456789abcdef"[(value >> (4 * digits)) & 0xf];
    return out;
}

/* One text, whose label breaks lines at '\n' (0x2114a4). */
static const char *info_text(void)
{
    /* The labels (37), a revision of up to 24, the 16-digit hash, a loader
     * status of up to 19 ("Body -0000 00000000"), the trace (22), the
     * messages (25), the status bar (33), the end. */
    static char text[37 + 24 + 16 + 19 + 22 + 25 + 33 + 1];
    char *out = append(append(text, "Build: "), cfw_build_revision);
    out = append(append(out, "\nHash:  "), cfw_build_hash);
    out = append(append(out, "\nBoot:  "), cfw_loader_status());
    out = append(out, "\nPages: D");
    out = hex(out, cfw_boot_trace.deck_before, 1);
    out = hex(out, cfw_boot_trace.deck_after, 1);
    out = hex(append(out, " H"), cfw_page_trace.matches, 2);
    out = hex(append(out, " S"), cfw_boot_trace.shows, 2);
    out = hex(append(out, " F"), cfw_boot_trace.found, 2);
    out = hex(append(out, " V"), cfw_page_trace.views, 1);
    out = hex(append(out, " T"), cfw_page_trace.texts, 2);
    struct cfw_message_trace *volatile messages = &cfw_message_trace;
    if (messages) {
        out = hex(append(out, "\nMsgs:  P"), messages->posted, 4);
        out = hex(append(out, " R"), messages->refused, 4);
        out = hex(append(out, " D"), messages->delivered, 4);
    }
    struct cfw_statusbar_trace *volatile bar = &cfw_statusbar_trace;
    if (bar) {
        uint32_t word = *(volatile uint32_t *)CFW_STATUSBAR_ADDR;
        out = hex(append(out, "\nBar:   B"), bar->bars, 2);
        out = hex(append(out, " G"), bar->calls, 4);
        out = hex(append(out, " M"), bar->bitmaps, 4);
        out = append(out, " I");
        out = (word & CFW_STATUSBAR_MAGIC_MASK) == CFW_STATUSBAR_MAGIC ? hex(out, word, 2)
                                                                     : append(out, "--");
        out = append(out, " T");
        for (int shift = 24; shift >= 0; shift -= 8) {
            char c = (char)(bar->type >> shift);
            *out++ = c >= ' ' && c <= '~' ? c : '.';
        }
    }
    *out = 0;
    return text;
}

static const struct cfw_text_screen cfw_info_screen = {
    .opener = CFW_INFO_LABEL, .views = CFW_INFO_VIEWS, .text = CFW_INFO_TEXT,
    .title = "CFW Info", .body = info_text,
};

const struct cfw_text_screen *const cfw_text_screens[] = {&cfw_info_screen, 0};
