# SPDX-License-Identifier: GPL-3.0-or-later
"""Turn src/ui/*.ui menu files into Apple UI resources for the payload.

New menus are clones of stock ones (the Settings > Backlight sub-menu, the
Legal text page, stock Settings rows) with fresh resource IDs and our titles,
rows and events. Stock resources come straight from the user's osos.bin
resource bank. Every byte remembers where in osos.bin it came from, so a
heap-push build can keep only our own bytes in the payload and copy the rest
from the loaded firmware at install time (src/core/resources.c).

Supported .ui vocabulary (all we use):

  <ui>
    <values id>            labels a row can show, by state
      <value number label/>
    <menu id title [style] [open] [refresh] [hidden] [icon [icon-value]]>
                           (root or nested). style: "split" (default; list
                           and right panel, like Settings > Backlight) or
                           "list" (full-width list, like Extras > Notes).
                           icon: PNG for a split menu's right panel,
                           which then reads the menu's title, the icon as a
                           Settings tile and the live value of toggle
                           `icon-value`, instead of Backlight's own; nested
                           menus inherit all three. A "list" root's icon is
                           its Settings row's hover panel alone. An `icon-value` that
                           names no <toggle> is the panel's own text,
                           <icon-value>_Value, which the payload writes
      <toggle id title [style]/>
                           row with a blue On/Off-style value on the right;
                           style "check": a check mark there instead, as in
                           Settings > Main Menu (the image the payload gives
                           when the model reads <id>_Value as a 'BMap')
      <action id title values [opens] [back]/>
      <menu .../>  <text .../>
    <text id title file/>  (root or nested) Legal-style text page
    <settings-entry menu after|in [open] [hover] [skip-preview="true"]/>
                           `after`: the row to follow, a stock row or an
                           earlier .ui file's root; "A|B" takes the first
                           Settings has. Without skip-preview, resting on
                           the Settings row shows the root's right panel
                           (needs icon) and runs `hover` (default: the
                           root's refresh). `in` instead of `after` (a
                           plugin's): the row goes at the end of that menu
                           of another plugin, not into Settings (a debug
                           sidecar's page, under the debug plugin's menu)
    <splash id title>      (root, no <settings-entry>) a full screen the payload
                           shows itself (<id>_Screen / <id>_Layout): disk
                           mode's Connected layout (background, grey status
                           bar with `title`, the connected icon) holding our
                           lines and bar, on Backlight's screen class. Events:
                           the wheel <id>_Wheel, Select <id>_Select,
                           Play/Pause, Next, Previous <id>_PlayPause / _Next /
                           _Prev, Menu <id>_Menu (nothing else happens)
      <line id text [large="true"]/>  a text line, its Str <id>_Value
                           (Settings-model property: the payload rewrites the
                           Str and notifies); `text` lists every character
                           the payload writes there (the font seed)
      <bar id/>            a progress bar, from Settings model property
                           <id>_Value ('Cntl': {value, min, max})
    <toggle id title [icon [icon-value]]/>  (root) a Clicker-style row in
                           Settings itself: title, blue <id>_Value; choosing
                           it runs <id>_Toggle and stays on Settings (needs a
                           <settings-entry> naming it); `icon`: its right
                           panel (title, the icon, <id>_Value, or the panel's
                           own text <icon-value>_Value: a short value in the
                           row, the whole one beside it), else skip-preview

Any element can carry debug="true" (only with --debug), ble="true" (only
the ble profile), video="true" (only the iPod Video, toolkit/pp_menus.py)
or classic="true" (only the Classic).
"""

import re
import struct

from . import bitmap
# Its callers (toolkit/, build.py, the tests) take these from here.
from .resource import (FIRST_ID, SETTINGS, SORC, STRINGS, Bank, Blob, counted, event,  # noqa: F401
                       join_blocks, pack_block, patched, row_event, source, source_block,
                       split_blocks, u32)
from .ui_file import parse

# A plugin's block of IDs (src/core/plugin_ui.h): PLUGIN_IDS of them from
# plugin_first_id(its id); its debug sidecar's are the block's second half.
PLUGIN_IDS = 0x4000
ROOT_SLOTS = 8  # a block's first IDs: the plugin's Settings rows' items
SPLICE_INSERT, SPLICE_APPEND = 1, 2  # src/core/plugin_ui.h
RUNTIME_BASE = 0x08000000  # where the ONB loads the osos.bin byte at load_offset
ITEM_TABLE_BINDING = 0x3F1  # VCvs / VSlt block that names a list's ITEM table
BUILD_HASH = "@@BUILD-HASH-16@"  # bundle.py stamps the MSE hash over it

# Words of a list row (an ITEM block).
ROW_ITEM, ROW_STYLE, ROW_VISIBLE, ROW_LABEL = 0x30, 0x60, 0x64, 0x68
PLAIN_ROW = 2   # no ">" arrow in the split view
# A title and an image at the right (4 is the same, set in). No stock row has
# it: Settings > Main Menu's one row has style 1, "ask the model", and the
# Settings model answers 3 or 4 by row (a read of type 'LLay').
IMAGE_ROW = 3
BLUE_TEXT, IMAGE = 10, 12  # a source's styles for a row's right side
# The status bars with a title: template -> the text in it.
TITLED_BARS = {"StatusBarWhite_Template": "StatusBarWhite_Text",
               "NowPlaying_StatusBar_Template": "NowPlaying_StatusBar_Text_View"}


def plugin_first_id(plugin_id, sidecar=False):
    return FIRST_ID + PLUGIN_IDS * (plugin_id + 1) + (PLUGIN_IDS // 2 if sidecar else 0)


def _str(text):
    return text.encode("utf-8") + b"\0"


# --- the resources a build adds -------------------------------------------------


class Menus:
    """What the .ui files add to Apple's resources and change in them.

    `added` is all of it, (kind, ID) -> Blob, in the order the payload
    installs it. IDs are given out one after the other, so the order in which
    things are made is part of the output."""

    def __init__(self, bank, names, first_id=FIRST_ID, splice=False, roots=None, hosts=None):
        """names: stock resource name -> ID.

        splice: a plugin's menus (src/core/plugin_ui.h). Its IDs are from
        its own block at `first_id`, whose first ROOT_SLOTS are its Settings
        rows' items, in the order of its .ui files; and what a payload's menus
        change in the lists they share with the stock UI (the Settings menu's
        rows, its screen's events), a plugin's add as `splices`, which the
        core applies to the lists as they are when the plugin loads. `roots`:
        the other plugins' Settings rows by their .ui root names (an item, or
        the items of the plugins that share the name), for `after`. `hosts`:
        the other plugins' menus by name, each its (ITEM
        table, screen) as their own Menus has them in `tables`, for a
        <settings-entry in>."""
        self.bank, self.names = bank, names
        self.first_id, self.splice = first_id, splice
        self.roots, self.hosts = roots or {}, hosts or {}
        self.next_id = first_id + ROOT_SLOTS if splice else first_id
        self.added = {}
        self.named = {}    # resource names the payload registers at boot -> ID
        self.splices = []  # (op, kind, ID, anchors, Blob, count)
        self.tables = {}   # menu -> (ITEM table, screen)
        self.settings_rows = {}  # root -> its Settings row's item (an `after` anchor)
        # Made once and shared:
        self.stock_sources = {}  # English text -> the SORC on Apple's Str
        self.images = {}         # PNG path -> its SORC
        self.panels = {}         # (stock VLyt, sources) -> our VLyt
        # For <ui>.l10n: English text -> our Strs that say it.
        self.translatable = {}
        # Our copies of stock status-bar templates (a <splash>'s grey bar):
        # copy View ID -> the stock template's name. toolkit/statusbar.py
        # gives them the Bluetooth slot as it gives the stock ones.
        self.statusbar_copies = {}

    # What there is.

    def native(self, name):
        return self.names[name]

    def apple(self, kind, name):
        """A copy of a stock resource, by its name."""
        return self.bank.get(kind, self.names[name])

    def current(self, kind, rid):
        """A resource as the build has it so far: ours, or Apple's."""
        ours = self.added.get((kind, rid))
        return self.bank.get(kind, rid) if ours is None else ours

    # Making more.

    def allocate(self, name=None):
        """The next ID, registered under `name` if it has one."""
        rid = self.next_id
        if name and self.named.setdefault(name, rid) != rid:
            raise ValueError(f"two resources are called {name}")
        self.next_id = rid + 1
        return rid

    def replace(self, kind, rid, data):
        self.added[kind, rid] = Blob(data)

    def add(self, kind, rid, data):
        if (kind, rid) in self.added:
            raise ValueError(f"{kind} {rid:#x} is there already")
        self.replace(kind, rid, data)

    def bind(self, domain, value, style=1):
        """A new SORC (resource.py source); its ID."""
        rid = self.allocate()
        self.add("SORC", rid, source(domain, value, style))
        return rid

    def live_text(self, text, string_id):
        """A SORC on a Str of its own, which the payload rewrites: `text` is
        what it says until then, never translated."""
        self.add("Str ", string_id, _str(text))
        return self.bind(STRINGS, string_id)

    def label(self, text):
        """A SORC that shows `text`, in the iPod's language: on Apple's own
        Str when the English bank has the text, as every language bank then
        does, else on one of ours, which <ui>.l10n translates."""
        shared = self.stock_sources.get(text)
        if shared is None and text in self.bank.strings():
            shared = self.stock_sources[text] = self.bind(STRINGS, self.bank.strings()[text])
        if shared is not None:
            return shared
        return self.live_text(text, self.translated_id(text))

    def translated_id(self, text, name=None):
        string_id = self.allocate(name)
        self.translatable.setdefault(text, []).append(string_id)
        return string_id

    def phrase(self, name, text):
        """The Str the payload asks for by ID (`name` in the header)."""
        if text in self.bank.strings():
            return self.bank.strings()[text]
        string_id = self.translated_id(text, name)
        self.add("Str ", string_id, _str(text))
        return string_id

    def image(self, path):
        """The SORC of a PNG as a Settings tile (an IMAG and a BMap)."""
        if path not in self.images:
            rid = self.allocate()
            self.add("IMAG", rid, u32(rid))  # stock IMAGs hold their own ID
            self.add("BMap", rid, bitmap.tile(path))
            self.images[path] = self.bind(STRINGS, rid)
        return self.images[path]

    # Copies of stock screens' parts.

    def panel_bindings(self, stock, sources):
        """A copy of a Backlight-panel binding table (VLyt, plus its TEVT) with
        the title, image and value sources replaced, in that order. Each
        Settings preview has its own table for the one shared panel template,
        so the screen still changes in place."""
        key = (stock, tuple(sources))
        if key in self.panels:
            return self.panels[key]
        table = self.bank.get("VLyt", stock)
        unused = list(sources)
        at = 4
        for _ in range(table.word(0)):  # blocks, but not padded: not split_blocks'
            after = at + 8 + table.word(at)
            for word in range(at + 8, after - 4, 4):
                if table.word(word) == SORC:
                    if not unused:
                        raise ValueError(f"VLyt {stock:#x}: more sources than Backlight's panel has")
                    table.put(word + 4, unused.pop(0))
            at = after
        if unused or at != len(table):
            raise ValueError(f"VLyt {stock:#x} is not Backlight's panel")
        rid = self.panels[key] = self.allocate()
        self.add("VLyt", rid, table)
        if ("TEVT", stock) in self.bank.index:
            self.add("TEVT", rid, self.bank.get("TEVT", stock))
        return rid

    def copy_layout(self, stock, new, title=None, instead=None, table=None, panel=None):
        """The stock layout `stock` as our layout `new`: the same views, each
        an instance of our own.

        title: the status bar's; instead: {stock ID: ours} for the templates
        and binding tables the views use; table: the list's ITEM table; panel:
        (title, image, value) sources for Backlight's right panel."""
        backlight = self.names["Settings_Backlight_Panel_Template"] if panel else None
        lists = split_blocks(self.bank.get("SLyt", stock))
        for _, entry in lists:
            views = split_blocks(self.bank.get("SSin", entry.word(0)))
            list_id = self.allocate()
            for _, view in views:
                if panel and view.word(4) == backlight:
                    view.put(8, self.panel_bindings(view.word(8), panel))
                    panel = None  # the first one is the panel
                self.own_view(view, title, instead or {}, table)
            self.add("SSin", list_id, join_blocks(views))
            entry.put(0, list_id)
        if panel:
            raise ValueError(f"SLyt {stock:#x} does not show Backlight's panel")
        self.add("SLyt", new, join_blocks(lists))
        self.add("SEVT", new, self.bank.get("SEVT", stock))

    def own_view(self, view, title, instead, table):
        """Make a layout's view (ID, template, bindings) ours: a new ID, with
        what the stock one has under its ID, and `instead`'s replacements."""
        stock, template, bindings = view.word(0), view.word(4), view.word(8)
        ours = self.allocate()
        view.put(0, ours)
        view.put(4, instead.get(template, template))
        view.put(8, instead.get(bindings, bindings))
        if ("VCrv", stock) in self.bank.index:
            self.add("VCrv", ours, self.bank.get("VCrv", stock))
        if ("VCvs", stock) in self.bank.index:
            bar = next((text for name, text in TITLED_BARS.items()
                        if template == self.names[name]), None) if title is not None else None
            values = self.bank.get("VCvs", stock)
            if bar or table is not None:
                values = self.own_values(split_blocks(values), title, bar, table)
            self.add("VCvs", ours, values)

    def own_values(self, values, title, bar, table):
        if bar:
            if [kind for kind, _ in values] != [self.names[bar]]:
                raise ValueError(f"{bar} is not the one value its status bar has")
            values[0][1].put(12, title)
        if table is not None:
            for kind, value in values:
                if kind == ITEM_TABLE_BINDING:
                    value.put(4, table)
        return join_blocks(values)

    def template(self, rid, views, stock):
        """Our View `rid`, with what goes with the stock template it is like."""
        self.add("View", rid, join_blocks(views))
        self.add("TMLT", rid, self.apple("TMLT", stock))

    def screen(self, rid, stock, layout, events=None, kind=None, table=None):
        """Our screen `rid`: the stock one's class, and its first layout
        replaced by ours. Its own events unless `events`; `kind`: the layout's,
        if not the stock one's; `table`: its list's rows."""
        self.add("SCST", rid, self.apple("SCST", stock))
        self.add("CEVT", rid, self.apple("CEVT", stock) if events is None else counted(events))
        (tag, first), *others = split_blocks(self.apple("SLst", stock))
        first = patched(first, {0: layout} if kind is None else {0: layout, 4: kind})
        self.add("SLst", rid, join_blocks([(tag, first), *others]))
        if table is not None:
            slot = split_blocks(self.apple("VSlt", stock))
            self.add("VSlt", rid, self.own_values(slot, None, None, table))

    def backlight_screen(self, screen, layout, kind, table, events):
        """A screen on Settings > Backlight's class, which drops the actions
        it does not know; CFW_EXTRA patches its vtable to forward CFW_* ones
        (src/bt/extra_main.c)."""
        self.screen(screen, "SettingsMenus_Backlight_Screen", layout, events, kind, table)

    def compile(self, document):
        """Add a .ui file's resources. Returns the IDs its header defines, and
        the rows the payload relabels or hides (Binding), by name."""
        return _Page(self, document).run()


class Binding:
    """A row the payload changes at runtime: src/core/ui.h cfw_ui_action."""

    def __init__(self, item, index):
        self.item, self.index = item, index  # index: its place in `table`
        self.table = 0
        self.labels = None  # an action's SORCs, one per value; None for a sub-menu's row

    def initializer(self, labels="0"):
        return f"{{{self.table:#x}, {self.index}, {self.item:#x}, {len(self.labels or ())}, {labels}}}"


class _Page:
    """One .ui file on its way into a Menus."""

    def __init__(self, menus, document):
        self.menus, self.doc = menus, document
        # Every new row is a copy of the stock Settings > EQ row (a row that
        # opens a sub-menu); toggles copy the Clicker row instead.
        self.plain_row = self.settings_row("SettingsMenu_ListItem_EQ")[1]
        self.labels = {}  # text -> SORC, shared within this file
        self.ids = {}     # generated header #defines
        self.actions = {}  # action, or "<sub-menu>_Row" -> Binding
        self.panels = {}  # panel spec -> (title, image, value) sources

    def run(self):
        root, m = self.doc.root, self.menus
        ids = {}
        if root.kind == "splash":
            ids = self.splash(root)
        elif root.kind == "menu":
            self.menu(root)
            ids = {name: m.named[name] for name in (root.name + "_Screen", root.name + "_Layout")}
        elif root.kind == "text":
            self.text_page(root)
        if root.kind != "splash":
            self.settings_entry()
        for name, text in self.doc.phrases:
            self.ids[name] = m.phrase(name, text)
        for action in self.doc.actions:
            self.actions[action.name].labels = [self.label(text) for _, text
                                                in self.doc.values[action.values]]
        return {**ids, **self.ids}, self.actions

    def label(self, text):
        if text not in self.labels:
            self.labels[text] = self.menus.label(text)
        return self.labels[text]

    # --- rows

    def settings_row(self, name):
        """(kind, data) of a stock row of Settings."""
        wanted = self.menus.native(name)
        for block in split_blocks(self.menus.apple("ITEM", "SettingsMenu_Items")):
            if block[1].word(ROW_ITEM) == wanted:
                return block
        raise ValueError(f"Settings has no row {name}")

    def row(self, label, item=None):
        """A row that reads `label` (a SORC): its item and its block."""
        item = item or self.menus.allocate()
        return item, (0, patched(self.plain_row, {ROW_ITEM: item, ROW_LABEL: label}))

    def toggle_row(self, node, item=None):
        """Clicker-style row: title on the left, a blue value Str on the right
        (<name>_Value, written at runtime), or with style "check" an image
        there, read from the model."""
        m = self.menus
        item = item or m.allocate()
        kind, stock = self.settings_row("SettingsMenu_ListItem_Clicker")
        value = self.value(node.name)
        both = m.allocate()
        title = split_blocks(m.current("SORC", self.label(node.title)))
        words = {ROW_ITEM: item, ROW_LABEL: both}
        if node.style == "check":
            words[ROW_STYLE] = IMAGE_ROW
            self.ids["CFW_UI_CheckBlack"] = m.native("Settings_MainMenu_CheckmarkBlack_Image")
        right = source_block(SETTINGS, value, IMAGE if node.style == "check" else BLUE_TEXT)
        m.add("SORC", both, join_blocks([*title, right]))
        self.ids[node.name + "_Item"] = item
        self.ids[node.name + "_Value"] = value
        return item, (kind, patched(stock, words))

    def value(self, toggle):
        """The Str a toggle's blue value shows (<toggle>_Value), written at
        runtime; allocated by whichever of the row and a panel needs it first."""
        name = toggle + "_Value"
        return self.menus.named.get(name) or self.menus.allocate(name)

    @staticmethod
    def push(item, name, handler="", transition="foregroundpush"):
        """Choosing the row opens the page `name`."""
        step = ["navigator.PushScreen", name + "_Screen", name + "_Layout"]
        return row_event(item, "chosen", handler, step + [transition] if transition else step)

    # --- pages

    def menu(self, menu):
        """A menu's page, after the pages its rows open."""
        blocks, events, bound = [], [], []
        stay = ("navigator.SwitchLayout", menu.name + "_Layout")
        for index, node in enumerate(menu.items):
            if node.kind == "toggle":
                item, block = self.toggle_row(node)
                chosen = row_event(item, "chosen", node.name + "_Toggle", stay)
            else:
                item, block = self.row(self.label(node.title))
                block[1].put(ROW_STYLE, PLAIN_ROW)
                if node.kind == "menu":
                    # Bound as an action is, so bt.c can show / hide the row.
                    self.actions[node.name + "_Row"] = Binding(item, index)
                    bound.append(node.name + "_Row")
                    chosen = self.push(item, node.name, node.open)
                    self.menu(node)
                    if node.hidden:
                        block[1].put(ROW_VISIBLE, 0)
                elif node.kind == "text":
                    chosen = self.push(item, node.name)
                    self.text_page(node)
                else:
                    self.actions[node.name] = Binding(item, index)
                    bound.append(node.name)
                    if node.opens:
                        chosen = self.push(item, node.opens, node.name)
                    else:
                        chosen = row_event(item, "chosen", node.name,
                                           ("navigator.PopTopScreen",) if node.back else stay)
            blocks.append(block)
            events.append(chosen)
            if menu.refresh:
                # Resting on a row runs the refresh handler; the
                # SwitchLayout-to-self is what makes this view deliver it.
                # refresh-per-row: <refresh><n>, so the payload knows the row.
                number = str(index + 1) if menu.refresh_per_row else ""
                events.append(row_event(item, "delayedselected", menu.refresh + number, stay))
        if menu.hold_opens and ("menu", menu.hold_opens) not in [(n.kind, n.name) for n in menu.items]:
            raise ValueError(f"{menu.name}: hold-opens {menu.hold_opens} is not a sub-menu")
        table = self.list_page(menu, blocks, events)
        for name in bound:
            self.actions[name].table = table

    def list_page(self, menu, rows, events):
        """The page itself, on Settings > Backlight's screen class. style
        "split": its layout, list on the left and the right panel (Backlight's
        own, or the menu's); "list": Extras > Notes' full-width list layout.
        dynamic_title: the title is its own Str, <name>_Title, which the
        payload rewrites before the page opens (like a row label).
        hold, hold_opens: holding Select runs the handler. A row has no
        hold event: button.select.pressandhold belongs to the layout, as on
        the stock Music lists, so the handler must know the
        row from the rest events. An event's navigator steps run whatever its
        handler does, so the hold only switches to its own layout (as rest
        events do, to be delivered); the menu's page opens when the handler
        posts controller.<menu> (osos_controller_post_event), which the
        layout pushes, like the stock controller.GotoGeniusList.
        on_back: a handler Menu (back) and Menu held run before they pop."""
        m, name = self.menus, menu.name
        screen, layout, table = m.allocate(name + "_Screen"), m.allocate(name + "_Layout"), m.allocate()
        m.add("ITEM", table, join_blocks(rows))
        m.tables[name] = (table, screen)
        if menu.dynamic_title:
            self.ids[name + "_Title"] = m.allocate(name + "_Title")
            title = m.live_text(menu.title, self.ids[name + "_Title"])
        else:
            title = m.label(menu.title)
        if menu.style == "list":
            m.copy_layout(m.native("Notes_List_Layout"), layout, title, table=table)
        else:
            m.copy_layout(m.native("Settings_BacklightMenu_Layout"), layout, title, table=table,
                          panel=self.panel(menu.panel) if menu.panel else None)
        # Layout kind 5 (Notes' list controller) instead of Backlight's 4,
        # which never delivers our handler events.
        m.backlight_screen(screen, layout, 5, table, events)
        buttons = [event("button.menu.up", menu.on_back, ("navigator.PopTopScreen",)),
                   event("button.menu.pressandhold", menu.on_back, ("navigator.PopToMainScreen",))]
        if menu.hold_opens:
            opened = menu.hold_opens
            buttons += [event("button.select.pressandhold", menu.hold,
                              ("navigator.SwitchLayout", name + "_Layout")),
                        event("controller." + opened, "",
                              ("navigator.PushScreen", opened + "_Screen", opened + "_Layout",
                               "foregroundpush"))]
        m.replace("SEVT", layout, counted(buttons))
        return table

    def text_page(self, node):
        """A page like Settings > Legal, scrolling text."""
        m, legal = self.menus, "Settings_Legal_Template"
        screen, layout = (m.allocate(node.name + part) for part in ("_Screen", "_Layout"))
        ours = {m.native(legal): m.allocate()}
        title = m.label(node.title)
        m.template(*ours.values(), self.text_views(node.text), legal)
        m.copy_layout(m.native("Settings_Legal_Screen_Default"), layout, title, ours)
        m.screen(screen, "Settings_Legal_Screen", layout)

    def text_views(self, text):
        """The text's paragraphs, which empty lines separate, each a copy of
        Legal's first one hung below the one before, and Legal's bottom
        margin below the last."""
        m = self.menus
        stock = split_blocks(m.apple("View", "Settings_Legal_Template"))
        (kind, paragraph), (margin_kind, margin) = stock[1], stock[-1]
        views, above = [], 0
        for part in filter(None, map(str.strip, text.split("\n\n"))):
            view = m.allocate()
            views.append((kind, patched(paragraph, {
                0x0C: 12 if above else 15,  # the gap over it,
                0x10: above,                # from this view's
                0x14: 3 if above else 0,    # bottom edge (0: the page's top)
                0x30: view, 0x64: m.label(part)})))
            above = view
        return [*views, (margin_kind, patched(margin, {0x10: above, 0x30: m.allocate()}))]

    def panel(self, spec):
        """Sources for the right panel: title, icon tile, toggle value."""
        if spec not in self.panels:
            icon, title, toggle = spec
            m = self.menus
            if toggle:
                value = self.value(toggle)
                if not any(node.kind == "toggle" and node.name == toggle
                           for node in self.doc.root.walk()):
                    self.ids[toggle + "_Value"] = value  # the panel's own text
                if ("Str ", value) not in m.added:
                    m.add("Str ", value, _str(""))  # until bt.c first writes it
                # From the model like the row's own value, so bt.c's model
                # notify on the Str ID repaints the panel without a re-entry.
                shown = m.bind(SETTINGS, value)
            else:
                shown = self.label("")
            self.panels[spec] = (self.label(title), m.image(icon), shown)
        return self.panels[spec]

    # --- the root's row in Settings

    def settings_entry(self):
        """The root's row in Settings (or a plugin's, in another's menu), what
        choosing it does, and its hover preview.

        A <toggle>: choosing it runs <name>_Toggle and, like the stock
        Clicker row, no navigator action, so Settings stays as it is."""
        m, root = self.menus, self.doc.root
        item = self.root_item() if m.splice else None
        if root.kind == "toggle":
            item, block = self.toggle_row(root, item)
            events = [row_event(item, "chosen", root.name + "_Toggle")]
        else:
            item, block = self.row(m.label(root.title), item)
            in_place = root.style == "split" and not self.doc.host
            events = [self.push(item, root.name, self.doc.open, "" if in_place else "foregroundpush")]
        table, screen = m.native("SettingsMenu_Items"), m.native("SettingsMenus_Main_Screen")
        if not m.splice:
            rows = split_blocks(m.current("ITEM", table))
            rows.insert(self.settings_anchor(rows) + 1, block)
            m.replace("ITEM", table, join_blocks(rows))
        else:
            # After the first of the anchors the list has when the plugin
            # loads (another plugin's may not be on the iPod), at the end with none.
            anchors = []
            if self.doc.host:
                # Another plugin's menu (its page is of Backlight's screen
                # class, list_page): no anchor, so the row goes at its end.
                if self.doc.host not in m.hosts:
                    raise ValueError(f"no menu {self.doc.host} to put {root.name}'s row into")
                table, screen = m.hosts[self.doc.host]
            else:
                anchors = self.splice_anchors()
            m.splices.append((SPLICE_INSERT, "ITEM", table, anchors, pack_block(*block), 1))
        m.settings_rows[root.name] = item
        if not self.doc.skip_preview:
            events.append(self.preview(item))
        if m.splice:
            m.splices.append((SPLICE_APPEND, "CEVT", screen, [], Blob(b"".join(events)), len(events)))
        else:
            all_events = m.current("CEVT", screen)
            all_events = patched(all_events, {0: all_events.word(0) + len(events)})
            all_events.append(b"".join(events))
            m.replace("CEVT", screen, all_events)

    def settings_anchor(self, rows):
        """The index of the row the root's row goes after: the first of
        `after`'s "|"-separated names that Settings has, each a stock row or
        the root of an earlier .ui file (CFW_BT: after the Bluetooth row when
        the build has it, else the next name)."""
        m = self.menus
        for name in self.doc.after.split("|"):
            item = m.settings_rows.get(name)
            if item is None and name in m.names:
                item = m.native(name)
            index = next((i for i, (_, data) in enumerate(rows) if data.word(0x30) == item), None)
            if item is not None and index is not None:
                return index
        raise ValueError(f"Settings has no row {self.doc.after}")

    def splice_anchors(self):
        """`after`'s names as items: stock rows, rows of this plugin, other
        plugins' (a name two plugins have: either's row)."""
        m, anchors = self.menus, []
        for name in self.doc.after.split("|"):
            found = m.settings_rows.get(name) or m.roots.get(name) or m.names.get(name)
            if found:
                anchors += found if isinstance(found, list) else [found]
        if not anchors:
            raise ValueError(f"Settings has no row {self.doc.after}")
        return anchors

    def root_item(self):
        """The item of a plugin's next Settings row: the next of its block's
        first IDs, where other plugins' `after` finds it."""
        m = self.menus
        if len(m.settings_rows) >= ROOT_SLOTS:
            raise ValueError(f"a plugin has at most {ROOT_SLOTS} Settings rows")
        return m.first_id + len(m.settings_rows)

    def preview(self, item):
        """The Settings row's hover preview: a copy of Backlight's preview
        layout on the Settings screen showing the root's right panel. Like the
        stock rows, resting on the row switches to it (after `hover`, else
        `refresh`)."""
        m, root = self.menus, self.doc.root
        name = root.name + "_Preview_Layout"
        layout = m.allocate(name)
        backlight = m.native("SettingsMenus_Backlight_Layout")
        m.copy_layout(backlight, layout, panel=self.panel(root.panel))
        screen = m.native("SettingsMenus_Main_Screen")
        layouts = split_blocks(m.current("SLst", screen))
        stock = [data for _, data in layouts if data.word(0) == backlight]
        if len(stock) != 1:
            raise ValueError("Settings screen does not list Backlight's preview")
        entry = (0, patched(stock[0], {0: layout}))
        if m.splice:  # a block at the list's end: an insert with no anchor
            m.splices.append((SPLICE_INSERT, "SLst", screen, [], pack_block(*entry), 1))
        else:
            m.replace("SLst", screen, join_blocks([*layouts, entry]))
        return row_event(item, "delayedselected", self.doc.hover or root.refresh,
                         ("navigator.SwitchLayout", name))

    # --- <splash>: a full screen like disk mode's --------------------------

    # Disk mode's Connected layout (DiskMode_ScreenLayout_Connected): three instances, Background_Template (the
    # light-blue picture), NowPlaying_StatusBar_Template (the grey bar, its
    # title bound through VCvs NowPlaying_StatusBar_Text_View) and
    # DiskMode_View, whose elements are the icon (imag, the stock picture's
    # SORC at +0x78), two texts (white, DiskModeLargeFont / DiskModeSmallFont)
    # and a progress bar. Element words: +0x0c top, +0x30 the element's ID,
    # +0x4c its kind; text +0x64 the SORC; pgog +0x64 the SORC.
    IMAG, TEXT, PGOG = 0x696D6167, 0x74657874, 0x70676F67
    # DiskMode_View blocks: the connected icon is two pictures at one place,
    # drawn in order (DiskMode_View_Connected shows both): the orange layer
    # (SORC 0x869) and the connector over it (0x86a); then the two texts.
    BADGE, ICON, LARGE, SMALL = 0, 1, 4, 5

    def splash_element(self, stock, element, top, source=None):
        kind, data = stock
        words = {0x0C: top, 0x30: element}
        if source is not None:
            words[0x64] = source
        return kind, patched(data, words)

    def splash_bar(self, element, top, source):
        words = [0] * 28
        words[0x00 // 4], words[0x0C // 4] = 0x3C, top
        words[0x18 // 4], words[0x20 // 4], words[0x24 // 4] = 0x0C, 6, (-0x3C) & 0xFFFFFFFF
        words[0x30 // 4] = element
        words[0x3C // 4] = words[0x40 // 4] = 0xFFFFFFFF
        words[0x44 // 4], words[0x48 // 4], words[0x4C // 4] = 0x80FFFF, 4, self.PGOG
        words[0x50 // 4] = words[0x54 // 4] = 0xFFFFFFFF
        # As disk mode's bar, but +0x60 = 0: 1 with 0x10000 is the "daisy"
        # (busy) style, which ignores the value. The value comes from a
        # {value, min, max} 'Cntl' answer (usb_dac.c bar_control).
        words[0x58 // 4], words[0x5C // 4], words[0x60 // 4] = 0x80FFFF, 0x10000, 0
        words[0x64 // 4], words[0x68 // 4], words[0x6C // 4] = source, 0x400, 0x0A
        return (self.PGOG, struct.pack("<28I", *words))

    def splash(self, root):
        """<splash>: disk mode's Connected layout with our View in
        DiskMode_View's place (the stock icon, then our lines and bar, one
        under the other), on Backlight's screen class (its action slots
        forward CFW_* actions: src/features/usb_dac_hooks.c). Layout events:
        the wheel runs <id>_Wheel, Select <id>_Select, Play/Pause, Next and
        Previous <id>_PlayPause / _Next / _Prev, Menu (pressed or held)
        <id>_Menu, with no navigator step, so the screen stays until the
        payload takes it away."""
        m = self.menus
        name = root.name
        screen, layout = m.allocate(name + "_Screen"), m.allocate(name + "_Layout")
        template, table = m.allocate(), m.allocate()
        stock = split_blocks(m.apple("View", "DiskMode_View"))
        kinds = [kind for kind, _ in stock]
        if kinds[self.BADGE] != self.IMAG or kinds[self.ICON] != self.IMAG or \
                kinds[self.LARGE] != self.TEXT or kinds[self.SMALL] != self.TEXT:
            raise ValueError("unexpected DiskMode_View elements")
        views = [self.splash_element(stock[self.BADGE], m.allocate(), 0x22),
                 self.splash_element(stock[self.ICON], m.allocate(), 0x22)]
        top = 0x90
        for node in root.items:
            element = m.allocate()
            value = m.allocate(node.name + "_Value")
            self.ids[node.name + "_Value"] = value
            if node.kind == "line":
                m.add("Str ", value, _str(node.text))
            # A Settings-model property, as disk mode's texts are
            # its model's (DiskModeModel_GetProperty: type 'Str ', answered
            # with Resource_GetString): the payload rewrites the Str and
            # notifies the model, and the text re-reads it. A plain Str
            # source is read once: the line never changed.
            source = m.bind(SETTINGS, value)
            if node.kind == "line":
                block = stock[self.LARGE if node.large else self.SMALL]
                views.append(self.splash_element(block, element, top, source))
                top += 0x1A if node.large else 0x16
            else:
                views.append(self.splash_bar(element, top + 2, source))
                top += 0x14
        # Font seeds: a font draws only the glyphs the boot-time preflight
        # baked from the texts it read (cfw_next_screen),
        # and a model-bound line's text is not read there: these plain-Str
        # texts, one per font, below the screen, carry every character the
        # payload writes into the lines.
        # The .ui lines' texts list those characters, per font.
        seeds = {large: " ".join(node.text for node in root.items
                                 if node.kind == "line" and node.large == large)
                 for large in (True, False)}
        for block, text in ((self.LARGE, seeds[True]), (self.SMALL, seeds[False])):
            source = m.live_text(text, m.allocate())
            views.append(self.splash_element(stock[block], m.allocate(), 0x140, source))
        m.template(template, views, "DiskMode_View")
        # The grey status bar keeps our title: its text element's flag 0x80
        # attaches the title/clock swapper (text factory 0x0817a978 ->
        # 0x0819c758: two timers and an event pre-handler), which showed the
        # time in place of the title. Our copy of the bar's View clears it;
        # element IDs stay, so the stock bindings still match.
        bar = m.allocate()
        bar_views = split_blocks(m.apple("View", "NowPlaying_StatusBar_Template"))
        titles = [data for kind, data in bar_views
                  if kind == self.TEXT and data.word(0x30) == m.native("NowPlaying_StatusBar_Text_View")]
        if len(titles) != 1:
            raise ValueError("unexpected NowPlaying_StatusBar_Template title")
        titles[0].put(0x5C, titles[0].word(0x5C) & ~0x80)
        m.template(bar, bar_views, "NowPlaying_StatusBar_Template")
        m.statusbar_copies[bar] = "NowPlaying_StatusBar_Template"
        # Our bindings: none (an empty TEVT, as Legal's template default).
        # DiskMode_View_Connected's VLyt binds properties of the stock
        # elements (0xdad0dd4..dda); applying one to a View without that
        # element calls through a null element (0x08177900, the non-SORC
        # branch after vtable +0xe4): the iPod rebooted on connect.
        bindings = m.allocate()
        m.add("TEVT", bindings, u32(0))
        m.copy_layout(m.native("DiskMode_ScreenLayout_Connected"), layout, m.label(root.title),
                      {m.native("DiskMode_View"): template,
                       m.native("DiskMode_View_Connected"): bindings,
                       m.native("NowPlaying_StatusBar_Template"): bar})
        m.add("ITEM", table, join_blocks([]))
        # Layout kind 10, as disk mode's: the display switches to and from a
        # kind-10 layout without animation (Display_TransitionLayouts
        # 0x081748cc; the kinds of both layouts pick the slide otherwise).
        m.backlight_screen(screen, layout, 10, table, [])
        handlers = {"wheel": "_Wheel", "button.select.up": "_Select",
                    "button.playpause.up": "_PlayPause", "button.next.up": "_Next",
                    "button.prev.up": "_Prev", "button.menu.up": "_Menu",
                    "button.menu.pressandhold": "_Menu"}
        m.replace("SEVT", layout, counted([event(what, name + does) for what, does in handlers.items()]))
        return {name + "_Screen": screen, name + "_Layout": layout}


# --- C output -------------------------------------------------------------------


def _c_array(ctype, name, values, size="", public=False):
    rows = [", ".join(values[i:i + 12]) for i in range(0, len(values), 12)] or ["0"]
    return "\n".join([f"{'' if public else 'static '}const {ctype} {name}[{size}] = {{",
                      *(f"    {row}," for row in rows), "};"])


def _c_table(declaration, rows):
    return "\n".join([f"{declaration} = {{", *(f"    {row}," for row in rows), "};"])


def _c_bytes(name, data):
    return _c_array("unsigned char", name, [f"{byte:#x}" for byte in data])


def header(document, ids, actions):
    """<stem>_ui.h: the IDs, the rows and the value numbers for the payload."""
    lines = ["#pragma once", '#include "ui.h"', ""]
    lines.extend(f"#define {name} {value:#x}u" for name, value in ids.items())
    lines.extend(f"extern const struct cfw_ui_action {name.lower()};" for name in actions)
    lines.extend(f"extern const int32_t {name}[{len(states)}];"
                 for name, states in document.values.items())
    return "\n".join([*lines, ""])


def bindings(document, actions):
    """C definitions bt.c uses to relabel action rows at runtime. Built into
    both the payload and CFW_EXTRA, so both agree on the resource IDs."""
    parts = ['#include "ui.h"\n']
    for name, states in document.values.items():
        parts.append(_c_array("int32_t", name, [str(number) for number, _ in states], public=True))
    # The actions, then the sub-menus' rows.
    for name, bound in sorted(actions.items(), key=lambda entry: entry[1].labels is None):
        labels = "0"
        if bound.labels is not None:
            labels = name.lower() + "_labels"
            parts.append(_c_array("uint32_t", labels, [f"{label:#x}" for label in bound.labels]))
        parts.append(f"const struct cfw_ui_action {name.lower()} = {bound.initializer(labels)};")
    return "\n".join([*parts, ""])


def read_l10n(path):
    """<ui>.l10n: `[locale]` sections (the language-bank keys, e.g. de_DE) of
    `English text = translation` lines; `#` starts a comment line."""
    tables, locale = {}, None
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            locale = line[1:-1].strip()
            tables.setdefault(locale, {})
            continue
        if locale is None or " = " not in line:
            raise ValueError(f"{path}:{number}: expected [locale] or 'English = translation'")
        english, translation = (part.strip() for part in line.split(" = ", 1))
        tables[locale][english] = translation
    return tables


def l10n_entries(menus, tables, source):
    """locale -> [(Str ID, translation)]. Stock texts are Apple's to translate;
    a text no Str of ours has is a typo."""
    out = {}
    for locale, table in tables.items():
        entries = out.setdefault(locale, [])
        for english, translation in table.items():
            if english in menus.stock_sources or english in menus.bank.strings():
                continue
            if english not in menus.translatable:
                raise ValueError(f"{source}: [{locale}] no label or phrase reads {english!r}")
            entries += [(rid, translation) for rid in menus.translatable[english]]
    return out


def _c_string(text):
    out = []
    for byte in text.encode("utf-8"):
        out.append(chr(byte) if 32 <= byte < 127 and byte not in (34, 92, 63) else f"\\{byte:03o}")
    return '"' + "".join(out) + '"'


def is_segmented(kind, blob, segmented):
    """Whether resources_c emits `blob` as literal bytes plus stock spans
    (every kind, Views included: OSOS gets the bank's assembled copy)."""
    return segmented and bool(blob.runs())


def _zero_runs(data, least=32):
    """The clear parts of a plugin's bitmap, as runs copied from nowhere:
    (start, None, size) for `least` zero bytes or more. The rsrc volume is
    small, and an icon is mostly clear."""
    return [(m.start(), None, len(m.group()))
            for m in re.finditer(b"\0{%d,}" % least, bytes(data))]


def _block_c(name, blob, runs, load_offset):
    """(the C arrays, the size, data, segments and segment count of a struct
    cfw_resource) for a blob whose `runs`, (position, osos.bin offset or None
    for zeros, size), are not in the payload: src/core/bank.c makes them. A
    segment is a size, for the next literal bytes, or a size with the top bit
    and an address, 0 for zeros."""
    literal, words, segments, at = bytearray(), [], 0, 0
    for start, offset, size in [*runs, (len(blob), None, 0)]:
        if start > at:
            literal += blob.data[at:start]
            words.append(f"{start - at:#x}")
            segments += 1
        if size:
            address = 0 if offset is None else offset - load_offset + RUNTIME_BASE
            words += [f"{1 << 31 | size:#x}", f"({address:#x})"]
            segments += 1
        at = start + size
    parts = [_c_bytes(name, literal)]
    if runs:
        parts.append(_c_array("uint32_t", name + "_segments", words))
        return parts, f"{len(blob)}, {name}, {name}_segments, {segments}"
    return parts, f"sizeof({name}), {name}, 0, 0"


def _kind(kind):
    return f"{int.from_bytes(kind.encode('ascii'), 'big'):#x}"


def _splices_c(menus, load_offset, locales):
    """A plugin's splices and its descriptor (src/core/plugin_ui.h), after
    resources_c's tables. Bytes copied from stock resources are spans of the
    loaded firmware, as in a segmented resource: a plugin's file holds none
    of Apple's."""
    parts, rows = [], []
    made = [blob for (kind, _), blob in menus.added.items()
            if blob.runs() or kind == "BMap" and _zero_runs(blob.data)]
    for i, (op, kind, rid, anchors, blob, count) in enumerate(menus.splices):
        arrays, block = _block_c(f"splice_{i}", blob, blob.runs(), load_offset)
        parts += [*arrays, _c_array("uint32_t", f"splice_{i}_anchors", [f"{a:#x}" for a in anchors])]
        rows.append(f"{{{op}, {_kind(kind)}, {rid:#x}, splice_{i}_anchors, {len(anchors)}, "
                    f"{{0, 0, {block}}}, {count}}}")
        made += [blob] if blob.runs() else []
    scratch = max(map(len, made), default=0)
    parts.append(_c_table(f"static const struct cfw_splice splices[{max(len(rows), 1)}]", rows))
    parts.append(_c_table("const struct cfw_plugin_resources cfw_plugin_resources", [
        f"cfw_resources, {len(menus.added)}", f"cfw_resource_names, {len(menus.named)}",
        f"cfw_l10n_locales, {locales}", f"splices, {len(rows)}", str(scratch)]))
    return parts


def resources_c(menus, segmented, load_offset, l10n=None):
    """ui_resources.c: the tables src/core/resources.c installs at boot, or a
    plugin's (menus.splice), with its splices and descriptor.

    segmented: keep only our own bytes in the payload; what was copied from
    stock resources is copied again from the loaded firmware (is_segmented).
    A plugin's bitmaps have segments too, for their clear parts (_zero_runs)."""
    parts = [f'#include "{"plugin_ui.h" if menus.splice else "resources.h"}"\n']
    rows = []
    for i, ((kind, rid), blob) in enumerate(menus.added.items()):
        if menus.splice and kind == "BMap":
            runs = _zero_runs(blob.data)
        else:
            runs = blob.runs() if is_segmented(kind, blob, segmented) else []
        if not runs:
            blob.written_out()
        arrays, block = _block_c(f"resource_{i}", blob, runs, load_offset)
        parts += arrays
        rows.append(f"{{{_kind(kind)}, {rid:#x}, {block}}}")
    parts.append(_c_table("const struct cfw_resource cfw_resources[]", rows))
    parts.append(f"const uint32_t cfw_resource_count = {len(rows)};")
    names = [f'{{"{name}", {rid:#x}}}' for name, rid in menus.named.items()]
    # An array a plugin's descriptor points at has at least one entry.
    room = max(len(names), 1) if menus.splice else len(names)
    parts.append(_c_table(f"const struct cfw_resource_name cfw_resource_names[{room}]", names))
    parts.append(f"const uint32_t cfw_resource_name_count = {len(names)};")
    locales = []
    for i, (locale, entries) in enumerate(sorted((l10n or {}).items())):
        parts.append(_c_table(f"static const struct cfw_l10n_entry l10n_{i}[]",
                              [f"{{{rid:#x}, {_c_string(text)}}}" for rid, text in entries]))
        locales.append(f'{{"{locale}", l10n_{i}, {len(entries)}}}')
    parts.append(_c_table(f"const struct cfw_l10n_locale cfw_l10n_locales[{max(len(locales), 1)}]",
                          locales))
    parts.append(f"const uint32_t cfw_l10n_locale_count = {len(locales)};")
    if menus.splice:
        parts += _splices_c(menus, load_offset, len(locales))
    return "\n".join([*parts, ""])


def generate(ui_files, bank, names, out, substitutions, segmented, load_offset,
             statusbar_icons=None, debug=False, ble=False, first_id=FIRST_ID, splice=False,
             roots=None, hosts=None, statusbar_slots=False, statusbar_shared=False,
             status_icons=None, badge=False):
    """Write <stem>_ui.h / <stem>_bindings.c per file and ui_resources.c, plus
    statusbar_ui.h with the Bluetooth status-bar slot when `statusbar_icons`
    is given (toolkit/statusbar.py); statusbar_slots: the slot in the files'
    own status-bar copies alone (another plugin's); statusbar_shared: every
    slot in the stock templates (the statusbar plugin's); status_icons: a
    plugin's bitmaps for its slot, by name; badge: the format badge on Now
    Playing (toolkit/now_playing.py). Returns the generated C files, in
    link order."""
    menus = Menus(bank, names, first_id, splice, roots, hosts)
    generated = []
    tables = []
    for path in ui_files:
        document = parse(path, substitutions, debug, ble)
        ids, actions = menus.compile(document)
        if path.with_suffix(".l10n").exists():
            tables.append(path.with_suffix(".l10n"))
        if document.values or actions:
            target = out / (path.stem + "_bindings.c")
            target.write_text(bindings(document, actions))
            generated.append(target)
        (out / (path.stem + "_ui.h")).write_text(header(document, ids, actions))
    if statusbar_icons:
        from . import statusbar
        statusbar.generate(menus, statusbar_icons, out)
    elif statusbar_slots:
        from . import statusbar
        statusbar.slots(menus)
    if statusbar_shared:
        from . import statusbar
        statusbar.shared(menus)
    if status_icons:
        from . import statusbar
        statusbar.icons(menus, status_icons, out)
    if badge:
        from . import now_playing
        now_playing.badge(menus, out)
    target = out / "ui_resources.c"
    l10n = {}
    for table in tables:
        for locale, entries in l10n_entries(menus, read_l10n(table), table).items():
            l10n.setdefault(locale, []).extend(entries)
    target.write_text(resources_c(menus, segmented, load_offset, l10n))
    return generated + [target]
