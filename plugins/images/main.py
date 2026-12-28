"""Pictures, to be looked at, in a pybenchide tab.

pybenchide reads PNG, JPEG and GIF itself. An SVG is drawn here by resvg, and
again with more dots when it is zoomed in on.
"""
import gzip
import os
import pathlib
import re
import threading

import resvg_py

from pybenchide_plugin import Plugin, button, column, image, label, row

from shown import Drawn, png_size, scale_for, stamp, watch, worth_drawing_again

plugin = Plugin()

KINDS = {".png", ".jpg", ".jpeg", ".gif", ".svg", ".svgz"}
VECTORS = {".svg", ".svgz"}
UNITS = {"": 1, "px": 1, "pt": 4 / 3, "pc": 16, "mm": 96 / 25.4, "cm": 96 / 2.54, "in": 96}


@plugin.on_start
def start(ctx):
    ctx.lock = threading.RLock()  # what is shown, which the watcher changes too
    ctx.path = ctx.stamp = ctx.svg = None
    ctx.dots, ctx.zoom = 2.0, None  # until the tab says
    ctx.note = ctx.about = ""
    ctx.drawn = Drawn()
    ctx.show(column(
        row(button("open", "Open\u2026"), button("previous", "Previous"), button("next", "Next"),
            button("fit", "Fit"), button("actual", "100%"), label("", id="where")),
        image("picture", text="Choose Open, or right-click a picture in the project tree "
                              "and choose Open in Images.")))
    for b in ("previous", "next", "fit", "actual"):
        ctx.update(b, enabled=False)
    watch(ctx, lambda: load(ctx))


@plugin.on_stop
def stop(ctx):
    ctx.drawn.close()


@plugin.on_open
def show(ctx, path):
    path = pathlib.Path(os.path.abspath(path))
    with ctx.lock:
        if not path.is_file():
            raise ValueError(f"There is no file {path}")
        before = ctx.path, ctx.stamp, ctx.svg
        ctx.path, ctx.stamp = path, stamp(path)
        ctx.zoom = None
        try:
            load(ctx, zoom="fit")
        except Exception:
            ctx.path, ctx.stamp, ctx.svg = before
            raise
        ctx.title(path.name)
        ctx.update("where", text=str(path.parent))
        for b in ("fit", "actual"):
            ctx.update(b, enabled=True)
        several = len(beside(path)) > 1
        for b in ("previous", "next"):
            ctx.update(b, enabled=several)


@plugin.on("open", "click")
def open_clicked(ctx, event):
    path = ctx.pick_file("Open a Picture")
    if path is not None:
        show(ctx, path)


# --- one file ---

class Svg:
    def __init__(self, path):
        data = path.read_bytes()
        if data[:2] == b"\x1f\x8b":
            data = gzip.decompress(data)
        self.path = path
        # The tag of the outermost one, for a guess at its size before it is drawn.
        found = re.search(rb"<svg\b[^>]*>", data[:200_000], re.S)
        self.guess = guess_size(found.group().decode("utf-8", "replace") if found else "")
        # resvg has no HTML, and leaves out what is written in it.
        self.has_html = re.search(rb"<(\w+:)?foreignObject\b", data) is not None
        self.scale, self.size = 0, self.guess

    def draw(self, dots):
        scale = scale_for(self.size, dots)
        png = resvg_py.svg_to_bytes(svg_path=str(self.path), zoom=scale,
                                    resources_dir=str(self.path.parent))
        width, height = png_size(png)
        self.scale, self.size = scale, (width / scale, height / scale)
        return png


def guess_size(tag):
    def attribute(name):
        m = re.search(rf"\s{name}\s*=\s*[\"']([^\"']*)", tag)
        return m.group(1).strip() if m else ""

    def length(text):
        m = re.fullmatch(r"([\d.]+)\s*([a-z]*)", text)
        try:
            return float(m.group(1)) * UNITS[m.group(2)] if m else None
        except (KeyError, ValueError):
            return None

    box = re.split(r"[\s,]+", attribute("viewBox"))
    try:
        box = [float(n) for n in box]
    except ValueError:
        box = []
    wide, high = box[2:4] if len(box) == 4 and min(box[2:]) > 0 else (None, None)
    width, height = length(attribute("width")), length(attribute("height"))
    if wide and width and not height:
        height = width * high / wide
    elif wide and height and not width:
        width = height * wide / high
    return width or wide or 100, height or high or 100


def load(ctx, **zoom):
    """Shows the file at ctx.path. Without a `zoom` the place in it is kept."""
    path = ctx.path
    kind, size = path.suffix.lower(), os.path.getsize(path)
    ctx.about = f"{kind[1:].upper()}, {readable(size)}"
    ctx.note, ctx.svg = "", None
    if kind in VECTORS:
        try:
            ctx.svg = Svg(path)
            draw(ctx, **zoom)
        except (ValueError, OSError) as e:
            raise ValueError(f"{path.name} can't be drawn: {e}") from None
        if ctx.svg.has_html:
            ctx.note = "it has text in HTML (foreignObject), which is not drawn"
    else:
        ctx.update("picture", path=str(path), size=None, **zoom)
    say(ctx)


def draw(ctx, **zoom):
    png = ctx.svg.draw(ctx.dots)
    ctx.update("picture", path=ctx.drawn.put(png), size=list(ctx.svg.size), **zoom)


def readable(size):
    for unit in ("bytes", "KB", "MB"):
        if size < 1024 or unit == "MB":
            return f"{size:.0f} {unit}" if unit != "MB" else f"{size:.1f} MB"
        size /= 1024


def say(ctx):
    parts = [ctx.about]
    if ctx.svg:
        parts.insert(0, "{:.0f} \u00d7 {:.0f}".format(*ctx.svg.size))
    if ctx.zoom:
        parts.append(f"{ctx.zoom * 100:.0f}%")
    if ctx.note:
        parts.append(ctx.note)
    ctx.status(" \u00b7 ".join(parts))


# --- looking closer ---

@plugin.on("picture", "zoom")
def zoomed(ctx, event):
    with ctx.lock:
        ctx.dots, ctx.zoom = event.dots, event.zoom
        if ctx.path is None:
            return
        if ctx.svg and worth_drawing_again(ctx.svg.size, ctx.svg.scale, ctx.dots):
            draw(ctx)
        say(ctx)


@plugin.on("fit", "click")
def fit(ctx, event):
    ctx.update("picture", zoom="fit")


@plugin.on("actual", "click")
def actual(ctx, event):
    ctx.update("picture", zoom=1)


# --- the others in its folder ---

def beside(path):
    """The pictures in its folder, 2 before 10."""
    try:
        names = [n for n in os.listdir(path.parent)
                 if os.path.splitext(n)[1].lower() in KINDS and not n.startswith(".")]
    except OSError as e:
        print(f"{path.parent} was not read: {e!r}")
        return [path]
    names = sorted(set(names) | {path.name},
                   key=lambda n: [(0, int(p), "") if p.isdecimal() else (1, 0, p)
                                  for p in re.split(r"(\d+)", n.lower()) if p])
    return [path.parent / n for n in names]


def step(ctx, by):
    with ctx.lock:
        if ctx.path is None:
            return
        there = beside(ctx.path)
        show(ctx, there[(there.index(ctx.path) + by) % len(there)])


@plugin.on("previous", "click")
def previous(ctx, event):
    step(ctx, -1)


@plugin.on("next", "click")
def following(ctx, event):
    step(ctx, 1)


plugin.run()
