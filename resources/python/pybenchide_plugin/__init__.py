"""Write a pybenchide plugin: a program that shows itself in a tab.

    import sqlite3
    from pybenchide_plugin import Plugin, column, editor, table

    plugin = Plugin()

    @plugin.on_start
    def start(ctx):
        ctx.db = sqlite3.connect(ctx.data_dir / "scratch.db", check_same_thread=False)
        ctx.show(column(editor("query", language="sql"), table("result")))

    @plugin.on("query", "run")
    def run(ctx, event):
        ctx.on_cancel(ctx.db.interrupt)
        ctx.table("result").show_cursor(ctx.db.execute(event.text))

    plugin.run()

Handlers run on worker threads, one at a time for each part, so a slow one
does not hold up the tab. A tree's children() is apart from its events, which
don't wait for it. Whatever the user does after selecting something waits for
the `select` handlers, so what they noted down is there; keep those quick.
The guide to writing one is pybenchide's docs/PLUGINS.md.

Standard library only: this runs in the plugin's own venv.
"""
import collections
import os
import pathlib
import platform
import sys
import threading
import traceback

from . import _table, _terminal, _wire
from ._parts import (button, check_screen, column, document, editor, field, form, image, label, node, row, split,
                     table, terminal, tree)
from ._wire import RpcError

__all__ = ["Plugin", "Context", "Event", "RpcError", "PROTOCOL", "button", "column", "document", "editor",
           "field", "form", "image", "label", "node", "row", "split", "table", "terminal",
           "tree"]

PROTOCOL = 1


class Event:
    """What the user did. What it carries depends on the part: event.text,
    event.selection and event.cursor (characters before the caret) from an
    editor, event.values from a form, event.node from
    a tree, event.row from a table, event.item from a menu."""

    def __init__(self, id, name, data):
        self.id, self.name, self.data = id, name, data

    def __getattr__(self, key):
        try:
            return self.__dict__["data"][key]
        except KeyError:
            raise AttributeError(f"the {self.name!r} event of {self.id!r} has no {key!r}") from None


class _Job:
    """One handler call. `request` is the id to answer, None for on_start."""

    def __init__(self, work, request=None):
        self.work = work
        self.request = request
        self.cancelled = False
        self.on_cancel = []
        self.after = ()                # jobs that have to have ended first
        self.done = threading.Event()


class Context:
    """The tab, as the plugin sees it. One for the life of the process; put
    your own things on it (ctx.db = ...)."""

    def __init__(self, plugin, params):
        self._plugin = plugin
        self._tables = {}
        self._terminals = {}
        self._versions = collections.Counter()
        self.data_dir = pathlib.Path(params["dataDir"])
        project = params.get("projectDir")
        self.project_dir = pathlib.Path(project) if project else None
        self.dark = params.get("appearance") == "dark"
        self.app_version = params.get("app", {}).get("version", "")

    # --- the screen ---

    def show(self, part):
        """Replaces the whole screen."""
        check_screen(part)
        with self._plugin._lock:
            self._tables.clear()
            terminals = list(self._terminals.values())
        for t in terminals:
            t._shown_again()
        self._plugin._notify("ui/set", {"root": part})

    def update(self, id, **props):
        """Changes some properties of one part: ctx.update("go", text="Stop")."""
        self._plugin._notify("ui/update", {"id": id, **props})

    def table(self, id):
        return Table(self, id)

    def terminal(self, id):
        with self._plugin._lock:
            if id not in self._terminals:
                self._terminals[id] = _terminal.Terminal(self._plugin, id)
            return self._terminals[id]

    def refresh(self, id, node=None):
        """Asks the tree to load a node's children again, or all of it."""
        self.update(id, reload=node)

    # --- the tab ---

    def title(self, text):
        self._plugin._notify("tab/update", {"title": text})

    def status(self, text, error=False):
        self._plugin._notify("tab/update", {"status": text, "error": error})

    def busy(self, on):
        """For work that outlives a handler, such as an open connection:
        closing the tab asks first. A running handler counts by itself."""
        self._plugin._notify("tab/update", {"busy": bool(on)})

    # --- the user; each of these waits for the answer ---

    def message(self, text, error=False):
        self._plugin._request("host/message", {"text": text, "error": error})

    def confirm(self, text, ok="OK"):
        """True if the user agreed."""
        return self._plugin._request("host/confirm", {"text": text, "ok": ok}) is True

    def pick_file(self, title="", save=False, folder=False):
        """The path chosen, or None."""
        path = self._plugin._request("host/pickFile",
                                     {"title": title, "save": save, "folder": folder})
        return pathlib.Path(path) if path else None

    def open_file(self, path, line=1):
        """Opens a file in an editor tab of pybenchide."""
        self._plugin._request("host/openFile", {"path": str(pathlib.Path(path).absolute()),
                                                "line": line})

    # --- the handler that is running ---

    @property
    def cancelled(self):
        """True once the user has stopped the handler this is read in."""
        job = getattr(self._plugin._running, "job", None)
        return job is not None and job.cancelled

    def on_cancel(self, call):
        """Something to call if the user stops this handler, such as
        connection.interrupt. It is called on another thread. A result shown
        by the handler keeps it, for stopping the reading of a later page."""
        job = getattr(self._plugin._running, "job", None)
        if job is None:
            raise RuntimeError("on_cancel() is for use inside a handler")
        self._plugin._add_cancel(job, call)


class Table:
    def __init__(self, ctx, id):
        self._ctx, self._id = ctx, id

    def show_cursor(self, cursor):
        """Shows a DB-API cursor's rows, read as the user scrolls. False, with
        the table emptied, when the statement returned no rows to read (an
        INSERT, say). What has been read is kept in memory."""
        if cursor.description is None:
            self.clear()
            return False
        self._show(_table.cursor_source(cursor, self._cancels()))
        return True

    def show_rows(self, columns, rows):
        """Shows rows you have: a list, or a generator to read as needed."""
        self._show(_table.rows_source(columns, rows, self._cancels()))

    def clear(self):
        self._show(_table.rows_source([], [], ()))

    @property
    def version(self):
        """Of the result shown now. An `edit` or `menu` event has the version
        it was made in: with another one, event.row is a row of something else."""
        with self._ctx._plugin._lock:
            return self._ctx._versions[self._id]

    def editable(self, columns):
        """The columns, by number, whose values can be typed over. An `edit`
        event then has row, column, value (always text) and version. Nothing
        changes on the screen until changed() is called."""
        self._ctx.update(self._id, editable=list(columns))

    def changed(self, *rows):
        """These rows, by number, are to be read again. show_rows() given lists
        reads the same lists, so change those first."""
        self._ctx.update(self._id, changed=list(rows))

    def _cancels(self):
        job = getattr(self._ctx._plugin._running, "job", None)
        return tuple(job.on_cancel) if job else ()

    def _show(self, source):
        # The first rows are read here, in the handler: that is where a slow
        # query is slow, so it can be stopped and its errors land in the
        # handler. It also gives the columns their kinds.
        source.fill(_table.FIRST_READ, lambda: self._ctx.cancelled)
        if self._ctx.cancelled:
            return
        ctx = self._ctx
        with ctx._plugin._lock:
            ctx._versions[self._id] += 1
            version = ctx._versions[self._id]
            ctx._tables[self._id] = (version, source)
        ctx.update(self._id, version=version, total=source.total, columns=source.columns())


class Plugin:
    def __init__(self):
        self._start = None
        self._stop = None
        self._appearance = None
        self._open = None
        self._handlers = {}
        self._children = {}
        self._input = {}
        self._resize = {}
        self._wire = None
        self._ctx = None
        self._lock = threading.RLock()
        self._running = threading.local()
        self._queues = {}   # part id -> deque of _Job; there while its thread runs.
                            # (id, "children") is a tree's, for filling it
        self._jobs = {}     # request id -> _Job
        self._selects = []  # the `select` jobs that have not ended
        self._waiting = {}  # our request id -> [Event, answer]
        self._next_id = 1
        self._closing = False

    # --- what a plugin registers ---

    def on_start(self, call):
        """call(ctx), once. Show the first screen here."""
        self._start = call
        return call

    def on_stop(self, call):
        """call(ctx), when the tab closes. There are two seconds, no more."""
        self._stop = call
        return call

    def on_appearance(self, call):
        """call(ctx), when light or dark changed: see ctx.dark."""
        self._appearance = call
        return call

    def on_open(self, call):
        """call(ctx, path), when the user opens a file in this plugin. For one
        whose plugin.json has "opens". Comes after on_start."""
        self._open = call
        return call

    def on(self, id, event):
        """@plugin.on("go", "click"): call(ctx, event)."""
        def register(call):
            self._handlers[id, event] = call
            return call
        return register

    def children(self, id):
        """@plugin.children("schema"): call(ctx, key) returns the node()s under
        `key`, or the top ones when it is None."""
        def register(call):
            self._children[id] = call
            return call
        return register

    def on_input(self, id):
        """@plugin.on_input("term"): call(ctx, data) with the bytes typed or
        pasted, in order, on a thread that only does this."""
        def register(call):
            self._input[id] = call
            return call
        return register

    def on_resize(self, id):
        """@plugin.on_resize("term"): call(ctx, columns, rows)."""
        def register(call):
            self._resize[id] = call
            return call
        return register

    # --- the loop ---

    def run(self):
        """Talks to pybenchide until the tab closes. The last line of main.py."""
        self._wire = _wire.claim_stdio()
        try:
            while (msg := self._wire.receive()) is not None:
                if msg.get("method") == "exit":
                    break
                self._handle(msg)
        except (OSError, ValueError):
            traceback.print_exc()
        self._close()
        sys.stderr.flush()
        # Not sys.exit(): a worker stuck in a C library would hold it up.
        os._exit(0)

    def _handle(self, msg):
        method, ident, params = msg.get("method"), msg.get("id"), msg.get("params") or {}
        if method is None:
            with self._lock:
                waiting = self._waiting.pop(ident, None)
            if waiting:
                waiting[1] = msg
                waiting[0].set()
        elif method == "initialize":
            self._ctx = Context(self, params)
            self._wire.send({"id": ident, "result": {"protocol": PROTOCOL,
                                                     "python": platform.python_version()}})
            if self._start:
                self._queue("", _Job(lambda: self._start(self._ctx)))
        elif method == "shutdown":
            self._close()
            self._wire.send({"id": ident, "result": None})
        elif method == "$/cancelRequest":
            self._cancel(params.get("id"))
        elif method == "appearance":
            self._ctx.dark = params.get("appearance") == "dark"
            if self._appearance:
                self._queue("", _Job(lambda: self._appearance(self._ctx)))
        elif method == "ui/event":
            part, name = params.get("id"), params.get("event")
            call = self._handlers.get((part, name))
            if call is None:  # nobody asked to know
                self._wire.send({"id": ident, "result": None})
            else:
                event = Event(part, name, params.get("data") or {})
                job = _Job(lambda: self._call_event(call, event), ident)
                # Only ever on what came before, so nothing waits in a circle.
                if name == "select":
                    with self._lock:
                        self._selects.append(job)
                else:
                    with self._lock:
                        job.after = tuple(self._selects)
                self._queue(part, job)
        elif method == "file/open":
            if self._open is None:
                self._refuse(ident, "this plugin doesn't open files")
            else:
                path = pathlib.Path(params["path"])
                self._queue("", _Job(lambda: self._call_open(path), ident))
        elif method == "tree/children":
            part, key = params.get("id"), params.get("node")
            call = self._children.get(part)
            if call is None:
                self._refuse(ident, f"nothing fills the tree {part!r}")
            else:
                # Not in the tree's own queue: a click in it would not be known
                # of until a slow folder had been read.
                self._queue((part, "children"),
                            _Job(lambda: {"nodes": list(call(self._ctx, key))}, ident))
        elif method in ("table/rows", "table/cell"):
            job = _Job(lambda: self._table_answer(method, params), ident)
            with self._lock:
                held = self._ctx._tables.get(params.get("id"))
            if held:
                job.on_cancel.extend(held[1].cancel)
            self._queue(params.get("id"), job)
        elif method == "terminal/ack":
            self._ctx.terminal(params["id"])._ack(params["bytes"])
        elif method == "terminal/input":
            self._ctx.terminal(params["id"])._input(params["data"], self._input.get(params["id"]))
        elif method == "terminal/resize":
            self._ctx.terminal(params["id"])._resized(params["cols"], params["rows"],
                                                      self._resize.get(params["id"]))
        elif ident is not None:
            self._refuse(ident, f"not supported: {method}", _wire.NOT_FOUND)

    def _call_open(self, path):
        self._open(self._ctx, path)

    def _call_event(self, call, event):
        call(self._ctx, event)  # what it returns is nobody's business

    def _table_answer(self, method, params):
        with self._lock:
            version, source = self._ctx._tables.get(params["id"], (None, None))
        if source is None or version != params.get("version"):
            return {"stale": True}
        if method == "table/cell":
            return {"text": source.value(params["row"], params["column"])}
        return source.page(params.get("offset", 0), params.get("limit", 200),
                           lambda: self._ctx.cancelled)

    # --- workers: a thread for each part that has something to do ---

    def _queue(self, part, job):
        with self._lock:
            if job.request is not None:
                self._jobs[job.request] = job
            queue = self._queues.get(part)
            if queue is not None:
                queue.append(job)
                return
            self._queues[part] = collections.deque([job])
        threading.Thread(target=self._work, args=(part,), daemon=True,
                         name=f"part {part}" if part else "plugin").start()

    def _work(self, part):
        while True:
            with self._lock:
                queue = self._queues[part]
                if not queue:
                    del self._queues[part]
                    return
                job = queue.popleft()
            try:
                self._run_job(job)
            finally:
                with self._lock:
                    if job in self._selects:
                        self._selects.remove(job)
                job.done.set()

    def _run_job(self, job):
        error = result = None
        for earlier in job.after:
            while not job.cancelled and not earlier.done.wait(0.05):
                pass
        job.after = ()
        if not job.cancelled:
            self._running.job = job
            try:
                result = job.work()
            except BaseException as e:  # sys.exit() too, or the user waits for ever
                error = e
            finally:
                self._running.job = None
        with self._lock:
            self._jobs.pop(job.request, None)
            cancelled = job.cancelled
        if self._closing:
            return
        if cancelled:
            # Whatever it raised is most likely the interruption itself.
            self._refuse(job.request, "stopped", _wire.CANCELLED)
        elif error is not None:
            traceback.print_exception(type(error), error, error.__traceback__)
            text = str(error) or type(error).__name__
            if job.request is None:
                self._notify("tab/update", {"status": text, "error": True})
            else:
                self._refuse(job.request, text)
        elif job.request is not None:
            try:
                self._wire.send({"id": job.request, "result": result})
            except (TypeError, ValueError) as e:  # a node() with something JSON can't hold
                traceback.print_exc()
                self._refuse(job.request, str(e))

    def _add_cancel(self, job, call):
        with self._lock:
            if not job.cancelled:
                job.on_cancel.append(call)
                return
        call()  # stopped already, between the query and this line

    def _cancel(self, request):
        with self._lock:
            job = self._jobs.get(request)
            if job is None or job.cancelled:
                return
            job.cancelled = True
            # One still waiting its turn has nothing to interrupt, and calling
            # its on_cancel would stop somebody else's work.
            calls = [] if any(job in q for q in self._queues.values()) else list(job.on_cancel)
        self._call_all(calls)

    @staticmethod
    def _call_all(calls):
        for call in calls:
            try:
                call()
            except Exception:
                traceback.print_exc()

    def _close(self):
        with self._lock:
            if self._closing:
                return
            self._closing = True
            jobs, waiting = list(self._jobs.values()), list(self._waiting.values())
            self._waiting.clear()
        for job in jobs:
            job.cancelled = True
            self._call_all(job.on_cancel)
        for w in waiting:
            w[0].set()
        if self._stop and self._ctx:
            self._call_all([lambda: self._stop(self._ctx)])

    # --- sending ---

    def _refuse(self, ident, message, code=_wire.FAILED):
        if ident is not None:
            self._wire.send({"id": ident, "error": {"code": code, "message": message}})

    def _notify(self, method, params):
        if not self._closing:
            self._wire.send({"method": method, "params": params})

    def _request(self, method, params):
        done = [threading.Event(), None]
        with self._lock:
            if self._closing:
                raise RpcError(_wire.CANCELLED, "the tab is closing")
            ident = self._next_id
            self._next_id += 1
            self._waiting[ident] = done
        self._wire.send({"id": ident, "method": method, "params": params})
        done[0].wait()
        if done[1] is None:
            raise RpcError(_wire.CANCELLED, "the tab is closing")
        if "error" in done[1]:
            raise RpcError(done[1]["error"].get("code", _wire.FAILED),
                           done[1]["error"].get("message", ""))
        return done[1].get("result")
