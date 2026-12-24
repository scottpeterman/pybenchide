"""A terminal part, seen from the plugin: bytes out with a limit on how many are
under way, and what the user types, in order, on a thread of its own."""
import base64
import queue
import threading
import traceback

from ._wire import CANCELLED, RpcError

# Sent and not yet shown. Small, so that Ctrl+C in a flood is soon seen to work;
# far more than a pipe needs to be kept full.
WINDOW = 256 * 1024
_CHUNK = 16 * 1024


class Terminal:
    """ctx.terminal(id)."""

    def __init__(self, plugin, id):
        self._plugin, self._id = plugin, id
        self._changed = threading.Condition()
        self._out = 0          # bytes sent and not yet shown
        self._size = None
        self._typed = None     # the queue, once there is something for it

    def write(self, data):
        """Shows bytes (or text). Waits while the terminal has enough to do, so
        stop reading from the far end by not calling recv() until it returns.
        Raises RpcError if the tab closes, or the handler is stopped."""
        if isinstance(data, str):
            data = data.encode("utf-8")
        view = memoryview(data)
        for at in range(0, len(view), _CHUNK):
            part = view[at:at + _CHUNK]
            with self._changed:
                while self._out >= WINDOW:
                    self._check()
                    self._changed.wait(0.2)
                self._check()
                self._out += len(part)
            self._plugin._notify("terminal/output",
                                 {"id": self._id, "data": base64.b64encode(part).decode("ascii")})

    @property
    def size(self):
        """(columns, rows). Waits a moment for the first one after ctx.show()."""
        with self._changed:
            self._changed.wait_for(lambda: self._size or self._plugin._closing, 2)
            return self._size or (80, 24)

    def focus(self):
        self._plugin._notify("ui/update", {"id": self._id, "focus": True})

    # --- from the wire ---

    def _check(self):
        job = getattr(self._plugin._running, "job", None)
        if self._plugin._closing or (job and job.cancelled):
            raise RpcError(CANCELLED, "stopped")

    def _shown_again(self):  # a new screen: what was under way went with the old
        with self._changed:
            self._out = 0
            self._size = None
            self._changed.notify_all()

    def _ack(self, count):
        with self._changed:
            self._out = max(0, self._out - count)
            self._changed.notify_all()

    def _resized(self, cols, rows, call):
        with self._changed:
            self._size = (cols, rows)
            self._changed.notify_all()
        if call:
            self._later(lambda: call(self._plugin._ctx, cols, rows))

    def _input(self, data, call):
        if call:
            data = base64.b64decode(data)
            self._later(lambda: call(self._plugin._ctx, data))

    def _later(self, work):
        if self._typed is None:
            self._typed = queue.SimpleQueue()
            threading.Thread(target=self._work, daemon=True, name=f"terminal {self._id}").start()
        self._typed.put(work)

    def _work(self):
        while True:
            work = self._typed.get()
            try:
                work()
            except BaseException as e:  # one bad key must not make the rest dead
                if self._plugin._closing:
                    return
                traceback.print_exc()
                self._plugin._notify("tab/update", {"status": str(e) or type(e).__name__,
                                                    "error": True})
