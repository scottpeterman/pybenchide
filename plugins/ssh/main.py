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
import traceback

from pybenchide_plugin import (Plugin, RpcError, button, column, field, form, label, node, row,
                               split, terminal, tree)

import hostkeys
import sessions
from connection import DEFAULT_KEYS, Closed, Connection, Refused

plugin = Plugin()

CONNECT, WITH_PASSWORD, WITH_LEGACY, FORGET = (
    "Connect", "Connect with Password", "Connect with Legacy Ciphers", "Forget Host Key")
LOGINS = KEY_FIRST, PASSWORD = "Key, then password", "Password"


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
    ctx.targets, problem = [], ""
    if ctx.settings.get("sessions"):
        try:
            ctx.targets = sessions.load(ctx.settings["sessions"])
        except (OSError, ValueError) as e:
            problem = f"Sessions not read: {e}"
    # Before the screen: it can be clicked as soon as it is there.
    ctx.forms = {"connect": not ctx.targets, "settings": False}
    s = ctx.settings
    ctx.show(split(
        column(row(button("new", "New\u2026"), button("file", "Session File\u2026"),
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
               tree("sessions")),
        column(row(button("disconnect", "Disconnect"), label("Not connected", id="where")),
               terminal("term")),
        sizes=[1, 4]))
    ctx.update("connect", visible=not ctx.targets)
    ctx.update("settings", visible=False)
    ctx.update("disconnect", enabled=False)
    if problem:
        ctx.status(problem, error=True)


@plugin.on_stop
def stop(ctx):
    if ctx.session:
        ctx.session.close()


def save_settings(ctx, **changes):
    ctx.settings.update(changes)
    part = ctx.data_dir / f"settings.json.{os.getpid()}.part"
    part.write_text(json.dumps(ctx.settings, indent=2), encoding="utf-8")
    os.replace(part, ctx.data_dir / "settings.json")


def texts(event):
    return {k: v.strip() for k, v in event.values.items() if isinstance(v, str)}


def show_form(ctx, which):
    for name in ctx.forms:
        ctx.forms[name] = name == which and not ctx.forms[name]
        ctx.update(name, visible=ctx.forms[name])


@plugin.on("new", "click")
def new(ctx, event):
    show_form(ctx, "connect")


@plugin.on("defaults", "click")
def defaults(ctx, event):
    show_form(ctx, "settings")


@plugin.on("settings", "submit")
def save_defaults(ctx, event):
    values = texts(event)
    values["legacy"] = "yes" if event.values.get("legacy") else ""
    sessions.parse_jump(values["jump"])
    if values["key"] and not pathlib.Path(values["key"]).expanduser().is_file():
        raise ValueError(f"There is no file {values['key']}")
    save_settings(ctx, **values)
    show_form(ctx, None)
    ctx.status("Saved. Used where a session doesn't say otherwise.")


@plugin.on("connect", "submit")
def connect_to(ctx, event):
    values = texts(event)
    if values["key"] and not pathlib.Path(values["key"]).expanduser().is_file():
        raise ValueError(f"There is no file {values['key']}")
    jump, direct = sessions.parse_jump(values["jump"])
    connect(ctx, sessions.Target(sessions.parse_hop(values["host"]), key_file=values["key"],
                                 jump=jump, direct=direct,
                                 password_only=values.get("login") == PASSWORD,
                                 legacy=bool(event.values.get("legacy"))))


@plugin.on("file", "click")
def session_file(ctx, event):
    path = ctx.pick_file("Open a Session File")
    if path is None:
        return
    ctx.targets = sessions.load(path)
    save_settings(ctx, sessions=str(path))
    ctx.refresh("sessions")
    ctx.forms["connect"] = True
    show_form(ctx, "connect")  # out of the tree's way
    ctx.status(f"{len(ctx.targets)} sessions from {path.name}")


@plugin.children("sessions")
def children(ctx, key):
    # A session's key is its place in the list.
    if key is None:
        return [node(f, f) for f in dict.fromkeys(t.folder for t in ctx.targets)]
    return [node(i, t.name if t.name == t.hop.host else f"{t.name} ({t.hop.host})", leaf=True,
                 menu=[CONNECT, WITH_PASSWORD, WITH_LEGACY, FORGET])
            for i, t in enumerate(ctx.targets) if t.folder == key]


@plugin.on("sessions", "activate")
def activated(ctx, event):
    if isinstance(event.node, int):
        connect(ctx, ctx.targets[event.node])


@plugin.on("sessions", "menu")
def menu(ctx, event):
    target = ctx.targets[event.node]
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


def connect(ctx, target):
    old = ctx.session
    if old and not old.over:
        if old.channel is not None and not ctx.confirm(
                f"Disconnect from {old.where.hop} and connect to {target.hop}?\n\nFor both, open "
                "another SSH tab from View \u2192 Plugins.", ok="Disconnect"):
            return
        ctx.session = None
        old.close()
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
