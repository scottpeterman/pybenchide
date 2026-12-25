"""A pretend pybenchide, to test a plugin by itself. No Qt.

    from pybenchide_plugin.testing import FakeApp

    def test_a_query(tmp_path):
        with FakeApp("path/to/plugin/main.py", tmp_path) as app:
            app.event("query", "run", text="select 1 as n")
            assert app.rows("result") == [[1]]

An error the plugin answers with is raised as RpcError.
"""
import base64
import os
import pathlib
import subprocess
import sys
import tempfile
import threading
import time

from . import PROTOCOL, _wire
from ._wire import RpcError

__all__ = ["FakeApp", "RpcError"]


class Pending:
    """A request that has been sent. wait() for its answer, or cancel()."""

    def __init__(self, app, ident):
        self._app, self.id, self.answer = app, ident, None

    def cancel(self):
        self._app._wire.send({"method": "$/cancelRequest", "params": {"id": self.id}})

    def wait(self, timeout=30):
        self._app.wait(lambda: self.answer is not None, timeout, "an answer")
        if "error" in self.answer:
            raise RpcError(self.answer["error"]["code"], self.answer["error"]["message"])
        return self.answer.get("result")


class FakeApp:
    def __init__(self, main, data_dir, python=sys.executable, project_dir=None, dark=False,
                 app_version="9999"):
        self.root = None    # the last ui/set
        self.parts = {}     # id -> its properties, updates applied
        self.tab = {}       # title, status, error, busy
        self.output = {}    # id -> bytes a terminal was sent
        self.show_output = True  # False: a terminal too busy to show any more
        self.asked = []     # (method, params) of each host/ request
        # What the "user" answers. A value, or a function of the params.
        self.answers = {"host/message": None, "host/confirm": True, "host/pickFile": None,
                        "host/openFile": None}
        self._changed = threading.Condition()
        self._pending = {}
        self._next_id = 1
        self._stderr = tempfile.TemporaryFile()
        package = str(pathlib.Path(__file__).resolve().parent.parent)
        self.process = subprocess.Popen(
            [str(python), "-B", "-m", "pybenchide_plugin", os.path.abspath(main)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self._stderr,
            cwd=data_dir, env={**os.environ, "PYTHONPATH": package, "PYTHONUTF8": "1"})
        self._wire = _wire.Wire(self.process.stdout, self.process.stdin)
        self._reader = threading.Thread(target=self._read, daemon=True)
        self._reader.start()
        try:
            self.info = self.request("initialize", {
                "protocol": PROTOCOL, "app": {"name": "pybenchide", "version": app_version},
                "dataDir": str(data_dir), "projectDir": str(project_dir) if project_dir else None,
                "appearance": "dark" if dark else "light"}).wait()
            # The first screen, or on_start's error.
            self.wait(lambda: self.root is not None or self.tab.get("error"), 30, "a screen")
        except BaseException:
            self.kill()
            raise

    # --- what a user does ---

    def event(self, id, name, **data):
        """Does it, and waits for the handler to finish."""
        return self.send_event(id, name, **data).wait()

    def send_event(self, id, name, **data):
        """Does it, without waiting. Returns a Pending."""
        return self.request("ui/event", {"id": id, "event": name, "data": data})

    def open(self, path):
        """Opens a file in the plugin, and waits for it to have done that."""
        return self.request("file/open", {"path": str(path)}).wait()

    def children(self, id, node=None):
        return self.request("tree/children", {"id": id, "node": node}).wait()["nodes"]

    def columns(self, id):
        return [c["name"] for c in self.parts[id].get("columns", [])]

    def page(self, id, offset=0, limit=200):
        """{"rows": [...], "more": bool}, as pybenchide gets it."""
        return self.request("table/rows", {"id": id, "version": self.parts[id].get("version"),
                                           "offset": offset, "limit": limit}).wait()

    def rows(self, id, offset=0, limit=200):
        return self.page(id, offset, limit)["rows"]

    def cell(self, id, row, column):
        """The whole value, as opening the cell shows it."""
        return self.request("table/cell", {"id": id, "version": self.parts[id].get("version"),
                                           "row": row, "column": column}).wait()["text"]

    def type(self, id, text):
        """Types (or pastes) into a terminal."""
        data = text.encode("utf-8") if isinstance(text, str) else text
        self.notify("terminal/input", {"id": id, "data": base64.b64encode(data).decode("ascii")})

    def resize(self, id, cols, rows):
        self.notify("terminal/resize", {"id": id, "cols": cols, "rows": rows})

    def wait_output(self, id, text, timeout=30):
        data = text.encode("utf-8") if isinstance(text, str) else text
        self.wait(lambda: data in self.output.get(id, b""), timeout, f"{text!r} in {id}")

    # --- underneath ---

    @property
    def stderr(self):
        self._stderr.seek(0)
        return self._stderr.read().decode("utf-8", "replace")

    def request(self, method, params):
        with self._changed:
            pending = Pending(self, self._next_id)
            self._next_id += 1
            self._pending[pending.id] = pending
        self._wire.send({"id": pending.id, "method": method, "params": params})
        return pending

    def notify(self, method, params):
        self._wire.send({"method": method, "params": params})

    def wait(self, done, timeout=30, what="that"):
        end = time.monotonic() + timeout
        with self._changed:
            while not done():
                if not self._reader.is_alive():
                    raise AssertionError(f"the plugin ended while waiting for {what}:\n{self.stderr}")
                if time.monotonic() > end:
                    raise AssertionError(f"no {what} in {timeout} s; stderr:\n{self.stderr}")
                self._changed.wait(0.1)

    def close(self):
        """Closes the tab, as pybenchide does. Returns the exit code."""
        if self.process.poll() is None:
            try:
                self.request("shutdown", {}).wait(5)
                self.notify("exit", {})
                self.process.wait(5)
            except (AssertionError, OSError, subprocess.TimeoutExpired):
                pass
        return self.kill()

    def kill(self):
        if self.process.poll() is None:
            self.process.kill()
        code = self.process.wait()
        self._reader.join(5)
        for f in (self.process.stdin, self.process.stdout):
            try:
                f.close()
            except OSError:
                pass
        return code

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
        self._stderr.close()

    def _read(self):
        try:
            while (msg := self._wire.receive()) is not None:
                with self._changed:
                    self._handle(msg)
                    self._changed.notify_all()
        except (OSError, ValueError):
            pass

    def _handle(self, msg):
        method, params = msg.get("method"), msg.get("params") or {}
        if method is None:
            pending = self._pending.pop(msg.get("id"), None)
            if pending:
                pending.answer = msg
        elif method == "ui/set":
            self.root = params["root"]
            self.parts = {}
            self._collect(self.root)
            for id, part in self.parts.items():
                if part["type"] == "terminal":
                    self.resize(id, 80, 24)
        elif method == "ui/update":
            if params["id"] not in self.parts:
                raise ValueError(f"ui/update for {params['id']!r}, which is not on the screen")
            self.parts[params["id"]].update(params)
        elif method == "terminal/output":
            data = base64.b64decode(params["data"])
            self.output[params["id"]] = self.output.get(params["id"], b"") + data
            if self.show_output:
                self.notify("terminal/ack", {"id": params["id"], "bytes": len(data)})
        elif method == "tab/update":
            self.tab.update(params)
        elif method in self.answers:
            self.asked.append((method, params))
            answer = self.answers[method]
            self._wire.send({"id": msg["id"],
                             "result": answer(params) if callable(answer) else answer})
        elif "id" in msg:
            self._wire.send({"id": msg["id"], "error": {"code": _wire.NOT_FOUND,
                                                        "message": f"not supported: {method}"}})

    def _collect(self, part):
        if "id" in part:
            self.parts[part["id"]] = dict(part)
        for child in part.get("children", ()):
            self._collect(child)
