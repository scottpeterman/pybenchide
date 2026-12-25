"""SFTP: files here and files there, in a pybenchide tab. One connection each.

Connecting is the SSH plugin's, from the same files: algorithms, connection,
hostkeys, prompter and sessions are copies of plugins/ssh's, because a plugin
that is added has to hold all of its own. tests/python/test_sftp_plugin.py
fails when they differ. Sessions are made there too: without a file of its own
this uses the SSH plugin's, and its Defaults.

Two SFTP channels on the one connection, where the server allows it: paramiko's
client is for one thread at a time, and folders can be opened during a copy.
"""
import contextlib
import dataclasses
import fnmatch
import json
import os
import pathlib
import posixpath
import stat
import threading
import time
import traceback

import paramiko
from paramiko.ssh_exception import SSHException

from pybenchide_plugin import (Plugin, RpcError, button, column, field, form, label, node, row,
                               split, terminal, tree)

import hostkeys
import sessions
import transfer
from connection import CONNECT_TIMEOUT, PASSWORD, Closed, Connection, Refused, settle
from prompter import Prompter, clean

plugin = Plugin()

CONNECT, WITH_PASSWORD, WITH_LEGACY, FORGET = (
    "Connect", "Connect with Password", "Connect with Legacy Ciphers", "Forget Host Key")
UPLOAD, DOWNLOAD, OPEN_HERE, REFRESH = "Upload", "Download", "Open Here", "Refresh"
KEY_FIRST = "Key, then password"
SILENCE = 120  # seconds without an answer: a slow flash may take its time to close a file
SHOWN = 20     # failures listed in the terminal; the log has them all


class Lane:
    """An SFTP channel, for one thread at a time."""

    def __init__(self, sftp):
        self.sftp, self.lock = sftp, threading.Lock()


def open_sftp(transport, host):
    try:
        channel = transport.open_session(timeout=CONNECT_TIMEOUT)
        channel.settimeout(CONNECT_TIMEOUT)
        channel.invoke_subsystem("sftp")
        sftp = paramiko.SFTPClient(channel)
        channel.settimeout(SILENCE)
        return sftp
    except (SSHException, EOFError, OSError) as e:
        print(f"{host}: no SFTP channel: {e!r}")
        raise Refused(f"{host} let you in, but has no SFTP to offer") from e


class Session:
    """A connection from the double click to its end, on its own thread."""

    def __init__(self, ctx, target, folder=None):
        self.ctx, self.target, self.folder = ctx, target, folder
        self.term = ctx.terminal("term")
        self.prompter = Prompter(self.term)
        self.where, keys = settle(target, ctx.settings)
        self.connection = Connection(self.where, keys, ctx.known, self)
        self.browse = self.copy = None  # Lanes
        self.folders = {}               # remote path -> whether it is a folder
        self.ready = self.over = False

    def start(self):
        threading.Thread(target=self._run, daemon=True, name="session").start()

    # --- what Connection asks of the user ---

    def say(self, text):
        self.term.write("\x1b[2m" + clean(text).replace("\n", "\r\n") + "\x1b[0m\r\n")

    def ask(self, prompt, echo):
        return self.prompter.ask(clean(prompt), echo, lambda: self.connection.closed)

    def confirm(self, text, ok):
        return self.ctx.confirm(clean(text), ok=ok)

    # --- the life of it ---

    def close(self):
        self.connection.close()

    def typed(self, data):
        if self.prompter.active or not self.ready:
            self.prompter.feed(data)

    def _run(self):
        ctx, hop = self.ctx, self.where.hop
        problem = ""
        try:
            self.say(f"Connecting to {hop}")
            self.transport = transport = self.connection.connect()
            self.browse = Lane(open_sftp(transport, hop.host))
            try:
                self.copy = Lane(open_sftp(transport, hop.host))
            except Refused:
                self.copy = self.browse  # folders then wait for a copy to end
            if self.connection.legacy and not self.where.legacy:
                # Allowed when asked: Enter, to connect again, needn't ask.
                self.target = dataclasses.replace(self.target, legacy=True)
            self.folder = self._first_folder()
            self.ready = True
            if ctx.session is not self:
                raise Closed()
            ctx.busy(True)
            name = self.where.title
            ctx.update("where", text=str(hop) if name == hop.host else f"{name} \u00b7 {hop}")
            weak = self.connection.weak
            ctx.status("Connected" + (f". Old algorithms in use: {', '.join(weak)}" if weak else ""))
            self.say("Connected")
            show_connect(ctx, False)
            show_remote(ctx)
            while transport.is_active():  # a thread, which ends with the connection
                transport.join(1)
            if not self.connection.closed:
                problem = self.connection.ended(transport)
                problem = problem[0].upper() + problem[1:]
        except Closed:
            pass
        except RpcError:
            return  # the tab is closing
        except Refused as e:
            problem = str(e)
        except Exception as e:
            if not self.connection.closed:
                traceback.print_exc()
                problem = str(e) or type(e).__name__
        self.connection.close()
        self.ready, self.over = False, True
        try:
            if ctx.session is not self:  # another has the tab by now
                return
            ctx.moving.acquire()  # so that a copy has had its say
            ctx.moving.release()
            if problem:
                self.term.write("\x1b[31m" + clean(problem).replace("\n", "\r\n") + "\x1b[0m\r\n")
            ctx.busy(False)
            ctx.update("disconnect", enabled=False)
            ctx.update("where", text="Not connected")
            ctx.status(problem.split("\n")[0] or "Disconnected", error=bool(problem))
            show_remote(ctx)
            self.say(f"Not connected to {hop}. Enter connects again.")
        except RpcError:
            pass

    def renew(self, lane):
        """A new channel for it. What was asked for ahead still comes on the
        old one, and the next copy would wait for all of it."""
        lane.sftp.close()
        lane.sftp = open_sftp(self.transport, self.where.hop.host)

    def _first_folder(self):
        sftp = self.browse.sftp
        if self.folder:  # connected again: where it was
            with contextlib.suppress(OSError):
                sftp.listdir_attr(self.folder)
                return self.folder
        return sftp.normalize(".")

    def list(self, path):
        """[(path, name, whether it is a folder, whether a link, size)]"""
        out = []
        with self.browse.lock:
            sftp = self.browse.sftp
            for a in sftp.listdir_attr(path):
                full, mode = posixpath.join(path, a.filename), a.st_mode or 0
                link, folder = stat.S_ISLNK(mode), stat.S_ISDIR(mode)
                if link:
                    with contextlib.suppress(OSError):  # it may point at nothing
                        a = sftp.stat(full)
                        folder = stat.S_ISDIR(a.st_mode or 0)
                out.append((full, posixpath.basename(full), folder, link, a.st_size or 0))
        for full, _, folder, _, _ in out:
            self.folders[full] = folder
        return out

    def look_at(self, path):
        """(its full path, whether it is a folder)"""
        with self.browse.lock:
            path = self.browse.sftp.normalize(path)
            return path, stat.S_ISDIR(self.browse.sftp.stat(path).st_mode or 0)


# --- the tab ---

@plugin.on_start
def start(ctx):
    ctx.session = None
    ctx.known = hostkeys.KnownHosts(ctx.data_dir / "known_hosts",
                                    os.environ.get("PYBENCHIDE_SSH_KNOWN_HOSTS"))
    # Defaults and the session file are the SSH plugin's, if it is here.
    ctx.settings = {**read_settings(ctx.data_dir.parent.parent / "ssh" / "data" / "settings.json"),
                    **read_settings(ctx.data_dir / "settings.json")}
    ctx.dotfiles = ctx.settings.get("dotfiles") != "hide"
    ctx.filter = {"local": "", "remote": ""}
    ctx.count_for = None  # the side whose filter is new, and should say how many match
    ctx.book, problem = None, ""
    if ctx.settings.get("sessions"):
        try:
            ctx.book = sessions.Book(ctx.settings["sessions"])
        except (OSError, ValueError) as e:
            problem = f"Sessions not read: {e}"
    ctx.local = str(ctx.project_dir or pathlib.Path.home())
    ctx.picked = {"local": None, "remote": None}
    ctx.reading = {"local": 0.0, "remote": 0.0}  # when each last read a folder; inf: it is
    ctx.moving = threading.Lock()  # held by the copy that is running
    ctx.stopping = threading.Event()
    ctx.connect_shown = True
    s = ctx.settings
    ctx.show(split(
        column(row(button("file", "Open Session File\u2026")),
               tree("sessions"), label("", id="book"),
               form("connect", field("host", "[user@]host[:port]"),
                    field("login", "Log in with", kind="choice", choices=[KEY_FIRST, PASSWORD],
                          value=s.get("login")),
                    field("legacy", "Allow legacy ciphers", kind="check",
                          value=bool(s.get("legacy"))),
                    field("key", "Key file", kind="file"), field("jump", "Jump host"),
                    submit="Connect"), id="pane"),
        column(row(button("sessions_shown", "Hide Sessions"), button("disconnect", "Disconnect"),
                   button("dotfiles", dotfiles_text(ctx)), label("Not connected", id="where")),
               split(split(column(row(button("local_up", "Up"), button("local_choose", "Choose\u2026"),
                                      form("local_filter", field("name", ""), submit="Filter")),
                                  form("local_go", field("path", "Here", value=ctx.local),
                                       submit="Go"),
                                  tree("local"),
                                  row(button("upload", "Upload \u2192"), label("", id="up"))),
                           column(row(button("remote_up", "Up"), button("remote_home", "Home"),
                                      form("remote_filter", field("name", ""), submit="Filter")),
                                  form("remote_go", field("path", "There"), submit="Go"),
                                  tree("remote"),
                                  row(button("download", "\u2190 Download"), label("", id="down"))),
                           sizes=[1, 1]),
                     column(row(button("stop", "Stop the Copy")), terminal("term")),
                     direction="vertical", sizes=[3, 1])),
        sizes=[1, 4]))
    ctx.update("stop", visible=False)
    ctx.update("disconnect", enabled=False)
    show_book(ctx)
    ctx.refresh("local")
    show_remote(ctx)
    if problem:
        ctx.status(problem, error=True)


@plugin.on_stop
def stop(ctx):
    end_copy(ctx)
    if ctx.session:
        ctx.session.close()


def end_copy(ctx):
    """Asks it to stop, and gives it time to take its half-made file away."""
    ctx.stopping.set()
    if ctx.moving.acquire(timeout=1.5):
        ctx.moving.release()


def read_settings(path):
    try:
        got = json.loads(path.read_text(encoding="utf-8"))
        return {k: v for k, v in got.items() if isinstance(v, str)}
    except FileNotFoundError:
        pass
    except (OSError, ValueError, AttributeError) as e:
        print(f"{path} was not read: {e!r}")
    return {}


def save_setting(ctx, name, value):
    path = ctx.data_dir / "settings.json"
    part = ctx.data_dir / f"settings.json.{os.getpid()}.part"
    # Read again: another SFTP tab may have written it.
    part.write_text(json.dumps({**read_settings(path), name: value}, indent=2), encoding="utf-8")
    os.replace(part, path)


# --- sessions ---

def show_book(ctx):
    ctx.update("book", text=ctx.book.path.name if ctx.book
               else "The SSH plugin makes session files.")
    ctx.refresh("sessions")


def show_connect(ctx, shown):
    ctx.connect_shown = shown
    ctx.update("pane", visible=shown)
    ctx.update("sessions_shown", text="Hide Sessions" if shown else "Sessions")
    if shown:
        ctx.refresh("sessions")  # the SSH plugin may have changed them


@plugin.on("sessions_shown", "click")
def toggle(ctx, event):
    show_connect(ctx, not ctx.connect_shown)


@plugin.on("file", "click")
def session_file(ctx, event):
    path = ctx.pick_file("Open a Session File")
    if path is None:
        return
    ctx.book = sessions.Book(path)
    save_setting(ctx, "sessions", str(path.absolute()))
    show_book(ctx)


@plugin.children("sessions")
def session_nodes(ctx, key):
    # A folder's key is its name, a session's its number in the book.
    if ctx.book is None:
        return []
    if key is None:
        ctx.book.reread()
        return [node(f, f) for f in ctx.book.folders]
    return [node(i, t.name if t.name == t.hop.host else f"{t.name} ({t.hop.host})", leaf=True,
                 menu=[CONNECT, WITH_PASSWORD, WITH_LEGACY, FORGET])
            for i, t in ctx.book.targets.items() if t.folder == key]


def chosen_session(ctx, number):
    target = ctx.book.targets.get(number) if ctx.book else None
    if target is None:
        raise ValueError("That session is no longer in the file")
    return target


@plugin.on("sessions", "activate")
def activated(ctx, event):
    if isinstance(event.node, int):
        connect(ctx, chosen_session(ctx, event.node))


@plugin.on("sessions", "menu")
def session_menu(ctx, event):
    target = chosen_session(ctx, event.node)
    if event.item == CONNECT:
        connect(ctx, target)
    elif event.item == WITH_PASSWORD:
        connect(ctx, dataclasses.replace(target, password_only=True))
    elif event.item == WITH_LEGACY:
        connect(ctx, dataclasses.replace(target, legacy=True))
    elif event.item == FORGET:
        name = hostkeys.name_for(target.hop.host, target.hop.port)
        if ctx.known.forget(name):
            ctx.status(f"Forgot the host key of {name}. The next connection asks about it.")
        elif ctx.known.find(name):
            ctx.status(f"The host key of {name} is in {ctx.known.user}, which this doesn't change.",
                       error=True)
        else:
            ctx.status(f"No host key is kept for {name}.")


@plugin.on("connect", "submit")
def connect_to(ctx, event):
    values = {k: v.strip() for k, v in event.values.items() if isinstance(v, str)}
    if values["key"] and not pathlib.Path(values["key"]).expanduser().is_file():
        raise ValueError(f"There is no file {values['key']}")
    jump, direct = sessions.parse_jump(values["jump"])
    connect(ctx, sessions.Target(sessions.parse_hop(values["host"]), key_file=values["key"],
                                 jump=jump, direct=direct,
                                 password_only=values.get("login") == PASSWORD,
                                 legacy=bool(event.values.get("legacy"))))


def connect(ctx, target, folder=None):
    old = ctx.session
    if old and not old.over:
        if old.ready and not ctx.confirm(
                f"Disconnect from {old.where.hop} and connect to {target.hop}?\n\nFor both, open "
                "another SFTP tab from View \u2192 Plugins.", ok="Disconnect"):
            return
        end_copy(ctx)
        ctx.session = None
        old.close()
        show_remote(ctx)
    if old is None:
        # While the tab was laid out the terminal shrank and grew, which
        # leaves the cursor somewhere down it.
        ctx.terminal("term").write("\x1bc")
    ctx.busy(False)
    ctx.title(f"SFTP: {target.title}")
    ctx.update("where", text=f"{target.hop}\u2026")
    ctx.update("disconnect", enabled=True)
    ctx.status("")
    ctx.terminal("term").focus()
    ctx.session = Session(ctx, target, folder)
    ctx.session.start()  # after: it looks whether it is still ctx.session


@plugin.on("disconnect", "click")
def disconnect(ctx, event):
    if ctx.session:
        end_copy(ctx)
        ctx.session.close()


@plugin.on_input("term")
def typed(ctx, data):
    session = ctx.session
    if session is None:
        return
    if not session.over:
        session.typed(data)
    elif data in (b"\r", b"\n"):
        connect(ctx, session.target, session.folder)


# --- the two sides ---

def nodes(entries, action):
    """Folders first. `entries` are as Session.list() has them."""
    out = []
    for path, name, folder, link, size in sorted(entries, key=lambda e: (not e[2], e[1].lower())):
        try:
            path.encode("utf-8")
        except UnicodeEncodeError:  # Linux allows names that are no text
            print(f"left out, for its name: {path!r}")
            continue
        text = name + (" (link)" if link else "") + ("" if folder else f" \u00b7 {transfer.human(size)}")
        out.append(node(path, text, leaf=not folder,
                        menu=[action] + ([OPEN_HERE, REFRESH] if folder else [])))
    return out


def matches(name, wanted):
    """`wanted` is part of the name, or a pattern when it has a * or a ?"""
    name, wanted = name.lower(), wanted.lower()
    return fnmatch.fnmatchcase(name, wanted) if set("*?") & set(wanted) else wanted in name


def visible(ctx, part, key, entries):
    """What the tree shows of a folder. The filter is for the one at the top:
    a folder that was found by it should not then look empty."""
    if not ctx.dotfiles:
        entries = [e for e in entries if not e[1].startswith(".")]
    wanted = ctx.filter[part]
    if key is not None or not wanted:
        return entries
    found = [e for e in entries if matches(e[1], wanted)]
    if ctx.count_for == part:
        ctx.count_for = None
        ctx.status(f"{len(found)} of {len(entries)} match {wanted}")
    return found


def set_filter(ctx, part, wanted):
    ctx.filter[part] = wanted
    ctx.count_for = part if wanted else None
    ctx.picked[part] = None  # the tree is filled again, with nothing selected
    ctx.status("")
    ctx.refresh(part)
    show_picked(ctx)


def clear_filter(ctx, part):
    """For another folder. The caller fills the tree."""
    ctx.filter[part] = ""
    ctx.update(f"{part}_filter", values={"name": ""})


@plugin.on("local_filter", "submit")
def local_filter(ctx, event):
    set_filter(ctx, "local", event.values["name"].strip())


@plugin.on("remote_filter", "submit")
def remote_filter(ctx, event):
    connected(ctx)
    set_filter(ctx, "remote", event.values["name"].strip())


def dotfiles_text(ctx):
    return "Hide Dotfiles" if ctx.dotfiles else "Show Dotfiles"


@plugin.on("dotfiles", "click")
def toggle_dotfiles(ctx, event):
    ctx.dotfiles = not ctx.dotfiles
    ctx.update("dotfiles", text=dotfiles_text(ctx))
    ctx.picked = {"local": None, "remote": None}
    ctx.refresh("local")  # and what is open in it: the app asks again for each
    ctx.refresh("remote")
    show_picked(ctx)
    save_setting(ctx, "dotfiles", "show" if ctx.dotfiles else "hide")


@contextlib.contextmanager
def reading(ctx, part):
    ctx.reading[part] = float("inf")
    try:
        yield
    finally:
        ctx.reading[part] = time.monotonic()


def let_selecting_catch_up(ctx):
    """A tree's events and its folders come one after the other, so a line that
    was clicked while a folder was being read is not known of until that is
    done. A button is, at once, and would copy to where nobody meant."""
    while max(ctx.reading.values()) > time.monotonic() - 0.1:
        if ctx.cancelled:
            raise ValueError("Stopped")
        time.sleep(0.02)


@plugin.children("local")
def local_nodes(ctx, key):
    with reading(ctx, "local"):
        return read_local(ctx, key)


def read_local(ctx, key):
    entries = []
    with os.scandir(key or ctx.local) as found:
        for e in found:
            folder, size = False, 0
            with contextlib.suppress(OSError):
                folder = e.is_dir()
                size = e.stat().st_size
            entries.append((e.path, e.name, folder, e.is_symlink(), size))
    return nodes(visible(ctx, "local", key, entries), UPLOAD)


@plugin.children("remote")
def remote_nodes(ctx, key):
    session = ctx.session
    if session is None or not session.ready:
        return []
    try:
        with reading(ctx, "remote"):
            return nodes(visible(ctx, "remote", key, session.list(key or session.folder)),
                         DOWNLOAD)
    except OSError as e:
        raise OSError(f"{key or session.folder}: {transfer.why(e)}") from e


def connected(ctx):
    if ctx.session is None or not ctx.session.ready:
        raise ValueError("Not connected")
    return ctx.session


def show_local(ctx, path):
    path = os.path.abspath(os.path.expanduser(path.strip() or "~"))
    if not os.path.isdir(path):
        raise ValueError(f"There is no folder {path}")
    if path != ctx.local:
        clear_filter(ctx, "local")
    ctx.local, ctx.picked["local"] = path, None
    ctx.update("local_go", values={"path": path})
    ctx.refresh("local")
    show_picked(ctx)


def open_remote(ctx, path):
    session = connected(ctx)
    path = path.strip()
    if path in ("", "~") or path.startswith("~/"):
        path = path[2:] or "."  # the server starts at home
    else:
        path = posixpath.join(session.folder, path)
    try:
        path, folder = session.look_at(path)
    except OSError as e:
        raise OSError(f"{path}: {transfer.why(e)}") from e
    if not folder:
        raise ValueError(f"{path} is not a folder")
    if path != session.folder:
        clear_filter(ctx, "remote")
    session.folder = path
    show_remote(ctx)


def show_remote(ctx):
    session = ctx.session
    there = bool(session and session.ready)
    ctx.picked["remote"] = None
    if there or not session:
        ctx.update("remote_go", values={"path": session.folder if there else ""})
    if not there:
        clear_filter(ctx, "remote")
    for part in ("remote_up", "remote_home", "remote_go", "remote_filter",
                 "upload", "download"):
        ctx.update(part, enabled=there)
    ctx.refresh("remote")
    show_picked(ctx)


def upload_to(ctx):
    session, picked = ctx.session, ctx.picked["remote"]
    if picked is None:
        return session.folder
    return picked if session.folders.get(picked) else posixpath.dirname(picked)


def download_to(ctx):
    picked = ctx.picked["local"]
    if picked is None or not os.path.lexists(picked):
        return ctx.local
    return picked if os.path.isdir(picked) else os.path.dirname(picked)


def show_picked(ctx):
    """What each button would do now."""
    local, remote = ctx.picked["local"], ctx.picked["remote"]
    there = ctx.session and ctx.session.ready
    ctx.update("up", text=f"{os.path.basename(local)} to {upload_to(ctx)}" if local and there else "")
    ctx.update("down", text=f"{posixpath.basename(remote)} to {download_to(ctx)}"
               if remote and there else "")


@plugin.on("local", "select")
def local_selected(ctx, event):
    ctx.picked["local"] = event.node
    show_picked(ctx)


@plugin.on("remote", "select")
def remote_selected(ctx, event):
    ctx.picked["remote"] = event.node
    show_picked(ctx)


@plugin.on("local", "activate")
def local_activated(ctx, event):
    if os.path.isdir(event.node):
        show_local(ctx, event.node)
    else:
        copy(ctx, True, event.node)


@plugin.on("remote", "activate")
def remote_activated(ctx, event):
    if connected(ctx).folders.get(event.node):
        open_remote(ctx, event.node)
    else:
        copy(ctx, False, event.node)


@plugin.on("local", "menu")
def local_menu(ctx, event):
    if event.item == UPLOAD:
        copy(ctx, True, event.node)
    elif event.item == OPEN_HERE:
        show_local(ctx, event.node)
    else:
        ctx.refresh("local", event.node)


@plugin.on("remote", "menu")
def remote_menu(ctx, event):
    if event.item == DOWNLOAD:
        copy(ctx, False, event.node)
    elif event.item == OPEN_HERE:
        open_remote(ctx, event.node)
    else:
        ctx.refresh("remote", event.node)


@plugin.on("local_up", "click")
def local_up(ctx, event):
    show_local(ctx, os.path.dirname(ctx.local))


@plugin.on("local_choose", "click")
def local_choose(ctx, event):
    path = ctx.pick_file("Choose a Folder", folder=True)
    if path is not None:
        show_local(ctx, str(path))


@plugin.on("local_go", "submit")
def local_go(ctx, event):
    show_local(ctx, event.values["path"])


@plugin.on("remote_up", "click")
def remote_up(ctx, event):
    open_remote(ctx, posixpath.dirname(connected(ctx).folder))


@plugin.on("remote_home", "click")
def remote_home(ctx, event):
    open_remote(ctx, "")


@plugin.on("remote_go", "submit")
def remote_go(ctx, event):
    open_remote(ctx, event.values["path"])


# --- copying ---

@plugin.on("upload", "click")
def upload(ctx, event):
    let_selecting_catch_up(ctx)
    if ctx.picked["local"] is None:
        raise ValueError("Select a file or folder here first")
    copy(ctx, True, ctx.picked["local"])


@plugin.on("download", "click")
def download(ctx, event):
    let_selecting_catch_up(ctx)
    if ctx.picked["remote"] is None:
        raise ValueError("Select a file or folder there first")
    copy(ctx, False, ctx.picked["remote"])


@plugin.on("stop", "click")
def stop_copy(ctx, event):
    ctx.stopping.set()


def copy(ctx, up, source):
    let_selecting_catch_up(ctx)
    session = connected(ctx)
    to = upload_to(ctx) if up else download_to(ctx)
    if not ctx.moving.acquire(blocking=False):
        raise ValueError("One copy at a time. Stop the Copy ends the one that is running.")
    ctx.stopping.clear()
    # Not in the handler: a tree's next question would wait for it.
    threading.Thread(target=run_copy, args=(ctx, session, up, source, to), daemon=True,
                     name="copy").start()


class Progress:
    """One line of the terminal, written over a few times a second."""

    def __init__(self, session, plan):
        self._term, self._plan = session.term, plan
        self._total, self._count = plan.size, len(plan.files)
        self._began = time.monotonic()
        self._last = 0.0

    def __call__(self, number, item, done):
        now = time.monotonic()
        if now - self._last < 0.25:
            return
        self._last = now
        speed = done / max(now - self._began, 0.001)
        text = (f"{done * 100 // self._total if self._total else 100:3d}%  "
                f"{transfer.human(done)} of {transfer.human(self._total)}  "
                f"{transfer.human(speed)}/s  "
                + (f"{number}/{self._count}  " if self._count > 1 else "")
                + clean(os.path.basename(item.src)))
        # Within the line: what wraps can't be written over.
        self._term.write("\r\x1b[K" + text[:max(self._term.size[0] - 1, 10)])


def run_copy(ctx, session, up, source, to):
    try:
        try:
            ctx.update("stop", visible=True)
            text, error = copying(ctx, session, up, source, to)
        except transfer.Stopped:
            text, error = "Stopped. Nothing was copied.", False
        except RpcError:
            raise
        except Exception as e:
            traceback.print_exc()
            text, error = f"Not copied: {transfer.why(e)}", True
        session.term.write("\r\x1b[K" + ("\x1b[31m" if error else "") + clean(text) + "\x1b[0m\r\n")
        ctx.status(text, error=error)
        ctx.update("stop", visible=False)
        if not up:
            ctx.refresh("local", None if to == ctx.local else to)
        elif session is ctx.session and session.ready:
            ctx.refresh("remote", None if to == session.folder else to)
    except RpcError:
        pass  # the tab is closing
    finally:
        ctx.moving.release()


def copying(ctx, session, up, source, to):
    """(what to say of it, whether it is an error)"""
    name = os.path.basename(source.rstrip("/"))
    session.say(f"{'Upload' if up else 'Download'} {name} to {to}")
    last = [time.monotonic()]

    def check():
        if ctx.stopping.is_set():
            raise transfer.Stopped()

    def found(count):
        if time.monotonic() - last[0] > 0.25:
            last[0] = time.monotonic()
            session.term.write(f"\r\x1b[K{count} files so far")

    with session.copy.lock:
        sftp = session.copy.sftp
        plan = (transfer.plan_upload if up else transfer.plan_download)(sftp, source, to, check, found)
        session.term.write("\r\x1b[K")
        list_some(session, "Left out", plan.left_out)
        if plan.there:
            chosen = decide(ctx, plan)
            if chosen is None:
                return "Nothing was copied.", False
            plan = chosen
        result = transfer.run(sftp, plan, check, Progress(session, plan))
        if not up and (result.stopped or result.failed) and not result.lost:
            session.renew(session.copy)
    session.term.write("\r\x1b[K")
    list_some(session, "Not copied", result.failed)
    if result.lost:
        session.close()  # its answers can't be told apart any more
    said = [f"{'Uploaded' if up else 'Downloaded'} {name}" if result.copied == len(plan.files) == 1
            else f"{'Uploaded' if up else 'Downloaded'} {result.copied} of {len(plan.files)} files",
            f" ({transfer.human(result.size)}) to {to}"]
    if plan.left_out:
        said.append(f", {len(plan.left_out)} left out")
    if result.failed:
        said.append(f", {len(result.failed)} failed")
    if result.stopped:
        said.append(", then stopped")
    if result.lost:
        said.append(f". The connection was lost: {result.lost}")
    return "".join(said), bool(result.failed or result.lost)


def decide(ctx, plan):
    """The plan to carry out, or None. Two questions, as each has one answer."""
    count, total = len(plan.there), len(plan.files)
    if total == 1:
        return plan if ctx.confirm(f"{plan.files[0].dst} is there already. Replace it?",
                                   ok="Replace") else None
    if ctx.confirm(f"{count} of {total} files are there already. Replace them?", ok="Replace All"):
        return plan
    rest = plan.without_existing()
    if rest.files and ctx.confirm(f"Copy only the {len(rest.files)} that are not there?",
                                  ok="Copy the Rest"):
        return rest
    return None


def list_some(session, title, lines):
    if not lines:
        return
    print(f"{title}:", *lines, sep="\n  ")
    more = len(lines) - SHOWN
    session.say("\n".join([f"{title}:"] + ["  " + x.replace("\n", " ") for x in lines[:SHOWN]]
                          + ([f"  and {more} more, in the tab's log"] if more > 0 else [])))


plugin.run()
