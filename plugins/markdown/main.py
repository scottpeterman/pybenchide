"""Markdown, to be read, in a pybenchide tab: MOPView as a plugin.

Editing is the editor's: Edit opens the file there, and what is saved shows
here a second later, at the same place.
"""
import json
import os
import pathlib
import threading
import time
import traceback
import urllib.parse
import urllib.request
import webbrowser

from pybenchide_plugin import (Plugin, RpcError, button, column, document, label, node, row,
                               split, tree)

import blocks

plugin = Plugin()

SUFFIXES = {".md", ".markdown", ".mdown", ".mkd", ".mdwn"}
PICTURES = {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".svg", ".ico"}
LARGEST = 2 * 1024 * 1024
RECENT, PROJECT = "recent", "project"
RECENTS, LISTED = 12, 300
SKIPPED = {"node_modules", "venv", "env", "__pycache__", "site-packages", "build", "dist"}
EDIT_HERE, REFRESH, FORGET = "Edit Here", "Refresh", "Remove from Recent"
WELCOME = [
    {"type": "heading", "level": 1, "text": ["Markdown"], "anchor": "top"},
    {"type": "paragraph", "text": [
        "Choose ", {"text": "Open", "bold": True}, ", or a file on the left. From the project tree "
        "or a file's tab, right-click and choose ", {"text": "Open in Markdown", "bold": True}, "."]},
    {"type": "paragraph", "text": [
        "To have a double click in the project tree open Markdown here, set ",
        {"text": "*.md", "code": True}, " in Settings \u2192 File Types."]}]


# --- the tab ---

@plugin.on_start
def start(ctx):
    ctx.lock = threading.RLock()  # what is shown, which the watcher changes too
    ctx.path = ctx.stamp = ctx.page = None
    ctx.ticked = {}
    ctx.back = []
    ctx.contents_shown = True
    ctx.recent = read_recent(ctx)
    ctx.show(column(
        row(button("open", "Open\u2026"), button("back", "Back"), button("edit", "Edit"),
            button("contents_shown", "Hide Contents"), label("", id="where")),
        split(split(tree("contents"), tree("files"), direction="vertical", sizes=[3, 2], id="pane"),
              document("doc", WELCOME), sizes=[1, 4])))
    ctx.update("back", enabled=False)
    ctx.update("edit", enabled=False)
    threading.Thread(target=watch, args=(ctx,), daemon=True, name="watch").start()


@plugin.on_open
def opened(ctx, path):
    show(ctx, path)


@plugin.on("open", "click")
def open_clicked(ctx, event):
    path = ctx.pick_file("Open a Markdown File")
    if path is not None:
        show(ctx, path)


@plugin.on("back", "click")
def back(ctx, event):
    with ctx.lock:
        if ctx.back:
            show(ctx, ctx.back.pop(), going_back=True)


@plugin.on("edit", "click")
def edit(ctx, event):
    if ctx.path:
        ctx.open_file(ctx.path)


@plugin.on("contents_shown", "click")
def toggle(ctx, event):
    ctx.contents_shown = not ctx.contents_shown
    ctx.update("pane", visible=ctx.contents_shown)
    ctx.update("contents_shown", text="Hide Contents" if ctx.contents_shown else "Contents")


# --- a file ---

def stamp(path):
    s = os.stat(path)
    return s.st_mtime_ns, s.st_size


def read(path):
    if os.path.getsize(path) > LARGEST:
        raise ValueError(f"{path.name} is over 2 MB. Open it in the editor instead.")
    data = path.read_bytes()
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16", "replace")
    if b"\0" in data[:8192]:
        raise ValueError(f"{path.name} is not a text file")
    return data.decode("utf-8-sig", "replace")


def show(ctx, path, anchor="", going_back=False):
    path = pathlib.Path(os.path.abspath(path))
    with ctx.lock:
        try:
            seen = stamp(path)
            text = read(path)
        except FileNotFoundError:
            raise ValueError(f"There is no file {path}") from None
        page = blocks.parse(text, lambda src: picture(path, src))
        if ctx.path and ctx.path != path and not going_back:
            ctx.back.append(ctx.path)
            del ctx.back[:-50]
        ctx.path, ctx.stamp, ctx.page, ctx.ticked = path, seen, page, {}
        ctx.update("doc", blocks=page.blocks, scroll=anchor)
        ctx.title(path.name)
        ctx.update("where", text=str(path.parent))
        ctx.update("back", enabled=bool(ctx.back))
        ctx.update("edit", enabled=True)
        ctx.status("")
        ctx.refresh("contents")
        remember(ctx, path)


def again(ctx):
    """The same file, after it has changed. The place in it is kept, and so are
    the ticks of items that still say what they said."""
    text = read(ctx.path)
    before, ticked = ctx.page, {}
    new = blocks.parse(text, lambda src: picture(ctx.path, src))
    left = list(enumerate(new.tasks))
    for number, on in ctx.ticked.items():
        said = before.tasks[number]
        nth = before.tasks[:number].count(said)
        same = [i for i, t in left if t == said]
        if nth < len(same):
            ticked[same[nth]] = on
    ctx.ticked = ticked
    ctx.page = blocks.parse(text, lambda src: picture(ctx.path, src), ticked) if ticked else new
    ctx.update("doc", blocks=ctx.page.blocks)
    if ctx.page.headings != before.headings:
        ctx.refresh("contents")
    ctx.status(f"Read again at {time.strftime('%H:%M:%S')}")


def watch(ctx):
    while True:
        time.sleep(1)
        try:
            with ctx.lock:
                if ctx.path is None:
                    continue
                now = stamp(ctx.path)
                if now != ctx.stamp:
                    ctx.stamp = now
                    again(ctx)
        except RpcError:
            return  # the tab is closing
        except FileNotFoundError:
            pass  # being replaced, or gone: what was read stays
        except Exception as e:
            traceback.print_exc()
            ctx.status(str(e), error=True)


@plugin.on("doc", "check")
def check(ctx, event):
    """Ticks are for working through a list. The file is not changed."""
    with ctx.lock:
        if ctx.page is None or not 0 <= event.item < len(ctx.page.tasks):
            return
        ctx.ticked[event.item] = event.checked
        tick(ctx.page.blocks, event.item, event.checked)
        ctx.update("doc", blocks=ctx.page.blocks)


def tick(all_of, number, on):
    for b in all_of:
        for item in b.get("items", ()):
            if item.get("item") == number:
                item["checked"] = on
            tick(item["blocks"], number, on)
        tick(b.get("blocks", ()), number, on)


# --- where links and pictures lead ---

def local(base, address):
    """(path, anchor) of an address that is a file here, or None."""
    if address.startswith(("//", "\\")):  # another machine's
        return None
    parts = urllib.parse.urlsplit(address)
    if parts.scheme == "file":
        if parts.netloc not in ("", "localhost"):
            return None
        path = urllib.request.url2pathname(parts.path)
    elif parts.scheme and len(parts.scheme) > 1:  # one letter is a drive
        return None
    else:
        path, _, _ = address.partition("#")
        path = urllib.parse.unquote(path.partition("?")[0])
    path = os.path.normpath(os.path.join(base.parent, path))
    if path.startswith(("//", "\\\\")) and not str(base).startswith(("//", "\\\\")):
        return None
    return pathlib.Path(path), urllib.parse.unquote(parts.fragment)


def picture(base, address):
    found = local(base, address)
    if found and found[0].suffix.lower() in PICTURES and found[0].is_file():
        return str(found[0])
    return None


@plugin.on("doc", "link")
def link(ctx, event):
    address = event.href.strip()
    scheme = urllib.parse.urlsplit(address).scheme.lower()
    if address.startswith("//"):
        address, scheme = "https:" + address, "https"
    if scheme in ("http", "https", "mailto"):
        if not webbrowser.open(address):
            raise ValueError(f"No browser opened {address}")
        return
    found = local(ctx.path, address) if ctx.path else None
    if found is None:
        raise ValueError(f"Not opened: {address}")
    path, anchor = found
    if path.is_dir():
        raise ValueError(f"{path} is a folder")
    if not path.is_file():
        raise ValueError(f"There is no file {path}")
    if path.suffix.lower() in SUFFIXES:
        show(ctx, path, anchor)
    else:
        ctx.open_file(path)


# --- contents ---

@plugin.children("contents")
def contents(ctx, key):
    """A heading holds the ones below it that are smaller."""
    with ctx.lock:
        heads = ctx.page.headings if ctx.page else []
    heads = [h for h in heads if h.level <= 3]
    at, level = 0, 0
    if key is not None:
        at = next((i + 1 for i, h in enumerate(heads) if h.anchor == key), len(heads))
        level = heads[at - 1].level if at else 0
    out, top = [], None
    for i in range(at, len(heads)):
        h = heads[i]
        if h.level <= level:
            break
        if top is None or h.level <= top:
            top = h.level
            leaf = i + 1 >= len(heads) or heads[i + 1].level <= h.level
            out.append(node(h.anchor, h.text, leaf=leaf, menu=[EDIT_HERE], open=True))
    return out


@plugin.on("contents", "select")
def go_to(ctx, event):
    ctx.update("doc", scroll=event.node)


@plugin.on("contents", "activate")
def go_again(ctx, event):
    ctx.update("doc", scroll=event.node)


@plugin.on("contents", "menu")
def contents_menu(ctx, event):
    for h in ctx.page.headings if ctx.page else ():
        if h.anchor == event.node:
            ctx.open_file(ctx.path, line=h.line)


# --- files ---

def read_recent(ctx):
    try:
        got = json.loads((ctx.data_dir / "recent.json").read_text(encoding="utf-8"))
        return [p for p in got if isinstance(p, str)][:RECENTS]
    except FileNotFoundError:
        return []
    except (OSError, ValueError, TypeError) as e:
        print(f"recent.json was not read: {e!r}")
        return []


def save_recent(ctx):
    path = ctx.data_dir / "recent.json"
    part = ctx.data_dir / f"recent.json.{os.getpid()}.part"
    try:
        part.write_text(json.dumps(ctx.recent, indent=2), encoding="utf-8")
        os.replace(part, path)
    except OSError as e:  # not worth failing to show a file for
        print(f"recent.json was not written: {e!r}")


def remember(ctx, path):
    if ctx.recent[:1] == [str(path)]:
        return
    ctx.recent = ([str(path)] + [p for p in ctx.recent if p != str(path)])[:RECENTS]
    save_recent(ctx)
    ctx.refresh("files")


def in_project(top):
    """[path, relative to the project], those nearest the top first."""
    found = []
    for folder, folders, names in os.walk(top):
        folders[:] = sorted(f for f in folders if f not in SKIPPED and not f.startswith(".")
                            and not os.path.exists(os.path.join(folder, f, "pyvenv.cfg")))
        found += [os.path.relpath(os.path.join(folder, n), top) for n in names
                  if os.path.splitext(n)[1].lower() in SUFFIXES]
        if len(found) >= LISTED:
            break
    return sorted(found, key=lambda p: (p.count(os.sep), p.lower()))[:LISTED]


@plugin.children("files")
def files(ctx, key):
    if key is None:
        out = [node(RECENT, "Recent", open=True)] if ctx.recent else []
        if ctx.project_dir:
            out.append(node(PROJECT, ctx.project_dir.name, menu=[REFRESH], open=True))
        return out
    if key == RECENT:
        return [node([RECENT, p], os.path.basename(p), leaf=True, menu=[FORGET]) for p in ctx.recent]
    return [node([PROJECT, str(ctx.project_dir / p)], p, leaf=True)
            for p in in_project(ctx.project_dir)]


@plugin.on("files", "activate")
def file_activated(ctx, event):
    if isinstance(event.node, list):
        show(ctx, event.node[1])


@plugin.on("files", "menu")
def files_menu(ctx, event):
    if event.item == REFRESH:
        ctx.refresh("files", PROJECT)
    elif event.item == FORGET:
        ctx.recent = [p for p in ctx.recent if p != event.node[1]]
        save_recent(ctx)
        ctx.refresh("files")


plugin.run()
