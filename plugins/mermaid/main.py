"""Mermaid diagrams, to be looked at, in a pybenchide tab.

naiad draws them, a port of Mermaid to Rust: no browser, no JavaScript and
nothing sent anywhere. Editing is the editor's, and what is saved shows here a
second later. While what is saved can't be drawn, the last picture stays.
"""
import os
import pathlib
import threading
import time

import naiad

from pybenchide_plugin import Plugin, button, column, image, label, node, row, split, tree

import diagrams
from shown import Drawn, png_size, scale_for, stamp, watch, worth_drawing_again

plugin = Plugin()

LARGEST = 2 * 1024 * 1024
PAPER = {False: "#ffffff", True: "#1d1f21"}
EDIT_HERE = "Edit Here"


@plugin.on_start
def start(ctx):
    ctx.lock = threading.RLock()  # what is shown, which the watcher changes too
    ctx.path = ctx.stamp = None
    ctx.found, ctx.at = [], 0
    ctx.size, ctx.scale = None, 0  # of the picture that is shown; None if there is none
    ctx.dots, ctx.zoom = 2.0, None  # until the tab says
    ctx.wrong = None  # the line of the file that can't be drawn
    ctx.drawn = Drawn()
    ctx.show(column(
        row(button("open", "Open\u2026"), button("edit", "Edit"), button("fit", "Fit"),
            button("actual", "100%"), button("export", "Export\u2026"), label("", id="where")),
        split(tree("list"), image("picture", text="Choose Open, or right-click a .mmd or Markdown "
                                                  "file and choose Open in Mermaid."),
              sizes=[1, 4])))
    ctx.update("list", visible=False)
    for b in ("edit", "fit", "actual", "export"):
        ctx.update(b, enabled=False)
    watch(ctx, lambda: again(ctx))


@plugin.on_stop
def stop(ctx):
    ctx.drawn.close()


@plugin.on("open", "click")
def open_clicked(ctx, event):
    path = ctx.pick_file("Open a Mermaid or Markdown File")
    if path is not None:
        show(ctx, path)


# --- a file ---

def read(path):
    if os.path.getsize(path) > LARGEST:
        raise ValueError(f"{path.name} is over 2 MB")
    data = path.read_bytes()
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16", "replace")
    if b"\0" in data[:8192]:
        raise ValueError(f"{path.name} is not a text file")
    return data.decode("utf-8-sig", "replace").replace("\r\n", "\n")


@plugin.on_open
def show(ctx, path):
    path = pathlib.Path(os.path.abspath(path))
    with ctx.lock:
        try:
            seen, text = stamp(path), read(path)
        except FileNotFoundError:
            raise ValueError(f"There is no file {path}") from None
        ctx.path, ctx.stamp = path, seen
        ctx.found, ctx.at = diagrams.find(text, path.suffix), 0
        ctx.title(path.name)
        ctx.update("where", text=str(path.parent))
        ctx.update("edit", enabled=True)
        listed(ctx)
        clear(ctx)
        draw(ctx, zoom="fit")


def again(ctx):
    """The same file, after it has changed: the same diagram, and place in it."""
    ctx.found = diagrams.find(read(ctx.path), ctx.path.suffix)
    ctx.at = max(0, min(ctx.at, len(ctx.found) - 1))
    listed(ctx)
    if draw(ctx):
        say(ctx, f"Read again at {time.strftime('%H:%M:%S')}")


def listed(ctx):
    ctx.update("list", visible=len(ctx.found) > 1)
    ctx.refresh("list")


def clear(ctx):
    ctx.size, ctx.scale, ctx.zoom = None, 0, None
    ctx.update("picture", path="", text="")
    for b in ("fit", "actual", "export"):
        ctx.update(b, enabled=False)


# --- a diagram ---

def png(ctx, source, scale):
    return naiad.render_image(source, "png", {
        "theme": "dark" if ctx.dark else "default",
        "raster": {"scale": scale, "background": PAPER[bool(ctx.dark)]}})


def draw(ctx, **zoom):
    """Shows the diagram at ctx.at, or says why it can't. Without a `zoom` the
    place in the picture is kept. True if it was drawn."""
    ctx.wrong = None
    if not ctx.found:
        clear(ctx)
        ctx.update("picture", text=f"{ctx.path.name} has no Mermaid diagrams.")
        ctx.status("")
        return False
    it = ctx.found[ctx.at]
    try:
        size = png_size(png(ctx, it.source, 1))
        scale = scale_for(size, ctx.dots)
        made = png(ctx, it.source, scale)
    except naiad.NaiadError as e:
        ctx.wrong, why = explain(it, e)
        if ctx.size is None:
            ctx.update("picture", text=why)
        ctx.status(why if ctx.size is None else f"{why}  (showing the last one that could be drawn)",
                   error=True)
        return False
    ctx.size, ctx.scale = size, scale
    ctx.update("picture", path=ctx.drawn.put(made), size=list(size), **zoom)
    for b in ("fit", "actual", "export"):
        ctx.update(b, enabled=True)
    say(ctx)
    return True


def explain(it, error):
    """(line of the file, what to say)"""
    said = str(error)
    for d in getattr(error, "diagnostics", None) or ():
        if d.get("severity") == "error" and d.get("range"):
            # Where the line that it stopped at begins: a missing end is found
            # at the line break, which is that line's still.
            at = min(d["range"]["start"], len(it.source))
            line = it.line + it.source.count("\n", 0, at)
            return line, f"Line {line}: {d['message']}"
    return it.line, f"Line {it.line}: {said}"


def say(ctx, also=""):
    it = ctx.found[ctx.at]
    parts = [diagrams.kind(it.source), "{} \u00d7 {}".format(*ctx.size)]
    if ctx.zoom:
        parts.append(f"{ctx.zoom * 100:.0f}%")
    if also:
        parts.append(also)
    ctx.status(" \u00b7 ".join(parts))


@plugin.on_appearance
def appearance(ctx):
    with ctx.lock:
        if ctx.found:
            draw(ctx)


@plugin.on("picture", "zoom")
def zoomed(ctx, event):
    with ctx.lock:
        ctx.dots, ctx.zoom = event.dots, event.zoom
        if ctx.size is None or ctx.wrong is not None:
            return
        if worth_drawing_again(ctx.size, ctx.scale, ctx.dots):
            draw(ctx)
        else:
            say(ctx)


@plugin.on("fit", "click")
def fit(ctx, event):
    ctx.update("picture", zoom="fit")


@plugin.on("actual", "click")
def actual(ctx, event):
    ctx.update("picture", zoom=1)


@plugin.on("edit", "click")
def edit(ctx, event):
    with ctx.lock:
        if ctx.path is None:
            return
        line = ctx.wrong or (ctx.found[ctx.at].line if ctx.found else 1)
        path = ctx.path
    ctx.open_file(path, line=line)


# --- a file's diagrams ---

@plugin.children("list")
def in_file(ctx, key):
    with ctx.lock:
        return [node(i, f"{i + 1}  {d.heading or diagrams.kind(d.source)}", leaf=True, menu=[EDIT_HERE])
                for i, d in enumerate(ctx.found)] if len(ctx.found) > 1 else []


@plugin.on("list", "select")
def choose(ctx, event):
    with ctx.lock:
        if isinstance(event.node, int) and event.node < len(ctx.found) and event.node != ctx.at:
            ctx.at = event.node
            clear(ctx)
            draw(ctx, zoom="fit")


@plugin.on("list", "menu")
def list_menu(ctx, event):
    with ctx.lock:
        if event.node >= len(ctx.found):
            return
        path, line = ctx.path, ctx.found[event.node].line
    ctx.open_file(path, line=line)


# --- to a file ---

@plugin.on("export", "click")
def export(ctx, event):
    """For a page or a document, so always on white and in the light colours."""
    with ctx.lock:
        if not ctx.found:
            return
        source = ctx.found[ctx.at].source
    path = ctx.pick_file("Export as .svg or .png", save=True)
    if path is None:
        return
    path = pathlib.Path(path)
    if not path.suffix:
        path = path.with_name(path.name + ".svg")
        if path.exists() and not ctx.confirm(f"{path} is there already. Replace it?", ok="Replace"):
            return
    kind = path.suffix.lower()
    try:
        if kind == ".svg":
            # With its colours written out, for what isn't a browser.
            data = naiad.render(source, {"theme": "default"}, flat=True).encode("utf-8")
        elif kind == ".png":
            size = png_size(naiad.render_image(source, "png"))
            data = naiad.render_image(source, "png", {"theme": "default",
                                                      "raster": {"scale": scale_for(size, 2)}})
        else:
            raise ValueError(f"Export writes .svg and .png, not {kind}")
    except naiad.NaiadError as e:
        raise ValueError(f"Not exported: {e}") from None
    part = path.with_name(path.name + ".part")
    try:
        part.write_bytes(data)
        os.replace(part, path)
    finally:
        part.unlink(missing_ok=True)
    ctx.status(f"Exported to {path}")


plugin.run()
