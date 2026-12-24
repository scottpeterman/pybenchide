"""SSH: a terminal on a device, in a pybenchide tab. One connection for each tab.

The reference plugin for a live connection. Passwords and other questions are
asked in the terminal, as ssh does, so nothing that is typed for one goes
through a form, and none of it is ever saved.
"""
import dataclasses
import getpass
import json
import os
import pathlib
import queue
import threading
import time
import traceback

from pybenchide_plugin import (Plugin, RpcError, button, column, field, form, label, node, row,
                               split, terminal, tree)

import hostkeys
import sessions
from connection import DEFAULT_KEYS, Closed, Connection, Refused

plugin = Plugin()

CONNECT, WITH_PASSWORD, WITH_LEGACY, FORGET = (
    "Connect", "Connect with Password", "Connect with Legacy Ciphers", "Forget Host Key")
EDIT, DUPLICATE, DELETE = "Edit\u2026", "Duplicate\u2026", "Delete\u2026"
NEW_HERE, RENAME, DELETE_FOLDER = "New Session\u2026", "Rename Folder\u2026", "Delete Folder\u2026"
LOGINS = KEY_FIRST, PASSWORD = "Key, then password", "Password"
# For a saved session, which can leave it to Defaults.
SESSION_LOGINS = {None: "As in Defaults", False: KEY_FIRST, True: PASSWORD}
SESSION_LEGACY = {None: "As in Defaults", True: "Allow", False: "Don't allow"}
LOOK_EVERY = 2  # seconds, for whether the session file was changed elsewhere


class Prompter:
    """Reads a line typed in the terminal."""

    def __init__(self, term):
        self._term = term
        self._keys = queue.SimpleQueue()
        self.active = False

    def feed(self, data):
        self._keys.put(data)

    def ask(self, prompt, echo, given_up):
        self._term.write(prompt)
        self.active = True
        line = bytearray()
        try:
            while True:
                try:
                    data = self._keys.get(timeout=0.2)
                except queue.Empty:
                    if given_up():
                        raise Closed() from None
                    continue
                for i, b in enumerate(data):
                    if b in (10, 13):
                        self._term.write("\r\n")
                        rest = data[i + 1:].lstrip(b"\n")
                        if rest:  # a paste with the next answer in it
                            self._keys.put(rest)
                        return line.decode("utf-8", "replace")
                    if b in (3, 4):  # Ctrl+C, Ctrl+D
                        self._term.write("^C\r\n")
                        raise Closed()
                    if b in (8, 127):
                        if line:
                            while line and line[-1] & 0xC0 == 0x80:
                                line.pop()
                            line.pop()
                            if echo:
                                self._term.write("\b \b")
                    elif b == 21:  # Ctrl+U
                        if echo:
                            self._term.write("\b \b" * len(line.decode("utf-8", "replace")))
                        line.clear()
                    elif b >= 32:
                        line.append(b)
                        if echo:
                            self._term.write(bytes([b]))
        finally:
            self.active = False


class Screen:
    """Whether a program (vi, less, top) has the alternate screen. Leaving it
    when nothing has it would move the cursor up into what is there."""

    _MODES = (b"\x1b[?1049", b"\x1b[?1047", b"\x1b[?47")

    def __init__(self):
        self._on = None  # the mode it was entered by
        self._tail = b""

    def see(self, data):
        seen = self._tail + data  # a sequence may be cut in two
        last = max(((seen.rfind(m + end), m if end == b"h" else None)
                    for m in self._MODES for end in (b"h", b"l")), key=lambda x: x[0])
        if last[0] >= 0:
            self._on = last[1]
        self._tail = seen[-8:]

    def leave(self):
        return (self._on + b"l").decode() if self._on else ""


class Session:
    """A connection from the double click to the last byte, on its own thread."""

    def __init__(self, ctx, target):
        self.ctx, self.target = ctx, target
        self.term = ctx.terminal("term")
        self.prompter = Prompter(self.term)
        user = ctx.settings.get("user") or getpass.getuser()
        jump = target.jump
        if jump is None and not target.direct:
            jump = sessions.parse_jump(ctx.settings.get("jump", ""))[0]

        def named(hop):
            return hop if hop is None or hop.user else sessions.Hop(hop.host, hop.port, user)
        self.where = sessions.Target(named(target.hop), target.name, target.folder,
                                     target.key_file, named(jump), target.password_only,
                                     bool(ctx.settings.get("legacy")) if target.legacy is None
                                     else target.legacy)
        key = target.key_file or ctx.settings.get("key")
        password_only = target.password_only
        if password_only is None:
            password_only = ctx.settings.get("login") == PASSWORD and not target.key_file
        if password_only:
            keys = []
        else:
            keys = [key] if key else [k for k in DEFAULT_KEYS
                                      if pathlib.Path(k).expanduser().is_file()]
        self.connection = Connection(self.where, keys, ctx.known, self)
        self.channel = None
        self.over = False
        self.screen = Screen()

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
        if self.prompter.active or self.channel is None:
            self.prompter.feed(data)
        else:
            self.channel.sendall(data)

    def resized(self, cols, rows):
        if self.channel is not None:
            self.channel.resize_pty(cols, rows)

    def _run(self):
        ctx, hop = self.ctx, self.where.hop
        problem = ""
        try:
            self.say(f"Connecting to {hop}")
            size = self.term.size
            channel = self.connection.open(size)
            if self.term.size != size:
                channel.resize_pty(*self.term.size)
            self.channel = channel
            if self.connection.legacy and not self.where.legacy:
                # Allowed when asked: Enter, to connect again, needn't ask.
                self.target = dataclasses.replace(self.target, legacy=True)
            ctx.busy(True)
            name = self.where.title
            ctx.update("where", text=str(hop) if name == hop.host else f"{name} \u00b7 {hop}")
            ctx.status("Connected" + (f". Old algorithms in use: {', '.join(self.connection.weak)}"
                                      if self.connection.weak else ""))
            # Reading waits for the terminal, and the device then waits for us.
            while data := channel.recv(32768):
                self.screen.see(data)
                self.term.write(data)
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
        self.over = True
        try:
            if ctx.session is not self:  # another has the terminal by now
                return
            # Colours off, cursor on, and out of a program that has the screen.
            self.term.write(self.screen.leave() + "\x1b[?2004l\x1b[?25h\x1b[0m\r\n")
            if problem:
                self.term.write("\x1b[31m" + clean(problem).replace("\n", "\r\n") + "\x1b[0m\r\n")
            ctx.busy(False)
            ctx.update("disconnect", enabled=False)
            ctx.update("where", text="Not connected")
            ctx.status(problem.split("\n")[0] or "Disconnected", error=bool(problem))
            self.say(f"Not connected to {hop}. Enter connects again.")
        except RpcError:
            pass


def clean(text):
    """A server's words without anything the terminal would act on."""
    return "".join(c for c in text if c == "\n" or c.isprintable())


# --- the tab ---

@plugin.on_start
def start(ctx):
    ctx.session = None
    ctx.known = hostkeys.KnownHosts(ctx.data_dir / "known_hosts",
                                    os.environ.get("PYBENCHIDE_SSH_KNOWN_HOSTS"))
    ctx.settings = {}
    try:
        got = json.loads((ctx.data_dir / "settings.json").read_text(encoding="utf-8"))
        ctx.settings = {k: v for k, v in got.items() if isinstance(v, str)}
    except FileNotFoundError:
        pass
    except (OSError, ValueError, AttributeError) as e:
        print(f"settings.json was not read: {e!r}")
    ctx.book, problem = None, ""
    ctx.editing = None  # the session, or the folder, that the open form is for
    ctx.like = None     # the session that a new one is a duplicate of
    if ctx.settings.get("sessions"):
        try:
            ctx.book = sessions.Book(ctx.settings["sessions"])
        except (OSError, ValueError) as e:
            problem = f"Sessions not read: {e}"
    quick = not (ctx.book and ctx.book.targets)
    # Before the screen: it can be clicked as soon as it is there.
    ctx.forms = {"connect": quick, "settings": False, "session": False, "folder": False}
    s = ctx.settings
    ctx.show(split(
        column(row(button("new", "Connect To\u2026"), button("add", "New Session\u2026"),
                   button("defaults", "Defaults\u2026")),
               form("connect", field("host", "[user@]host[:port]"),
                    field("login", "Log in with", kind="choice", choices=LOGINS,
                          value=s.get("login")),
                    field("legacy", "Allow legacy ciphers", kind="check",
                          value=bool(s.get("legacy"))),
                    field("key", "Key file", kind="file"), field("jump", "Jump host"),
                    submit="Connect"),
               form("settings", field("user", "User", value=s.get("user") or getpass.getuser()),
                    field("login", "Log in with", kind="choice", choices=LOGINS,
                          value=s.get("login")),
                    field("legacy", "Allow legacy ciphers", kind="check",
                          value=bool(s.get("legacy"))),
                    field("key", "Key file", kind="file", value=s.get("key")),
                    field("jump", "Jump host", value=s.get("jump")),
                    submit="Save Defaults"),
               form("session", field("name", "Name"), field("folder", "Folder"),
                    field("host", "[user@]host[:port]"),
                    field("login", "Log in with", kind="choice",
                          choices=list(SESSION_LOGINS.values())),
                    field("legacy", "Legacy ciphers", kind="choice",
                          choices=list(SESSION_LEGACY.values())),
                    field("key", "Key file", kind="file"), field("jump", "Jump host"),
                    submit="Save Session"),
               form("folder", field("name", "Folder"), submit="Rename"),
               button("cancel", "Cancel"),
               tree("sessions"),
               label("", id="book"),
               row(button("file", "Open File\u2026"), button("newfile", "New File\u2026"),
                   button("text", "Edit as Text"))),
        column(row(button("disconnect", "Disconnect"), label("Not connected", id="where")),
               terminal("term")),
        sizes=[1, 4]))
    for name, shown in ctx.forms.items():
        ctx.update(name, visible=shown)
    ctx.update("cancel", visible=False)
    ctx.update("disconnect", enabled=False)
    show_book(ctx)
    if problem:
        ctx.status(problem, error=True)
    threading.Thread(target=look, args=(ctx,), daemon=True, name="session file").start()


@plugin.on_stop
def stop(ctx):
    if ctx.session:
        ctx.session.close()


def save_settings(ctx, **changes):
    ctx.settings.update(changes)
    part = ctx.data_dir / f"settings.json.{os.getpid()}.part"
    part.write_text(json.dumps(ctx.settings, indent=2), encoding="utf-8")
    os.replace(part, ctx.data_dir / "settings.json")


def check_key(path):
    if path and not pathlib.Path(path).expanduser().is_file():
        raise ValueError(f"There is no file {path}")


def texts(event):
    return {k: v.strip() for k, v in event.values.items() if isinstance(v, str)}


def show_form(ctx, which, values=None):
    """That one alone; None for none."""
    if values is not None:
        ctx.update(which, values=values)
    for name in ctx.forms:
        ctx.forms[name] = name == which
        ctx.update(name, visible=ctx.forms[name])
    ctx.update("cancel", visible=which is not None)


@plugin.on("new", "click")
def new(ctx, event):
    show_form(ctx, None if ctx.forms["connect"] else "connect")


@plugin.on("defaults", "click")
def defaults(ctx, event):
    show_form(ctx, None if ctx.forms["settings"] else "settings")


@plugin.on("cancel", "click")
def cancel(ctx, event):
    show_form(ctx, None)


@plugin.on("settings", "submit")
def save_defaults(ctx, event):
    values = texts(event)
    values["legacy"] = "yes" if event.values.get("legacy") else ""
    sessions.parse_jump(values["jump"])
    check_key(values["key"])
    save_settings(ctx, **values)
    show_form(ctx, None)
    ctx.status("Saved. Used where a session doesn't say otherwise.")


@plugin.on("connect", "submit")
def connect_to(ctx, event):
    values = texts(event)
    check_key(values["key"])
    jump, direct = sessions.parse_jump(values["jump"])
    connect(ctx, sessions.Target(sessions.parse_hop(values["host"]), key_file=values["key"],
                                 jump=jump, direct=direct,
                                 password_only=values.get("login") == PASSWORD,
                                 legacy=bool(event.values.get("legacy"))))


# --- the session file ---

def show_book(ctx):
    book = ctx.book
    ctx.update("book", text=book.path.name if book else "No session file yet")
    ctx.update("text", enabled=book is not None)
    ctx.refresh("sessions")


def open_book(ctx, book):
    ctx.book = book
    save_settings(ctx, sessions=str(book.path.absolute()))
    show_form(ctx, None)
    show_book(ctx)
    ctx.status(f"{len(book.targets)} sessions in {book.path.name}")


def look(ctx):
    """Another tab, another app or an editor may write the file too."""
    while True:
        time.sleep(LOOK_EVERY)
        book = ctx.book
        try:
            if book is None or not book.reread():
                continue
            if ctx.book is book:
                show_book(ctx)
                ctx.status(f"{book.path.name} was changed, and has been read again.")
        except (FileNotFoundError, PermissionError):
            pass  # being written, most likely; if not, saving will say so
        except (OSError, ValueError) as e:
            ctx.status(f"{book.path.name} was changed, and can't be read: {e}".split("\n")[0],
                       error=True)
        except RpcError:
            return  # the tab is closing


@plugin.on("file", "click")
def session_file(ctx, event):
    path = ctx.pick_file("Open a Session File")
    if path is not None:
        open_book(ctx, sessions.Book(path))


@plugin.on("newfile", "click")
def new_file(ctx, event):
    path = ctx.pick_file("New Session File", save=True)
    if path is None:
        return
    if not path.suffix:
        path = path.with_suffix(".yaml")
    try:
        book = sessions.Book.create(path)
    except FileExistsError:
        raise ValueError(f"{path.name} is there already. Open File opens it.") from None
    open_book(ctx, book)


@plugin.on("text", "click")
def as_text(ctx, event):
    if ctx.book:
        ctx.open_file(ctx.book.path)
        ctx.status("Saving it in the editor updates the sessions here.")


def change(ctx, work):
    """Runs work(book), which writes the file; False if the user would rather
    not. A first session starts a file in the plugin's own folder."""
    if ctx.book is None:
        path = ctx.data_dir / "sessions.yaml"
        book = sessions.Book(path) if path.exists() else sessions.Book.create(path)
        ctx.book = book
        save_settings(ctx, sessions=str(path))
    book = ctx.book
    if book.has_comments():
        if not ctx.confirm(f"{book.path.name} has comments, and saving from here loses them. A copy "
                           "is made first, beside it.\n\nEdit as Text keeps them.",
                           ok="Copy and Save"):
            return False
        book.back_up()
    try:
        work(book)
    finally:  # also when it was only read again
        show_book(ctx)
    return True


def fill(target, folder=None):
    """A session, as the form has it."""
    if target is None:
        return {"name": "", "folder": folder or "", "host": "", "key": "", "jump": "",
                "login": SESSION_LOGINS[None], "legacy": SESSION_LEGACY[None]}
    return {"name": "" if target.title == target.hop.host else target.title,
            "folder": target.folder or folder or "", "host": str(target.hop),
            "login": SESSION_LOGINS[target.password_only], "legacy": SESSION_LEGACY[target.legacy],
            "key": target.key_file,
            "jump": str(target.jump) if target.jump else "none" if target.direct else ""}


def session_form(ctx, target=None, folder=None, editing=None, like=None):
    ctx.editing, ctx.like = editing, like
    if folder is None and ctx.book and ctx.book.folders:
        folder = ctx.book.folders[0]
    show_form(ctx, "session", fill(target, folder))


@plugin.on("add", "click")
def add(ctx, event):
    # One that was typed in and connected to is likely the one to keep.
    now = ctx.session.target if ctx.session and not ctx.session.target.folder else None
    session_form(ctx, now)


@plugin.on("session", "submit")
def save_session(ctx, event):
    values = texts(event)
    check_key(values["key"])
    hop = sessions.parse_hop(values["host"])
    jump, direct = sessions.parse_jump(values["jump"])

    def chosen(choices, text):
        return next((k for k, v in choices.items() if v == text), None)
    target = sessions.Target(hop, values["name"] or hop.host, values["folder"] or "Sessions",
                             values["key"], jump, chosen(SESSION_LOGINS, values["login"]),
                             chosen(SESSION_LEGACY, values["legacy"]), direct)
    editing, like = ctx.editing, ctx.like
    if change(ctx, lambda book: book.add(target, like) if editing is None
              else book.edit(editing, target)):
        show_form(ctx, None)
        ctx.status(f"Saved {target.title} in {target.folder}.")


@plugin.on("folder", "submit")
def rename_folder(ctx, event):
    old, new = ctx.editing, texts(event)["name"]
    if change(ctx, lambda book: book.rename_folder(old, new)):
        show_form(ctx, None)
        ctx.status(f"{old} is now {new}.")


@plugin.children("sessions")
def children(ctx, key):
    # A folder's key is its name, a session's its number in the book.
    if ctx.book is None:
        return []
    if key is None:
        return [node(f, f, menu=[NEW_HERE, RENAME, DELETE_FOLDER]) for f in ctx.book.folders]
    return [node(i, t.name if t.name == t.hop.host else f"{t.name} ({t.hop.host})", leaf=True,
                 menu=[CONNECT, WITH_PASSWORD, WITH_LEGACY, EDIT, DUPLICATE, DELETE, FORGET])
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
def menu(ctx, event):
    if isinstance(event.node, str):
        folder_menu(ctx, event.node, event.item)
        return
    target = chosen_session(ctx, event.node)
    if event.item == CONNECT:
        connect(ctx, target)
    elif event.item == WITH_PASSWORD:
        connect(ctx, dataclasses.replace(target, password_only=True))
    elif event.item == WITH_LEGACY:
        connect(ctx, dataclasses.replace(target, legacy=True))
    elif event.item == EDIT:
        session_form(ctx, target, editing=event.node)
    elif event.item == DUPLICATE:
        session_form(ctx, dataclasses.replace(target, name=f"{target.title} copy"), like=event.node)
    elif event.item == DELETE:
        if ctx.confirm(f"Delete {target.title} ({target.hop.host}) from {ctx.book.path.name}?",
                       ok="Delete") and change(ctx, lambda book: book.remove(event.node)):
            ctx.status(f"Deleted {target.title}.")
    elif event.item == FORGET:
        name = hostkeys.name_for(target.hop.host, target.hop.port)
        if ctx.known.forget(name):
            ctx.status(f"Forgot the host key of {name}. The next connection asks about it.")
        elif ctx.known.find(name):
            ctx.status(f"The host key of {name} is in {ctx.known.user}, which this doesn't change.",
                       error=True)
        else:
            ctx.status(f"No host key is kept for {name}.")


def folder_menu(ctx, name, item):
    if item == NEW_HERE:
        session_form(ctx, folder=name)
    elif item == RENAME:
        ctx.editing = name
        show_form(ctx, "folder", {"name": name})
    elif item == DELETE_FOLDER:
        count = sum(t.folder == name for t in ctx.book.targets.values())
        what = {0: "", 1: " and its session"}.get(count, f" and its {count} sessions")
        if ctx.confirm(f"Delete {name}{what} from {ctx.book.path.name}?", ok="Delete") and change(
                ctx, lambda book: book.remove_folder(name)):
            ctx.status(f"Deleted {name}.")


def connect(ctx, target):
    old = ctx.session
    if old and not old.over:
        if old.channel is not None and not ctx.confirm(
                f"Disconnect from {old.where.hop} and connect to {target.hop}?\n\nFor both, open "
                "another SSH tab from View \u2192 Plugins.", ok="Disconnect"):
            return
        ctx.session = None
        old.close()
    if old is None:
        # While the tab was laid out the terminal shrank and grew, which
        # leaves the cursor somewhere down it.
        ctx.terminal("term").write("\x1bc")
    ctx.busy(False)
    ctx.title(f"SSH: {target.title}")
    ctx.update("where", text=f"{target.hop}\u2026")
    ctx.update("disconnect", enabled=True)
    ctx.status("")
    ctx.terminal("term").focus()
    ctx.session = Session(ctx, target)
    ctx.session.start()  # after: it looks whether it is still ctx.session


@plugin.on("disconnect", "click")
def disconnect(ctx, event):
    if ctx.session:
        ctx.session.close()


@plugin.on_input("term")
def typed(ctx, data):
    session = ctx.session
    if session is None:
        return
    if session.over:
        if data in (b"\r", b"\n"):
            connect(ctx, session.target)
        return
    try:
        session.typed(data)
    except OSError:
        pass  # it has just closed, and its thread says so


@plugin.on_resize("term")
def resized(ctx, cols, rows):
    session = getattr(ctx, "session", None)
    if session and not session.over:
        try:
            session.resized(cols, rows)
        except Exception:
            pass  # the same


plugin.run()
