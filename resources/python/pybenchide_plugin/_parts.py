"""What a plugin's screen is made of. Each function returns a plain dict."""

_FIELD_KINDS = ("text", "password", "number", "choice", "check", "file")


def _part(kind, ident, **props):
    part = {"type": kind}
    if ident is not None:
        part["id"] = ident
    part.update((k, v) for k, v in props.items() if v is not None)
    return part


def row(*children, id=None):
    return _part("row", id, children=list(children))


def column(*children, id=None):
    return _part("column", id, children=list(children))


def split(*children, direction="horizontal", sizes=None, id=None):
    """Parts with a handle to drag between them. `sizes` are proportions."""
    if direction not in ("horizontal", "vertical"):
        raise ValueError(f"split direction {direction!r}: horizontal or vertical")
    if sizes is not None and len(sizes) != len(children):
        raise ValueError(f"split has {len(children)} children and {len(sizes)} sizes")
    return _part("split", id, direction=direction, sizes=sizes, children=list(children))


def label(text, id=None):
    return _part("label", id, text=text)


def button(id, text, runs=None):
    """`runs` names an editor: a click is then that editor's `run` event."""
    return _part("button", id, text=text, runs=runs)


def field(name, label=None, kind="text", value=None, choices=None):
    """One line of a form. `choices` is for kind="choice"."""
    if kind not in _FIELD_KINDS:
        raise ValueError(f"field kind {kind!r}: one of {', '.join(_FIELD_KINDS)}")
    if (kind == "choice") != (choices is not None):
        raise ValueError(f"field {name!r}: choices go with kind='choice'")
    out = {"name": name, "label": name if label is None else label, "kind": kind}
    if value is not None:
        out["value"] = value
    if choices is not None:
        out["choices"] = list(choices)
    return out


def form(id, *fields, submit="OK"):
    """Fields and a button. Its `submit` event has event.values, by name."""
    return _part("form", id, fields=list(fields), submit=submit)


def tree(id):
    """Filled by the function given to @plugin.children(id)."""
    return _part("tree", id)


def node(key, text=None, leaf=False, menu=None, open=False):
    """One line of a tree. `key` comes back in events and names it to you.
    `open` opens it when it is first shown."""
    out = {"key": key, "text": str(key) if text is None else text, "leaf": leaf}
    if menu:
        out["menu"] = list(menu)
    if open:
        out["open"] = True
    return out


def table(id, menu=None):
    """Filled through ctx.table(id)."""
    return _part("table", id, menu=list(menu) if menu else None)


def editor(id, language=None, text=None):
    return _part("editor", id, language=language, text=text)


def terminal(id):
    """A terminal. Write to it with ctx.terminal(id); what is typed goes to the
    function given to @plugin.on_input(id)."""
    return _part("terminal", id)


def document(id, blocks=None):
    """Formatted text to read: a list of blocks, which docs/PLUGINS.md has.
    ctx.update(id, blocks=...) shows others, and stays at the place being read;
    scroll="" goes to the top, and scroll="name" to the heading with that anchor."""
    return _part("document", id, blocks=blocks)


def image(id, path=None, size=None, zoom="fit", text=None):
    """A picture that can be zoomed and dragged. `path` is a file on this
    machine. `size`, (width, height), is what it is at 100%, for one that was
    drawn with more dots than that; it goes with the path, each time. `zoom` is
    "fit" or a number, and `text` is shown while there is no picture. Without a
    new `zoom`, ctx.update(id, path=...) stays at the place being looked at."""
    return _part("image", id, path=None if path is None else str(path),
                 size=None if size is None else list(size), zoom=zoom, text=text)


def check_screen(part):
    """Raises ValueError for two parts with one id."""
    seen = set()

    def walk(p):
        ident = p.get("id")
        if ident is not None:
            if ident in seen:
                raise ValueError(f"two parts have the id {ident!r}")
            seen.add(ident)
        for child in p.get("children", ()):
            walk(child)

    walk(part)
