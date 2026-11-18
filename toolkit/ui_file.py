# SPDX-License-Identifier: GPL-3.0-or-later
"""Read a src/ui/*.ui file into a Document of Nodes, for the Classic's
generator (toolkit/menus.py, which describes the elements) and the iPod
Video's (toolkit/pp_menus.py).

ELEMENTS says what each element may carry; reading one is the same for all of
them, and what is left is what an element means beyond its attributes.
"""

import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from typing import NamedTuple


class Element(NamedTuple):
    needs: str          # attributes it must have
    takes: str = ""     # attributes it may have
    flags: str = ""     # the same, "true" or "false" (the default)
    holds: str = ""     # the elements inside it


ELEMENTS = {
    "values": Element("id", holds="value"),
    "value": Element("number label"),
    "phrase": Element("id text"),
    "menu": Element("id title", "style open refresh icon icon-value hold hold-opens on-back",
                    "hidden dynamic-title refresh-per-row", holds="menu text toggle action"),
    "text": Element("id title file"),
    "toggle": Element("id title", "style icon icon-value"),
    "action": Element("id title values", "opens", "back"),
    "splash": Element("id title", holds="line bar"),
    "line": Element("id text", flags="large"),
    "bar": Element("id"),
    "settings-entry": Element("menu", "after in open hover", "skip-preview"),
}
ROOTS = ("menu", "text", "toggle", "splash")
STYLES = {"menu": ("split", "list"), "toggle": ("", "check")}  # the first is the default
# Which builds an element is for: marked "true", it is left out of the others.
MARKS = ("debug", "ble", "video", "classic")


@dataclass
class Node:
    kind: str  # its element: menu, text, toggle, action, splash, line, bar
    name: str
    title: str = ""
    items: list = field(default_factory=list)
    style: str = ""
    panel: tuple = ()     # the right panel: (PNG path, title, toggle id or "")
    values: str = ""      # <action>: the <values> its label is one of
    opens: str = ""
    back: bool = False
    file: str = ""        # <text>: where its text is from
    text: str = ""        # <text>, <line>
    large: bool = False   # <line>
    hidden: bool = False
    open: str = ""        # handlers: the page opens,
    refresh: str = ""     # a row is rested on,
    refresh_per_row: bool = False  # ... as <refresh><n>, n the row from 1
    on_back: str = ""     # Menu (back, and held for the Main Menu),
    hold: str = ""        # Select held on this page's list,
    hold_opens: str = ""  # which then opens this menu (controller.<hold_opens>)
    dynamic_title: bool = False  # the title is <menu>_Title, a Str the payload rewrites

    def walk(self):
        """This node and everything in it, in the file's order."""
        yield self
        for child in self.items:
            yield from child.walk()


@dataclass
class Document:
    root: Node = None
    values: dict = field(default_factory=dict)   # id -> [(number, label)]
    phrases: list = field(default_factory=list)  # (id, English text) the payload looks up
    # The <settings-entry>; a <splash> has none.
    after: str = ""
    host: str = ""   # another plugin's menu the root's row goes into, not Settings
    open: str = ""
    hover: str = ""  # the hover preview's handler (default: the root's refresh)
    skip_preview: bool = True

    @property
    def actions(self):
        return [node for node in self.root.walk() if node.kind == "action"]


class _Reader:
    def __init__(self, path, substitutions, builds):
        self.path, self.substitutions, self.builds = path, substitutions, builds
        self.document = Document()
        self.names = set()

    def fail(self, message):
        raise ValueError(f"{self.path}: {message}")

    def flag(self, element, name):
        text = element.get(name, "false")
        if text not in ("true", "false"):
            self.fail(f"<{element.tag}>: {name} is \"true\" or \"false\", not {text!r}")
        return text == "true"

    def children(self, element, tags):
        """The elements in `element` this build has."""
        for child in element:
            if child.tag not in tags:
                self.fail(f"no <{child.tag}> in <{element.tag}>")
            if all(mark in self.builds for mark in MARKS if self.flag(child, mark)):
                yield child

    def attributes(self, element):
        """What it carries, by our names: `id` as `name`, hyphens as underscores."""
        spec = ELEMENTS[element.tag]
        needs, flags = spec.needs.split(), spec.flags.split()
        given = {key for key in element.keys() if key not in MARKS}
        wrong = given.symmetric_difference(needs) - {*spec.takes.split(), *flags}
        if wrong:
            self.fail(f"<{element.tag} id={element.get('id')!r}>: "
                      f"missing or unknown: {', '.join(sorted(wrong))}")
        found = {key: element.get(key) for key in given.difference(flags)}
        found.update((key, self.flag(element, key)) for key in flags)
        if "id" in found:
            found["name"] = name = found.pop("id")
            if name.upper() in self.names:
                self.fail(f"two elements are called {name}")
            self.names.add(name.upper())
        return {key.replace("-", "_"): value for key, value in found.items()}

    def node(self, element, panel=()):
        """`panel`: the right panel of the menu it is in, which a menu shows
        too unless it has its own."""
        about = self.attributes(element)
        icon, shown = about.pop("icon", None), about.pop("icon_value", None)
        node = Node(element.tag, **about)
        if element.tag in STYLES:
            node.style = node.style or STYLES[element.tag][0]
            if node.style not in STYLES[element.tag]:
                self.fail(f"{node.name}: no {element.tag} style {node.style!r}")
        if icon:
            own_value = node.name if node.kind == "toggle" else ""
            node.panel = (self.path.parent / icon, node.title, own_value if shown is None else shown)
        elif shown is not None:
            self.fail(f"{node.name}: icon-value needs icon")
        elif node.kind == "menu":
            node.panel = panel
        if node.kind == "text":
            node.text = (self.path.parent / node.file).read_text()
            for key, value in self.substitutions.items():
                node.text = node.text.replace("{%s}" % key, value)
        if node.values and node.values not in self.document.values:
            self.fail(f"{node.name}: no <values id={node.values!r}> before it")
        if node.refresh_per_row and not node.refresh:
            self.fail(f"{node.name}: refresh-per-row needs refresh")
        if bool(node.hold) != bool(node.hold_opens):
            self.fail(f"{node.name}: hold and hold-opens go together")
        inside = ELEMENTS[element.tag].holds.split()
        node.items = [self.node(child, node.panel) for child in self.children(element, inside)]
        if inside and not node.items:
            self.fail(f"{node.name} is empty")
        return node

    def entry(self, element):
        about, root = self.attributes(element), self.document.root
        if ("after" in about) == ("in" in about):
            self.fail("<settings-entry> takes `after` or `in`")
        if about["menu"] != root.name:
            self.fail(f"the <settings-entry> is {about['menu']}'s, not {root.name}'s")
        self.document.after, self.document.host = about.get("after", ""), about.get("in", "")
        self.document.open, self.document.hover = about.get("open", ""), about.get("hover", "")
        self.document.skip_preview = about["skip_preview"] or bool(self.document.host)
        if not self.document.skip_preview and not root.panel:
            self.fail(f"resting on {root.name}'s row shows its right panel, which needs an icon; "
                      "else skip-preview=\"true\"")

    def read(self):
        tree = ET.parse(self.path).getroot()
        if tree.tag != "ui":
            self.fail("not a <ui> file")
        roots, entries = [], []
        for element in self.children(tree, ("values", "phrase", "settings-entry", *ROOTS)):
            if element.tag == "values":
                states = self.attributes(element)["name"]
                pairs = map(self.attributes, self.children(element, ("value",)))
                self.document.values[states] = [(int(v["number"], 0), v["label"]) for v in pairs]
            elif element.tag == "phrase":
                # Shown at runtime through Resource_GetString, so it follows
                # the language as the labels do (<ui>.l10n).
                phrase = self.attributes(element)
                self.document.phrases.append((phrase["name"], phrase["text"]))
            elif element.tag == "settings-entry":
                entries.append(element)
            else:
                roots.append(self.node(element))
        if len(roots) != 1:
            self.fail(f"one menu or page per file, not {len(roots)}")
        self.document.root = roots[0]
        if len(entries) != (roots[0].kind != "splash"):
            self.fail(f"a <{roots[0].kind}> with {len(entries)} <settings-entry>")
        for element in entries:
            self.entry(element)
        return self.document


def parse(path, substitutions, debug=False, ble=False, video=False):
    """The file as this build has it: with what is marked debug (build.py
    --debug), ble (the ble profile) and video (1.3), or else classic."""
    marks = {"debug": debug, "ble": ble, "video": video, "classic": not video}
    return _Reader(path, substitutions, {mark for mark, on in marks.items() if on}).read()
