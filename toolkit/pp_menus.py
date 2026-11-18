# SPDX-License-Identifier: GPL-3.0-or-later
"""The 1.3 (iPod Video) back end of the menus: the same .ui files as the
Classic's (toolkit/menus.py parses them), turned into the tables of
src/pp/screens.c instead of MSE resources.

- Every <menu> is a flat list page (the 5.5G has no split view, so no right
  panel and no Settings preview), every <text> a text page. A list page is
  made from the stock list screen of its depth (three levels), as OSOS
  goes back to a screen by its stock ID.
- A toggle or an action is a row with a settings key of ours, a row that
  opens a menu or a text a copy of the stock row that opens Settings > Main
  Menu or Legal (src/pp/pp.h).
- Texts are 'Str ' IDs of ours, answered by the lookup from a table in RAM
  that the Bluetooth code can rewrite (cfw_ui_set_text), as it rewrites the
  Classic's Str resources.

<stem>_ui.h has the Classic's names (toggles' _Item and _Value, phrases,
dynamic titles, struct cfw_ui_action per action and per menu row, the
values arrays), so src/bt builds against either; <stem>_ui13.c has the
tables (the page engine's, in CFW_EXTRA) and <stem>_ui13_row.c the
Settings row (the payload's). IDs: 'Str ' from 0x7c00, settings keys from
0x7d00, list pages' Views from 0x7e00 (three each), text pages' from 0x7f00
(four each); Apple uses none of 0x7c00..0x7fff."""

from dataclasses import dataclass, field

from .menus import read_l10n
from .ui_file import parse

STR_FIRST, KEY_FIRST, LIST_VIEWS, TEXT_VIEWS = 0x7C00, 0x7D00, 0x7E00, 0x7F00
LIST_LEVELS = 3  # Settings > Main Menu, > Date & Time, > Contacts (src/pp/screens.c)
# How the engine knows the iPod's language (src/pp/screens.c locale): the
# Language setting's value, the key of its row, by <ui>.l10n locale (1.3's
# language records at 0x2a9a74; tests/test_video.py
# checks them against the image).
LOCALE_KEYS = {
    "cs_CZ": 0x6076, "da_DK": 0x6064, "de_DE": 0x6066, "el_GR": 0x6077,
    "es_ES": 0x6067, "fi_FI": 0x6068, "fr_FR": 0x606B, "hu_HU": 0x6078,
    "it_IT": 0x606C, "ja_JP": 0x606D, "ko_KR": 0x606E, "nl_NL": 0x6070,
    "no_NO": 0x6071, "pl_PL": 0x6079, "pt_PT": 0x6072, "ru_RU": 0x607A,
    "sv_SE": 0x6073, "tr_TR": 0x607B, "zh_CN": 0x6074, "zh_TW": 0x6075,
}
LANGUAGE_RECORDS = 0x2A9A74
KINDS = {"toggle": "CFW_ROW_TOGGLE", "action": "CFW_ROW_ACTION", "menu": "CFW_ROW_MENU",
         "text": "CFW_ROW_TEXT"}


# Apple's words the pages share with 1.3's own resources: the 'Str ' IDs of
# their English text, which every language block translates (checked in all
# 21 blocks, 2026-11-14). On the Classic menus.py finds such texts in the bank
# itself; 1.3 builds also run without the firmware, so the IDs are fixed here
# (tests/test_video.py checks them against the image when it is there).
STOCK_TEXTS = {"On": 24622, "Off": 24623, "Search": 24459, "Settings": -32,
               "Headphones": 24716}


@dataclass
class _Page:
    node: object
    kind: str
    views: int
    opener: int = 0  # the label of the row that opens it
    title: int = 0
    text: int = 0
    first: int = 0
    level: int = 0   # 0 a text page, a list page's depth 1..3 (src/pp/screens.c templates)
    rows: list = field(default_factory=list)
    open_action: str = ""  # sent when it opens, instead of the node's open


def _c(text):
    """A C string literal (UTF-8, escaped)."""
    out = []
    for byte in text.encode("utf-8"):
        char = chr(byte)
        out.append(char if 0x20 <= byte < 0x7F and char not in '"\\?' else f"\\{byte:03o}")
    return '"' + "".join(out) + '"'


class _Generator:
    def __init__(self, document):
        self.document = document
        self.l10n = {}  # <ui>.l10n: locale -> {English: translation}
        self.texts = []  # (id, text, alias)
        self.ids = {}    # header #defines
        self.pages, self.rows = [], []  # rows: dicts
        self.next_str, self.next_key = STR_FIRST, KEY_FIRST
        self.list_views, self.text_views = LIST_VIEWS, TEXT_VIEWS
        self.actions = {}  # action / row binding name -> (page index, row index, label)
        self.labels = {}   # values id -> [label Str per value]

    def string(self, text, alias=0):
        sid = self.next_str
        if sid > 0x7CFF:
            raise SystemExit("pp_menus: more than 256 'Str 's")
        self.next_str += 1
        self.texts.append((sid, text, alias))
        return sid

    def key(self):
        key = self.next_key
        if key > 0x7DFF:
            raise SystemExit("pp_menus: more than 256 settings keys")
        self.next_key += 1
        return key

    def page(self, node, level=0):
        if node.kind == "menu":
            if not 1 <= level <= LIST_LEVELS:
                raise SystemExit(f"pp_menus: {node.name} is {level} menus deep; 1.3 pages go "
                                 f"{LIST_LEVELS} deep (a stock list screen per level)")
            page = _Page(node, "CFW_PAGE_LIST", self.list_views, level=level)
            self.list_views += 3
        else:
            page = _Page(node, "CFW_PAGE_TEXT", self.text_views)
            self.text_views += 4
        if self.list_views > 0x7EFF or self.text_views > 0x7FFF:
            raise SystemExit("pp_menus: too many pages")
        page.title = self.string(node.title)
        if node.kind == "menu" and node.dynamic_title:
            self.ids[node.name + "_Title"] = page.title
        if node.kind == "text":
            page.text = self.string(node.text.strip())
            self.ids[node.name + "_Text"] = page.text
        self.pages.append(page)
        return page

    def run(self):
        d = self.document
        for name, text in d.phrases:
            self.ids[name] = self.string(text)
        for key, values in d.values.items():
            self.labels[key] = [self.string(label) for _, label in values]
        root = self.page(d.root, level=1)
        root.opener = root.title  # the Settings row's label is the page's title
        queue = [root]
        while queue:
            page = queue.pop(0)
            if page.kind != "CFW_PAGE_LIST":
                continue
            page.first = len(self.rows)
            # A menu's hold and hold-opens page: its rows stay actions, as on
            # the Classic; a hold of Select sends the hold, and the engine
            # opens the page when bt.c asks (screens.c cfw_ui_open_hold).
            for node in page.node.items:
                row = dict(node=node, kind=KINDS[node.kind], page=self.pages.index(page),
                           key=0, value=0, hidden=0)
                if node.kind in ("menu", "text"):
                    child = self.page(node, level=page.level + 1 if node.kind == "menu" else 0)
                    row["label"] = child.opener = self.string(node.title)
                    row["value"] = self.pages.index(child)
                    row["hidden"] = int(node.hidden)
                    queue.append(child)
                    if node.kind == "menu":
                        self.actions[node.name + "_Row"] = (self.pages.index(page),
                                                            len(self.rows), row["label"])
                elif node.kind == "toggle":
                    row["label"] = self.string(node.title)
                    row["value"] = self.string("")
                    row["key"] = self.key()
                    row["action"] = node.name + "_Toggle"
                    self.ids[node.name + "_Item"] = row["label"]
                    self.ids[node.name + "_Value"] = row["value"]
                else:  # an action: its label shows its current status's label
                    labels = self.labels[node.values]
                    row["label"] = self.string(node.title, alias=labels[0])
                    self.actions[node.name] = (self.pages.index(page), len(self.rows),
                                               row["label"])
                    row["key"] = self.key()
                    row["action"] = node.name
                self.rows.append(row)
            page.rows = self.rows[page.first:]
        if root.node.panel and root.node.panel[2]:
            self.ids[root.node.panel[2] + "_Value"] = 0  # no right panel on the 5.5G
        if len(self.rows) > 255:
            raise SystemExit("pp_menus: more than 255 rows")
        return self

    def locales(self):
        """[(locale, [(Str ID, translation)])] from <ui>.l10n for our texts
        (Apple's own words, which it has no line for, stay English)."""
        out = []
        for locale, table in sorted(self.l10n.items()):
            if locale not in LOCALE_KEYS:
                raise SystemExit(f"pp_menus: no 1.3 language block for [{locale}]")
            entries = [(sid, table[text]) for sid, text, alias in self.texts
                       if not alias and text in table]
            if entries:
                out.append((locale, entries))
        return out

    def header(self):
        d = self.document
        lines = ["#pragma once", '#include "ui.h"', ""]
        lines += [f"#define {key} {value:#x}u" for key, value in self.ids.items()]
        lines += [f"extern const struct cfw_ui_action {name.lower()};" for name in self.actions]
        lines += [f"extern const int32_t {key}[{len(v)}];" for key, v in d.values.items()]
        return "\n".join(lines + [""])

    def settings_row(self, stem):
        """The payload's part: the Settings row that opens the root page, a
        copy of Main Menu's (whose action pushes the list screen ours are
        made from), after About, and its label, which the payload answers
        itself so the row has one when CFW_EXTRA has not started."""
        root = self.pages[0]
        return "\n".join([
            f"/* Generated by toolkit/pp_menus.py from {stem}.ui: do not edit. */",
            '#include "pp.h"', '#include "sites.h"', "",
            f"PATCH_SETTINGS_ITEM(0, {root.title:#x}, OSOS_SETTINGS_KEY_MAIN_MENU,",
            "                    CFW_ROW_LABEL(OSOS_SETTINGS_LABEL_ABOUT));", "",
            f"const struct cfw_row cfw_ui_root_row = {{.label = {root.title:#x}, "
            f".label_text = {_c(root.node.title)}}};", ""])

    def source(self, stem):
        """The page engine's part (CFW_EXTRA): the tables, the texts and the
        Classic's bindings."""
        d = self.document
        root = self.pages[0]
        lines = [f"/* Generated by toolkit/pp_menus.py from {stem}.ui: do not edit. */",
                 '#include "pp.h"', f'#include "{stem}_ui.h"', ""]
        lines.append("static const struct cfw_ui_page pages[] = {")
        for page in self.pages:
            node = page.node
            open_ = _c(node.open) if node.open else "0"
            if page.open_action:
                open_ = _c(page.open_action)
            if page is root and d.open:
                open_ = _c(d.open)
            back = _c(node.on_back) if node.on_back else "0"
            refresh = _c(node.refresh) if getattr(node, "refresh", "") else "0"
            per_row = int(bool(getattr(node, "refresh_per_row", False)))
            hold, hold_page = "0", 0
            if getattr(node, "hold", "") and getattr(node, "hold_opens", ""):
                hold = _c(node.hold)
                hold_page = next(i for i, p in enumerate(self.pages)
                                 if p.node.name == node.hold_opens)
            lines.append(f"    {{{page.opener:#x}, {page.views:#x}, {page.title:#x}, {page.text:#x}, "
                         f"{page.kind}, {page.first}, {len(page.rows)}, {page.level}, {per_row}, "
                         f"{open_}, {back}, {refresh}, {hold}, {hold_page}}}, /* {node.name} */")
        lines += ["};", "", "static const struct cfw_ui_row rows[] = {"]
        for row in self.rows:
            lines.append(f"    {{{row['label']:#x}, {row['value']:#x}, {row['key']:#x}, {row['kind']}, "
                         f"{row['page']}, {int(getattr(row['node'], 'back', False))}}}, "
                         f"/* {row['node'].name} */")
        lines += ["};", "", "static const char *const actions[] = {"]
        lines += [f"    {_c(row['action']) if row.get('action') else '0'}," for row in self.rows]
        lines += ["};", "", "static struct cfw_ui_text texts[] = {"]
        lines += [f"    {{{sid:#x}, {alias:#x}, 0, {STOCK_TEXTS.get(text, 0) & 0xFFFF:#x}, "
                  f"{_c(text)}}}," for sid, text, alias in self.texts]
        lines += ["};", "", f"static uint8_t hidden[] = {{{', '.join(str(r['hidden']) for r in self.rows)}}};",
                  f"static unsigned char *menus[{len(self.pages)}];", ""]
        locales = self.locales()
        for i, (locale, entries) in enumerate(locales):
            lines.append(f"static const struct cfw_ui_translation l10n_{i}[] = {{ /* {locale} */")
            lines += [f"    {{{sid:#x}, {_c(text)}}}," for sid, text in entries]
            lines += ["};"]
        lines.append("static const struct cfw_ui_locale locales[] = {")
        lines += [f"    {{{LOCALE_KEYS[locale]:#010x}, l10n_{i}, {len(entries)}}},"
                  for i, (locale, entries) in enumerate(locales)]
        if not locales:
            lines.append("    {0, 0, 0},")
        lines += ["};", "", "const struct cfw_ui cfw_ui = {",
                  f"    {len(self.pages)}, {len(self.rows)}, {len(self.texts)}, {len(locales)},",
                  "    pages, rows, actions, texts, hidden, menus, locales,", "};", ""]
        for key, values in d.values.items():
            lines.append(f"const int32_t {key}[{len(values)}] = "
                         f"{{{', '.join(str(n) for n, _ in values)}}};")
        for name, (page, row, label) in self.actions.items():
            labels = self.labels.get(next((n.values for n in d.actions if n.name == name), ""), [])
            if labels:
                lines.append(f"static const uint32_t {name.lower()}_labels[] = "
                             f"{{{', '.join(hex(i) for i in labels)}}};")
                lines.append(f"const struct cfw_ui_action {name.lower()} = {{{page}, {row}, "
                             f"{label:#x}, {len(labels)}, {name.lower()}_labels}};")
            else:
                lines.append(f"const struct cfw_ui_action {name.lower()} = {{{page}, {row}, "
                             f"{label:#x}, 0, 0}};")
        return "\n".join(lines + [""])


def generate(path, out, substitutions, debug=False, ble=False):
    """Write <stem>_ui.h, <stem>_ui13_row.c (the payload's Settings row) and
    <stem>_ui13.c (the pages, for the engine) for the .ui file `path` into
    `out`; returns the two C files."""
    document = parse(path, substitutions, debug=debug, ble=ble, video=True)
    generator = _Generator(document).run()
    l10n = path.with_suffix(".l10n")
    generator.l10n = read_l10n(l10n) if l10n.exists() else {}
    out.mkdir(parents=True, exist_ok=True)
    (out / (path.stem + "_ui.h")).write_text(generator.header())
    row, pages = out / (path.stem + "_ui13_row.c"), out / (path.stem + "_ui13.c")
    row.write_text(generator.settings_row(path.stem))
    pages.write_text(generator.source(path.stem))
    return row, pages
