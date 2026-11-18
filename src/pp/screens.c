/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pages of our own on 1.3 (pp.h): text pages and list pages.
 *
 * OSOS makes every screen at start-up from the deck View, one container
 * element per screen whose ID is the screen's View ID, and fetches each View
 * through the resource lookup. So the
 * lookup answers the deck with a copy that has one more container per page
 * of ours, and our View IDs with copies of a stock screen's tree:
 *
 * - a text page, Legal's cut to one text: the screen, its body, a scroller
 *   with one paragraph, and the paragraph, whose label looks our 'Str ' up
 *   before each paint;
 * - a list page, Settings > Main Menu's: the screen, its body, and its list,
 *   whose ID is the Menu it shows, which the lookup answers with our rows.
 *
 * OSOS then makes and lays out our screens as it does the stock ones. A
 * page's row is a copy of the stock row that opens the stock screen, so the
 * script pushes the stock screen by its ID (Legal 24530, focusing its top
 * 24532; Main Menu 24601), and OSOS goes back to a screen by its ID too.
 * So each level of our pages has its own stock screen (`templates`): a
 * text page Legal's, a list page Main Menu's, Date & Time's or Contacts'
 * by its depth. Selecting a page's row binds its level to it, selecting a
 * row in a list not ours (the user is back on stock screens) frees all;
 * the display service's find gives the bound page's screen for its level's
 * stock ID, in both directions. */

#include "extra.h"
#include "pp.h"
#include "sites.h"
#include "ui.h"

void *cfw_lookup_stock(void *provider, uint32_t type, uint32_t id); /* lookup.S */

/* A View: u32 element count, then the elements, each a u32 size and that many
 * bytes. In an element: + 0x08 the tag, + 0x0c its ID (a container's: the
 * View it shows), + 0x14 and + 0x64 more View links, + 0x54 the 'Str ' a
 * text looks up only when made. */
enum { TAG = 0x08, ID = 0x0c, LINK = 0x14, TEXT_ONCE = 0x54, FOCUS = 0x64 };
enum { SCREEN, BODY, SCROLL, PARAGRAPH, VIEWS }; /* a text page's Views */
enum { LIST = 2 };                               /* a list page's: SCREEN, BODY, LIST */
enum { ITEM = 40, ITEM_LABEL = 0x18, ITEM_KEY = 0x1c, ITEM_LABEL_AGAIN = 0x20 };
enum { SCREENS = 2 };
#if defined(CFW_UI_PAGES)
enum { VIEW_SLOTS = 32 }; /* Views of ours made: four per text page, three per list page */
enum { LEVELS = 4 };      /* text, then three levels of lists */
#else
enum { VIEW_SLOTS = 4 * SCREENS };
enum { LEVELS = 1 };
#endif

/* The stock screen each level of our pages is made from (pp.h, "level"):
 * its screen, body and (a list's) list or (a text's) scroller, its title
 * 'Str ', and the Settings row that opens it (by key; Legal's by label). */
static const struct template {
    int16_t screen, body, list;
    uint16_t title;
    uint32_t key;
} templates[LEVELS] = {
    {OSOS_VIEW_LEGAL, OSOS_VIEW_LEGAL_BODY, OSOS_VIEW_LEGAL_SCROLL, OSOS_STR_LEGAL_TITLE, 0},
#if defined(CFW_UI_PAGES)
    {OSOS_VIEW_MAIN_MENU, OSOS_VIEW_MAIN_MENU_BODY, OSOS_VIEW_MAIN_MENU_LIST,
     OSOS_STR_MAIN_MENU_TITLE, OSOS_SETTINGS_KEY_MAIN_MENU},
    {OSOS_VIEW_DATE_TIME, OSOS_VIEW_DATE_TIME_BODY, OSOS_VIEW_DATE_TIME_LIST,
     OSOS_STR_DATE_TIME_TITLE, OSOS_SETTINGS_KEY_DATE_TIME},
    {OSOS_VIEW_CONTACTS, OSOS_VIEW_CONTACTS_BODY, OSOS_VIEW_CONTACTS_LIST,
     OSOS_STR_CONTACTS_TITLE, OSOS_SETTINGS_KEY_CONTACTS},
#endif
};

/* The generated pages; without them (CFW Info alone) an empty table, so the
 * compiler leaves their code out. */
#if defined(CFW_UI_PAGES)
#define UI cfw_ui
#else
static const struct cfw_ui UI;
#endif

struct cfw_page_trace cfw_page_trace;

/* The text pages written in C (info_page.c: CFW Info), if the build has
 * any: a weak reference, null without them. Not a weak definition with an
 * empty list: the compiler folded that one's initializer into some of its
 * readers, which then never saw CFW Info. */
extern const struct cfw_text_screen *const cfw_text_screens[] __attribute__((weak));

static const struct cfw_text_screen *const *text_screens(void)
{
    static const struct cfw_text_screen *const none[] = {0};
    const struct cfw_text_screen *const *volatile list = cfw_text_screens;
    return list ? list : none;
}

/* The page each level stands for: a text page written in C or a generated
 * page, or neither. */
static struct {
    const struct cfw_text_screen *screen;
    const struct cfw_ui_page *page;
} bound[LEVELS];
static struct { int16_t id; unsigned char *view; } made[VIEW_SLOTS];
static unsigned char *deck;
/* Set while a rest is handled or the engine reloads a list (cfw_ui_show):
 * a cursor move then is not the owner's, and the handler would re-enter. */
static uint8_t quiet;
static unsigned int page_row(const struct cfw_ui_page *page, int row);
#if defined(CFW_UI_PAGES)
static void *page_list(const struct cfw_ui_page *page);
#endif
#if defined(CFW_UI_PAGES)
static void *settings; /* the settings object, as our get / set saw it */
#endif

static uint32_t word(const unsigned char *at)
{
    return *(const uint32_t *)at;
}

static int16_t half(const unsigned char *at)
{
    return *(const int16_t *)at;
}

static unsigned int screen_count(void)
{
    unsigned int n = 0;
    while (n < SCREENS && text_screens()[n])
        n++;
    return n;
}

static const unsigned char *stock(void *provider, int16_t id)
{
    return cfw_lookup_stock(provider, CFW_TYPE_VIEW, (uint32_t)(int32_t)id);
}

static unsigned int view_size(const unsigned char *view)
{
    unsigned int at = 4;
    for (uint32_t n = word(view); n; n--)
        at += 4 + word(view + at);
    return at;
}

/* The first element of `view` with ID `id`, or 0. */
static const unsigned char *element(const unsigned char *view, int16_t id)
{
    unsigned int at = 4;
    for (uint32_t n = word(view); n; n--, at += 4 + word(view + at))
        if (half(view + at + ID) == id)
            return view + at;
    return 0;
}

static unsigned char *copy(unsigned char *out, const unsigned char *from, unsigned int size)
{
    for (unsigned int i = 0; i < size; i++)
        out[i] = from[i];
    return out + size;
}

static unsigned char *allocate(unsigned int size)
{
    return OSOS_CALL(OSOS_ALLOC, unsigned char *(*)(uint32_t))(size);
}

/* A copy of View `id`, or 0. */
static unsigned char *copy_view(void *provider, int16_t id)
{
    const unsigned char *view = stock(provider, id);
    if (!view)
        return 0;
    unsigned int size = view_size(view);
    unsigned char *out = allocate(size);
    if (out)
        copy(out, view, size);
    return out;
}

/* Point every View link `from` in `view`'s elements at `to`. */
static unsigned char *relink(unsigned char *view, int16_t from, int16_t to)
{
    static const unsigned char fields[] = {ID, LINK, FOCUS};
    unsigned int at = 4;
    for (uint32_t n = view ? word(view) : 0; n; n--, at += 4 + word(view + at))
        for (unsigned int f = 0; f < sizeof fields; f++)
            if (fields[f] + 2u <= 4 + word(view + at) && half(view + at + fields[f]) == from)
                *(int16_t *)(view + at + fields[f]) = to;
    return view;
}

/* View `views` + `which` of a text page whose text is 'Str ' `text`. */
static unsigned char *text_view(void *provider, uint16_t views, uint16_t text, unsigned int which)
{
    unsigned char *view = 0;
    const unsigned char *from;
    switch (which) {
    case SCREEN:
        return relink(copy_view(provider, OSOS_VIEW_LEGAL), OSOS_VIEW_LEGAL_BODY, views + BODY);
    case BODY:
        return relink(copy_view(provider, OSOS_VIEW_LEGAL_BODY), OSOS_VIEW_LEGAL_SCROLL,
                      views + SCROLL);
    case SCROLL:
        /* One container, a copy of the scroller's first (the Apple logo's):
         * its top edge is the scroller's, where a paragraph's is the bottom
         * of the element before it. */
        from = stock(provider, OSOS_VIEW_LEGAL_SCROLL);
        from = from ? element(from, OSOS_VIEW_LEGAL_TOP) : 0;
        if (from && (view = allocate(4 + 4 + word(from)))) {
            *(uint32_t *)view = 1;
            copy(view + 4, from, 4 + word(from));
            *(int16_t *)(view + 4 + ID) = views + PARAGRAPH;
        }
        return view;
    default: /* the paragraph: its text looks our 'Str ' up before each paint */
        if ((view = copy_view(provider, OSOS_VIEW_LEGAL_TEXT))) {
            unsigned int at = 4;
            for (uint32_t n = word(view); n; n--, at += 4 + word(view + at))
                if (word(view + at + TAG) == CFW_TYPE_STR) {
                    *(int16_t *)(view + at + ID) = text;
                    *(int16_t *)(view + at + TEXT_ONCE) = 0;
                }
        }
        return view;
    }
}

/* View `views` + `which` of a list page made from `from`; its list (and
 * Menu) is views + LIST. */
static unsigned char *list_view(void *provider, const struct template *from, uint16_t views,
                                unsigned int which)
{
    switch (which) {
    case SCREEN:
        return relink(copy_view(provider, from->screen), from->body, views + BODY);
    case BODY:
        return relink(copy_view(provider, from->body), from->list, views + LIST);
    default: /* the list's own View: the stock list's row template */
        return copy_view(provider, from->list);
    }
}

/* The deck with one container per page of ours: a copy of Legal's (the
 * stock screens' containers differ only in their ID). */
static unsigned char *make_deck(void *provider)
{
    const unsigned char *view = stock(provider, OSOS_VIEW_DECK);
    const unsigned char *legal = view ? element(view, OSOS_VIEW_LEGAL) : 0;
    if (!legal)
        return 0;
    unsigned int size = view_size(view), one = 4 + word(legal);
    unsigned int n = screen_count() + UI.page_count;
    unsigned char *out = allocate(size + n * one);
    if (!out)
        return 0;
    unsigned char *end = copy(out, view, size);
    for (unsigned int i = 0; i < n; i++) {
        unsigned int screen = i < screen_count();
        const struct cfw_ui_page *page = screen ? 0 : &UI.pages[i - screen_count()];
        end = copy(end, legal, one);
        *(int16_t *)(end - one + ID) = screen ? text_screens()[i]->views : page->views;
    }
    *(uint32_t *)out += n;
    return out;
}

/* A View of ours, made at first use. */
static unsigned char *our_view(int16_t id, void *provider)
{
    unsigned int slot = 0;
    while (slot < VIEW_SLOTS && made[slot].view && made[slot].id != id)
        slot++;
    if (slot < VIEW_SLOTS && made[slot].view)
        return made[slot].view;
    unsigned char *view = 0;
    for (unsigned int i = 0; i < screen_count(); i++) {
        const struct cfw_text_screen *screen = text_screens()[i];
        unsigned int which = (uint16_t)(id - screen->views);
        if (which < VIEWS)
            view = text_view(provider, screen->views, screen->text, which);
    }
    for (unsigned int i = 0; i < UI.page_count; i++) {
        const struct cfw_ui_page *page = &UI.pages[i];
        unsigned int which = (uint16_t)(id - page->views);
        if (page->kind == CFW_PAGE_TEXT && which < VIEWS)
            view = text_view(provider, page->views, page->text, which);
        else if (page->kind == CFW_PAGE_LIST && which <= LIST && page->level < LEVELS)
            view = list_view(provider, &templates[page->level], page->views, which);
    }
    if (view && slot < VIEW_SLOTS) {
        made[slot].id = id;
        made[slot].view = view;
        cfw_page_trace.views |= 4;
    }
    return view;
}

void *cfw_screen_view(int16_t id, void *provider)
{
    if (id == OSOS_VIEW_DECK) {
        cfw_page_trace.views |= 1;
        if (!deck && (deck = make_deck(provider)))
            cfw_page_trace.views |= 2;
        return deck;
    }
    return our_view(id, provider);
}

#if defined(CFW_FEATURE_BT)
/* --- the status bars' Bluetooth slot ------------------------------------------ */

/* The status bars get one more element:
 * a copy of their padlock's, with the property statusbar() answers as its
 * ID, left of the battery. A text that ran up to the battery ends sooner. */
static const struct bar {
    int16_t view, lock;
    uint16_t property;
} bars[] = {
    {OSOS_VIEW_STATUSBAR, OSOS_STATUSBAR_LOCK, CFW_STATUSBAR_PROPERTY},
    {OSOS_VIEW_STATUSBAR_TITLE, OSOS_STATUSBAR_LOCK, CFW_STATUSBAR_PROPERTY},
    {OSOS_VIEW_STATUSBAR_CLOCK, OSOS_STATUSBAR_LOCK, CFW_STATUSBAR_PROPERTY},
    {OSOS_VIEW_STATUSBAR_CLOCK_2, OSOS_STATUSBAR_LOCK, CFW_STATUSBAR_PROPERTY},
    {OSOS_VIEW_NOW_PLAYING, OSOS_STATUSBAR_LOCK_DARK, CFW_STATUSBAR_DARK_PROPERTY},
    {OSOS_VIEW_NOW_PLAYING_BAR, OSOS_STATUSBAR_LOCK_DARK, CFW_STATUSBAR_DARK_PROPERTY},
    {OSOS_VIEW_NOW_PLAYING_BAR_2, OSOS_STATUSBAR_LOCK_DARK, CFW_STATUSBAR_DARK_PROPERTY},
};
enum { BARS = sizeof bars / sizeof bars[0] };
static unsigned char *bar_views[BARS];

/* An element's edges, each {reference, mode, value}: mode EDGE_PARENT is the
 * parent's edge + value, EDGE_WIDTH / EDGE_HEIGHT the size from the other
 * edge, EDGE_REF_LEFT the left edge of element `reference` (0: the one
 * before). */
enum { TOP = 0x1c, LEFT = 0x28, BOTTOM = 0x34, RIGHT = 0x40, EDGE = 12 };
#define EDGE_PARENT   0x80000002u
#define EDGE_WIDTH    0x80000004u
#define EDGE_HEIGHT   0x80000008u
#define EDGE_REF_LEFT 0x200u
/* The slot: the sprites' 10 x 16 at the play state's top, 2 pixels left of
 * the battery (27 wide, 6 from the right). */
enum { ICON_TOP = 4, ICON_WIDTH = 10, ICON_HEIGHT = 16, ICON_RIGHT = -35, ICON_ROOM = 12 };

static void set_edge(unsigned char *element, unsigned int edge, uint32_t mode, int32_t value)
{
    uint32_t *at = (uint32_t *)(element + edge);
    at[0] = 0;
    at[1] = mode;
    at[2] = (uint32_t)value;
}

static int battery(int32_t id)
{
    return id == OSOS_STATUSBAR_BATTERY || id == OSOS_STATUSBAR_BATTERY_2;
}

static unsigned char *bar_view(const struct bar *bar, void *provider)
{
    const unsigned char *view = stock(provider, bar->view);
    const unsigned char *lock = view ? element(view, bar->lock) : 0;
    if (!lock)
        return 0;
    unsigned int size = view_size(view), one = 4 + word(lock);
    unsigned char *out = allocate(size + one);
    if (!out)
        return 0;
    copy(out, view, size);
    unsigned int at = 4;
    int16_t previous = 0;
    for (uint32_t n = word(out); n; n--, at += 4 + word(out + at)) {
        uint32_t *right = (uint32_t *)(out + at + RIGHT);
        if (4 + word(out + at) >= RIGHT + EDGE && right[1] == EDGE_REF_LEFT &&
            (battery((int32_t)right[0]) || (right[0] == 0 && battery(previous))))
            right[2] -= ICON_ROOM;
        previous = half(out + at + ID);
    }
    unsigned char *slot = copy(out + size, lock, one) - one;
    *(int16_t *)(slot + ID) = (int16_t)bar->property;
    set_edge(slot, TOP, EDGE_PARENT, ICON_TOP);
    set_edge(slot, LEFT, EDGE_WIDTH, ICON_WIDTH);
    set_edge(slot, BOTTOM, EDGE_HEIGHT, ICON_HEIGHT);
    set_edge(slot, RIGHT, EDGE_PARENT, ICON_RIGHT);
    *(uint32_t *)out += 1;
    return out;
}

/* The slot's picture, asked of its screen's data object through the lookup
 * (bindings.h OSOS_NOTIFY): the bitmap of the icon bt_menu.c wrote, or 0
 * for none. Each data object that asks is kept, and the last one is the
 * provider bt_menu.c notifies (CFW_STATUSBAR_ADDR); cfw_osos_notify passes a
 * notify of it on to all of them, one per screen with a bar. */
struct cfw_statusbar_trace cfw_statusbar_trace;
enum { BAR_OBJECTS = 8 };
static void *bar_objects[BAR_OBJECTS];
static unsigned int bar_objects_next;

static void *statusbar(void *object, uint32_t type)
{
    volatile uintptr_t *slot = (volatile uintptr_t *)CFW_STATUSBAR_ADDR;
    unsigned int i = 0;
    while (i < BAR_OBJECTS && bar_objects[i] != object)
        i++;
    if (i == BAR_OBJECTS)
        bar_objects[bar_objects_next++ % BAR_OBJECTS] = object;
    slot[1] = (uintptr_t)object;
    slot[2] = (uintptr_t)object ^ CFW_STATUSBAR_PROVIDER_KEY;
    uintptr_t word = slot[0];
    uint32_t icon = word & ~CFW_STATUSBAR_MAGIC_MASK;
    cfw_statusbar_trace.calls++;
    cfw_statusbar_trace.type = type;
    const void *bitmap = 0;
    if (type == CFW_TYPE_BMAP && (word & CFW_STATUSBAR_MAGIC_MASK) == CFW_STATUSBAR_MAGIC &&
        icon != CFW_STATUSBAR_NONE && icon < CFW_STATUSBAR_ICONS)
        bitmap = cfw_statusbar_bitmap(CFW_STATUSBAR_BMAP + icon);
    if (bitmap)
        cfw_statusbar_trace.bitmaps++;
    return (void *)bitmap;
}

void cfw_osos_notify(void *model, uint32_t type, uint32_t property)
{
    typedef void (*notify_fn)(void *, uint32_t, uint32_t);
    int bar = 0;
    for (unsigned int i = 0; i < BAR_OBJECTS; i++)
        bar |= bar_objects[i] && bar_objects[i] == model;
    for (unsigned int i = 0; bar && i < BAR_OBJECTS; i++)
        if (bar_objects[i])
            OSOS_CALL(OSOS_NOTIFY, notify_fn)(bar_objects[i], type, property);
    if (!bar)
        OSOS_CALL(OSOS_NOTIFY, notify_fn)(model, type, property);
}

/* Status bar `id` with the slot, made at first use; 0 for other Views. */
static void *statusbar_view(int16_t id, void *provider)
{
    for (unsigned int i = 0; i < BARS; i++)
        if (bars[i].view == id) {
            if (!bar_views[i])
                bar_views[i] = bar_view(&bars[i], provider);
            if (bar_views[i])
                cfw_statusbar_trace.bars |= (uint8_t)(1u << i);
            return bar_views[i];
        }
    return 0;
}
#endif

/* --- generated pages: texts, rows, Menus ------------------------------------ */

static struct cfw_ui_text *text_of(uint16_t id)
{
    for (unsigned int i = 0; i < UI.text_count; i++)
        if (UI.texts[i].id == id)
            return &UI.texts[i];
    return 0;
}

/* The UI's string table (bindings.h OSOS_UI_STRINGS), or 0 before it is
 * made: the same from every task. */
static void *strings(void)
{
    return *(void *volatile *)OSOS_UI_STRINGS;
}

/* Apple's 'Str ' `stock` in the iPod's language. A negative ID goes in
 * sign-extended, as OSOS's own callers pass it: the banks match the whole
 * word (0x1405ac), and store -32 as 0xffffffe0 (2026-11-14, Russian
 * "Settings" stayed English). */
static const char *stock_text(uint16_t stock)
{
    void *table = strings();
    return table ? cfw_lookup_stock(table, CFW_TYPE_STR, (uint32_t)(int32_t)(int16_t)stock) : 0;
}

/* The iPod's language among ours (<ui>.l10n), or 0 for English: the
 * Language setting (OSOS_LANGUAGE_KEY), which each locale is keyed by
 * (toolkit/pp_menus.py LOCALE_KEYS). */
static const struct cfw_ui_locale *locale(void)
{
    static uint32_t seen;
    static const struct cfw_ui_locale *found;
    if (!UI.locale_count)
        return 0;
    uint32_t key = (uint16_t)OSOS_CALL(OSOS_LANGUAGE_KEY, int (*)(void))();
    if (key == seen)
        return found;
    seen = key;
    found = 0;
    for (unsigned int i = 0; i < UI.locale_count && !found; i++)
        if (UI.locales[i].key == key)
            found = &UI.locales[i];
    return found;
}

static const char *ui_text(uint16_t id)
{
    struct cfw_ui_text *text = text_of(id);
    if (text && text->alias)
        text = text_of(text->alias);
    if (!text)
        return 0;
    if (text->stock && !text->size) {
        /* Apple's own word, in the iPod's language (as locale() reads it). */
        const char *stock = stock_text(text->stock);
        if (stock)
            return stock;
    }
    const struct cfw_ui_locale *language = text->size ? 0 : locale();
    for (uint32_t i = 0; language && i < language->count; i++)
        if (language->texts[i].id == text->id)
            return language->texts[i].text;
    return text->text;
}

const char *cfw_screen_text(uint16_t id)
{
    for (unsigned int level = 0; level < LEVELS; level++)
        if (id == templates[level].title) {
            if (bound[level].screen)
                return bound[level].screen->title;
            if (bound[level].page)
                return ui_text(bound[level].page->title);
        }
    for (const struct cfw_text_screen *const *screen = text_screens(); *screen; screen++)
        if (id == (*screen)->text) {
            cfw_page_trace.texts++;
            return (*screen)->body();
        }
    const char *text = ui_text(id);
    if (text)
        cfw_page_trace.texts++;
    return text;
}

#if defined(CFW_UI_PAGES)
/* The generated toggle or action with settings key `key` (its low half, as
 * the settings object passes it). */
static const struct cfw_ui_row *row_of(uint32_t key)
{
    for (unsigned int i = 0; i < UI.row_count; i++) {
        const struct cfw_ui_row *row = &UI.rows[i];
        if ((row->kind == CFW_ROW_TOGGLE || row->kind == CFW_ROW_ACTION) && key == row->key)
            return row;
    }
    return 0;
}
#endif

#if defined(CFW_UI_PAGES)
/* The settings key a generated row's Menu item has: a row that opens a page
 * has the key of the Settings row that opens the page's stock screen. */
static uint32_t row_key(const struct cfw_ui_row *row)
{
    if (row->kind == CFW_ROW_TOGGLE || row->kind == CFW_ROW_ACTION)
        return 0x60000000u | row->key;
    unsigned int level = row->value < UI.page_count ? UI.pages[row->value].level : 0;
    return level && level < LEVELS ? templates[level].key : OSOS_SETTINGS_KEY_LEGAL;
}

/* The stock Settings row with key `want`, or Legal's (0). */
static const unsigned char *stock_item(const unsigned char *settings_menu, uint32_t want)
{
    for (uint32_t i = 0; i < word(settings_menu); i++) {
        const unsigned char *item = settings_menu + 4 + ITEM * i;
        if (want ? word(item + ITEM_KEY) == want
                 : *(const uint16_t *)(item + ITEM_LABEL) == OSOS_SETTINGS_LABEL_LEGAL)
            return item;
    }
    return 0;
}

/* A row's Menu item lent to a hold (cfw_ui_open_hold) and its own bytes,
 * put back once the page it opens is there (reached). */
static unsigned char *lent_item;
static unsigned char lent_bytes[ITEM];

static void return_item(void)
{
    if (lent_item)
        copy(lent_item, lent_bytes, ITEM);
    lent_item = 0;
}

/* Page `index`'s Menu: a copy of a stock Settings row per row not hidden. */
static unsigned char *make_menu(unsigned int index)
{
    const struct cfw_ui_page *page = &UI.pages[index];
    const unsigned char *settings_menu = OSOS_CALL(OSOS_RESOURCE_GLOBAL,
        const unsigned char *(*)(uint32_t, uint32_t))(CFW_TYPE_MENU, OSOS_SETTINGS_MENU);
    unsigned char *menu = UI.menus[index];
    if (!settings_menu || (!menu && !(menu = allocate(4 + ITEM * page->count))))
        return 0;
    UI.menus[index] = menu;
    if (lent_item >= menu && lent_item < menu + 4 + ITEM * page->count)
        lent_item = 0; /* made again: nothing to put back */
    unsigned int count = 0;
    for (unsigned int r = page->first; r < page->first + page->count; r++) {
        const struct cfw_ui_row *row = &UI.rows[r];
        if (UI.hidden[r])
            continue;
        /* The stock row it copies: Sound Check's for a toggle or an action,
         * else the one that opens the page's stock screen, by key, or
         * Legal's by label (About shares its key). */
        uint32_t want = row->kind == CFW_ROW_TOGGLE || row->kind == CFW_ROW_ACTION
                            ? OSOS_SETTINGS_KEY_SOUND_CHECK : row_key(row);
        if (want == OSOS_SETTINGS_KEY_LEGAL)
            want = 0;
        const unsigned char *template = stock_item(settings_menu, want);
        if (!template)
            continue;
        unsigned char *item = copy(menu + 4 + ITEM * count++, template, ITEM) - ITEM;
        *(uint16_t *)(item + ITEM_LABEL) = row->label;
        *(uint16_t *)(item + ITEM_LABEL_AGAIN) = row->label;
        *(uint32_t *)(item + ITEM_KEY) = row_key(row);
    }
    *(uint32_t *)menu = count;
    return menu;
}
#endif

#if defined(CFW_UI_PAGES)
void *cfw_screen_menu(int16_t id)
{
    for (unsigned int i = 0; i < UI.page_count; i++)
        if (UI.pages[i].kind == CFW_PAGE_LIST && id == UI.pages[i].views + LIST)
            return UI.menus[i] ? UI.menus[i] : make_menu(i);
    return 0;
}
#endif

#if defined(CFW_UI_PAGES)
__attribute__((weak)) void cfw_ui_event(const char *action, uint32_t argument)
{
    (void)action;
    (void)argument;
}

const char *cfw_ui_text(uint16_t id)
{
    return ui_text(id);
}

/* A buffer of `size` bytes that 'Str ' `id` shows from now on, for a text
 * written in place (the Debug and Log pages, as the Classic writes its
 * resource slots); 0 without memory or such a 'Str '. */
char *cfw_ui_text_room(uint16_t id, unsigned int size)
{
    struct cfw_ui_text *entry = text_of(id);
    if (!entry)
        return 0;
    if (entry->size < size) {
        char *buffer = (char *)allocate(size);
        if (!buffer)
            return 0;
        buffer[0] = 0;
        if (entry->size)
            OSOS_CALL(OSOS_FREE, void (*)(void *))((void *)entry->text);
        entry->text = buffer;
        entry->size = (uint16_t)size;
    }
    entry->alias = 0;
    return (char *)entry->text;
}

void cfw_ui_set_text(uint16_t id, const char *text)
{
    struct cfw_ui_text *entry = text_of(id);
    if (!entry || !text)
        return;
    unsigned int size = 1;
    while (text[size - 1])
        size++;
    if (entry->size < size) {
        unsigned char *buffer = allocate((size + 15) & ~15u);
        if (!buffer)
            return;
        if (entry->size)
            OSOS_CALL(OSOS_FREE, void (*)(void *))((void *)entry->text);
        entry->text = (const char *)buffer;
        entry->size = (size + 15) & ~15u;
    }
    copy((unsigned char *)entry->text, (const unsigned char *)text, size);
    entry->alias = 0;
}

/* Tell the lists the row labelled `label` changed, as our set does after a
 * select (settings.c): the settings object's notify with the row's key. */
/* A row shows something new: the Settings model's notify (a toggle's value)
 * and its list painted again, where the rows look their texts up; the
 * notify alone left a changed label as it was until the cursor moved
 * (device, 2026-11-06). UI task. */
void cfw_ui_redraw(uint16_t label)
{
    for (unsigned int i = 0; i < UI.row_count; i++) {
        if (UI.rows[i].label != label)
            continue;
        if (settings) {
            void (*notify)(void *, uint32_t, uint32_t) =
                *(void (**)(void *, uint32_t, uint32_t))(*(char **)settings +
                                                         OSOS_SETTINGS_NOTIFY_SLOT);
            notify(settings, OSOS_SETTINGS_NOTIFY_BOOL, row_key(&UI.rows[i]) & 0xffff);
        }
        unsigned int index = UI.rows[i].page;
        void *list = index < UI.page_count && UI.menus[index] ? page_list(&UI.pages[index]) : 0;
        if (list)
            OSOS_CALL(OSOS_VIEW_INVALIDATE, void (*)(void *))(list);
    }
}


/* Rows shown / hidden (struct cfw_ui_action, ui.h, as the Classic's): the
 * page's Menu made again and its list told to load it. */
/* The list row of page row `r`, or of the next row shown after it, or the
 * last row shown; -1 with none. */
static int list_row(const struct cfw_ui_page *page, unsigned int r)
{
    int shown = 0;
    for (unsigned int i = 0; i < page->count; i++) {
        if (UI.hidden[page->first + i])
            continue;
        if (i >= r)
            return shown;
        shown++;
    }
    return shown - 1;
}

/* Page `page`'s list, if the deck has made it. */
static void *page_list(const struct cfw_ui_page *page)
{
    void *display = OSOS_CALL(OSOS_DISPLAY, void *(*)(void))();
    return display ? (*(void *(**)(void *, int))(*(char **)display + OSOS_DISPLAY_FIND))(
                         display, page->views + LIST)
                   : 0;
}

static int list_cursor(void *list)
{
    void *rows = *(void **)((char *)list + OSOS_MENU_LIST_ROWS);
    return rows ? (*(int (**)(void *))(*(char **)rows + OSOS_MENU_ROWS_CURSOR))(rows) : 0;
}

/* A row shown or hidden: the page's Menu again, and its list reloaded. The
 * reload leaves the cursor on the first row with no highlight, so it goes
 * back to the row it was on, or the nearest one shown, by the list's select
 * (as a wheel step; not passed on as a rest). */
void cfw_ui_show(const struct cfw_ui_action *action, int visible)
{
    if (!action || action->index >= UI.row_count || UI.hidden[action->index] == !visible)
        return;
    unsigned int index = action->table;
    const struct cfw_ui_page *page = index < UI.page_count ? &UI.pages[index] : 0;
    void *list = page && UI.menus[index] ? page_list(page) : 0;
    unsigned int cursor = list ? page_row(page, list_cursor(list)) : 0;
    UI.hidden[action->index] = !visible;
    if (!page || !UI.menus[index] || !make_menu(index) || !list)
        return;
    uint8_t was = quiet;
    quiet = 1;
    OSOS_CALL(OSOS_MENU_RELOAD, void (*)(void *))(list);
    int row = list_row(page, cursor);
    if (row >= 0)
        OSOS_CALL(OSOS_MENU_SELECT, void (*)(void *, int))(list, row);
    quiet = was;
}

/* A row's label shows the label of status `status`. */
void cfw_ui_status(const struct cfw_ui_action *action, unsigned int status)
{
    struct cfw_ui_text *text = action ? text_of((uint16_t)action->item) : 0;
    if (!text || status >= action->count)
        return;
    text->alias = (uint16_t)action->labels[status];
    cfw_ui_redraw((uint16_t)action->item);
}
#endif

/* --- opening a page and the settings rows ---------------------------------- */

#if defined(CFW_UI_PAGES)
/* The page on top, and the one whose row was just selected (its push comes
 * next): for the pages' `back` actions (bluetooth.ui on-back). */
static const struct cfw_ui_page *top, *pushing;

/* How deep a page is: a list page its level, a text page one more than the
 * list its row is on. */
static unsigned int depth(const struct cfw_ui_page *page)
{
    if (page->kind == CFW_PAGE_LIST)
        return page->level;
    unsigned int index = (unsigned int)(page - UI.pages);
    for (unsigned int r = 0; r < UI.row_count; r++)
        if (UI.rows[r].kind == CFW_ROW_TEXT && UI.rows[r].value == index)
            return UI.pages[UI.rows[r].page].level + 1;
    return 1;
}

/* Find gave our page `page`: its push, or OSOS going back to it (by its
 * stock screen's ID) from a page further down, which is left: its `back`. */
static void hold_mode(const struct cfw_ui_page *page);

static void reached(const struct cfw_ui_page *page)
{
    hold_mode(page);
    if (page == pushing)
        return_item();
    if (page == pushing) {
        top = page;
        pushing = 0;
    } else if (top && page != top && depth(page) < depth(top)) {
        if (top->back)
            cfw_ui_event(top->back, 0);
        top = page;
    }
}
#endif

/* The owner selected the row labelled `label` in the list showing Menu
 * `list`: in a list not ours, the levels are free again; a page's row binds
 * its level to it. */
/* A rest: the page's refresh action, or with refresh-per-row the action +
 * the row's place on its page (row `r`, from 0). Handled at once, with
 * further cursor moves not passed on meanwhile (`quiet`). */
static void rest(const struct cfw_ui_page *page, unsigned int r)
{
    char action[24];
    unsigned int n = 0;
    for (const char *c = page->refresh; *c && n < sizeof action - 2; c++)
        action[n++] = *c;
    if (page->per_row)
        action[n++] = (char)('1' + r);
    action[n] = 0;
    quiet = 1;
    cfw_ui_event(action, 0);
    quiet = 0;
}

/* Our list page that list `list` shows, or 0. */
static const struct cfw_ui_page *list_page(uint16_t list)
{
    for (unsigned int i = 0; i < UI.page_count; i++)
        if (UI.pages[i].kind == CFW_PAGE_LIST && list == (uint16_t)(UI.pages[i].views + LIST))
            return &UI.pages[i];
    return 0;
}

/* The page row at list row `row` (hidden rows are not in the list); the
 * page's count past its end. */
static unsigned int page_row(const struct cfw_ui_page *page, int row)
{
    int shown = -1;
    for (unsigned int r = 0; r < page->count; r++)
        if (!UI.hidden[page->first + r] && ++shown == (row < 0 ? 0 : row))
            return r;
    return page->count;
}

/* Page `index` opens from the row labelled `label`: its opener, or a menu
 * row that names it (a page each of a menu's rows opens, pp_menus.py). */
static int opens(unsigned int index, uint16_t label)
{
    if (UI.pages[index].opener == label)
        return 1;
    for (unsigned int r = 0; r < UI.row_count; r++)
        if (UI.rows[r].label == label && UI.rows[r].kind == CFW_ROW_MENU &&
            UI.rows[r].value == index)
            return 1;
    return 0;
}

static void selected(uint16_t label, uint16_t list)
{
    const struct cfw_ui_page *from = list_page(list);
    int ours = from != 0;
    /* A row of a per-row page says which it is before what it opens (a
     * device's page asks bt.c for the device under the cursor). */
    for (unsigned int r = 0; from && from->refresh && from->per_row && r < from->count && r < 9;
         r++)
        if (UI.rows[from->first + r].label == label)
            rest(from, r);
    for (unsigned int level = 0; !ours && level < LEVELS; level++)
        bound[level].screen = 0, bound[level].page = 0;
#if defined(CFW_UI_PAGES)
    if (!ours)
        top = pushing = 0;
#endif
    for (const struct cfw_text_screen *const *screen = text_screens(); *screen; screen++)
        if (label == (*screen)->opener) {
            bound[0].screen = *screen;
            bound[0].page = 0;
            cfw_page_trace.matches++;
        }
    for (unsigned int i = 0; i < UI.page_count; i++) {
        const struct cfw_ui_page *page = &UI.pages[i];
        if (page->level >= LEVELS || !opens(i, label))
            continue;
        bound[page->level].screen = 0;
        bound[page->level].page = page;
#if defined(CFW_UI_PAGES)
        pushing = page;
#endif
        cfw_page_trace.matches++;
        if (page->open)
            cfw_ui_event(page->open, 0);
    }
}

/* The ID find should search for: a level's stock screen (and Legal's top)
 * is the page bound to it. */
static int find(int id)
{
    for (unsigned int level = 0; level < LEVELS; level++) {
        uint16_t views = bound[level].screen ? bound[level].screen->views
                       : bound[level].page   ? bound[level].page->views : 0;
        if (views && id == templates[level].screen) {
#if defined(CFW_UI_PAGES)
            if (bound[level].page)
                reached(bound[level].page);
#endif
            return views + SCREEN;
        }
        if (views && level == 0 && id == OSOS_VIEW_LEGAL_TOP)
            return views + PARAGRAPH;
    }
    return id;
}

static void *resource(void *provider, uint32_t type, uint32_t id)
{
    if (type == CFW_TYPE_STR)
        return (void *)cfw_screen_text((uint16_t)id);
#if defined(CFW_UI_PAGES)
    if (type == CFW_TYPE_MENU)
        return cfw_screen_menu((int16_t)id);
#endif
#if defined(CFW_FEATURE_BT)
    if (id == CFW_STATUSBAR_PROPERTY || id == CFW_STATUSBAR_DARK_PROPERTY)
        return statusbar(provider, type);
    if (type == CFW_TYPE_VIEW) {
        void *bar = statusbar_view((int16_t)id, provider);
        if (bar)
            return bar;
    }
#endif
    if (type == CFW_TYPE_VIEW)
        return cfw_screen_view((int16_t)id, provider);
    return 0;
}

#if defined(CFW_UI_PAGES)
/* The generated toggles and actions: a toggle's value, and on select the
 * action the Classic's pages send. */
static int get(void *self, uint32_t op, uint32_t key, void *out)
{
    const struct cfw_ui_row *row = row_of(key);
    if (!row)
        return -1;
    settings = self;
    if (row->kind != CFW_ROW_TOGGLE) /* an action shows no value */
        return 0;
    if (op == OSOS_SETTINGS_OP_TEXT_ID) {
        /* The list wants a pointer to the ID; the object has room at +0x88. */
        uint16_t *slot = (uint16_t *)((char *)self + 0x88);
        *slot = row->value;
        *(void **)out = slot;
        return 1;
    }
    if (op == OSOS_SETTINGS_OP_TEXT) {
        *(const char **)out = ui_text(row->value);
        return 1;
    }
    return 0;
}

static int set(void *self, uint32_t op, uint32_t key, void *value)
{
    (void)op;
    (void)value;
    const struct cfw_ui_row *row = row_of(key);
    if (!row)
        return -1;
    settings = self;
    const char *action = UI.actions[row - UI.rows];
    if (action)
        cfw_ui_event(action, 0);
    cfw_ui_redraw(row->label);
    if (row->back) {
        /* back="true": then back to the page below, as a press of Menu
         * (queued to this task, as the UI handler's remote Menu 0x49). */
        void (*key)(uint32_t, int, int) = OSOS_CALL(OSOS_KEY_EVENT, void (*)(uint32_t, int, int));
        key(OSOS_KEY_MENU, 1, 0);
        key(OSOS_KEY_MENU, 0, 0);
    }
    return 1;
}
#else
static int get(void *self, uint32_t op, uint32_t key, void *out)
{
    (void)self, (void)op, (void)key, (void)out;
    return -1;
}

static int set(void *self, uint32_t op, uint32_t key, void *value)
{
    (void)self, (void)op, (void)key, (void)value;
    return -1;
}
#endif

/* The cursor rests on row `row` of list `list` (ui_hooks.c), on a page of
 * ours with a refresh action (hidden rows are not in the list). 1.3 says so
 * at every step of the wheel, the Classic once the cursor stops: a page's
 * plain refresh (a redraw) goes at most every REFRESH_GAP_US; the per-row
 * one, which says where the cursor is, always. */
enum { REFRESH_GAP_US = 500000 };

static void rested(uint16_t list, int row)
{
    static uint32_t refreshed;
    const struct cfw_ui_page *page = list_page(list);
    if (quiet || !page || !page->refresh)
        return;
    if (!page->per_row) {
        uint32_t now = *(volatile uint32_t *)OSOS_USEC_TIMER;
        if (now - refreshed >= REFRESH_GAP_US) {
            refreshed = now;
            rest(page, 0);
        }
        return;
    }
    unsigned int r = page_row(page, row);
    if (r < page->count && r < 9)
        rest(page, r);
}

#if defined(CFW_UI_PAGES)
/* The page a hold of Select was on (held), for cfw_ui_open_hold. */
static const struct cfw_ui_page *held_on;

/* The visible list of page `page`, or 0 (View flags & 0x1800 == 0x800,
 * as the list's own event method tests it). */
static void *shown_list(const struct cfw_ui_page *page)
{
    void *list = page_list(page);
    return list && (*(uint32_t *)((char *)list + OSOS_LIST_FLAGS) & 0x1800) == 0x800 ? list : 0;
}

/* Select's hold mode: a hold while page `page` (one with a hold) shows,
 * else what it was (OSOS_KEY_MODE_*). Set when such a page is reached, so
 * the press gets OSOS's hold delay, and checked at each push of Select. */
static void hold_mode(const struct cfw_ui_page *page)
{
    static int saved = -1;
    int want = page && page->hold;
    if (want && saved < 0) {
        saved = OSOS_CALL(OSOS_KEY_MODE_GET, int (*)(int))(OSOS_KEY_SELECT) & 0xff;
        OSOS_CALL(OSOS_KEY_MODE_SET, void (*)(int, int))(OSOS_KEY_SELECT, OSOS_KEY_MODE_HOLD);
    } else if (!want && saved >= 0) {
        OSOS_CALL(OSOS_KEY_MODE_SET, void (*)(int, int))(OSOS_KEY_SELECT, saved);
        saved = -1;
    }
}

static void key_down(void)
{
    hold_mode(top && shown_list(top) ? top : 0);
}

/* Select held on the page on top: as the Classic's hold, which says which
 * row the cursor is on (rest) and then sends the page's hold; bt.c opens
 * the hold's page for a device row (cfw_ui_open_hold), nothing on Search. */
static void held(void)
{
    const struct cfw_ui_page *page = top;
    void *list = page && page->hold ? shown_list(page) : 0;
    if (!list)
        return;
    unsigned int r = page_row(page, list_cursor(list));
    if (page->refresh && page->per_row && r < page->count && r < 9)
        rest(page, r);
    held_on = page;
    cfw_ui_event(page->hold, 0);
    held_on = 0;
}

/* Open the held page's hold page: OSOS pushes a screen only from a row whose
 * item opens one, so the cursor's item becomes the hold page's level's
 * opener (as make_menu makes a row that opens a page) and is activated;
 * the item is put back once the page is there (reached). */
void cfw_ui_open_hold(void)
{
    const struct cfw_ui_page *page = held_on;
    if (!page || page->hold_page >= UI.page_count)
        return;
    const struct cfw_ui_page *target = &UI.pages[page->hold_page];
    void *list = shown_list(page);
    unsigned char *menu = UI.menus[page - UI.pages];
    const unsigned char *settings_menu = OSOS_CALL(OSOS_RESOURCE_GLOBAL,
        const unsigned char *(*)(uint32_t, uint32_t))(CFW_TYPE_MENU, OSOS_SETTINGS_MENU);
    if (!list || !menu || !settings_menu || target->level < 1 || target->level >= LEVELS)
        return;
    int cursor = list_cursor(list);
    const unsigned char *opener = stock_item(settings_menu, templates[target->level].key);
    if (cursor < 0 || (uint32_t)cursor >= word(menu) || !opener)
        return;
    return_item();
    unsigned char *item = menu + 4 + ITEM * (unsigned int)cursor;
    copy(lent_bytes, item, ITEM);
    lent_item = item;
    copy(item, opener, ITEM);
    *(uint16_t *)(item + ITEM_LABEL) = *(const uint16_t *)(lent_bytes + ITEM_LABEL);
    *(uint16_t *)(item + ITEM_LABEL_AGAIN) = *(const uint16_t *)(lent_bytes + ITEM_LABEL_AGAIN);
    bound[target->level].screen = 0;
    bound[target->level].page = target;
    pushing = target;
    cfw_page_trace.matches++;
    OSOS_CALL(OSOS_MENU_ACTIVATE, int (*)(void *, int))(list, cursor);
}
#else
static void held(void)
{
}

static void key_down(void)
{
}

void cfw_ui_open_hold(void)
{
}
#endif

const struct cfw_ui_engine cfw_ui_engine = {resource, find, selected, get, set, rested, held,
                                             key_down};
