"""Rows for a table part, read from a cursor as pages are asked for."""
import datetime
import decimal
import itertools
import math
import threading

CELL_LIMIT = 1000        # characters of a cell sent with its row
WHOLE_LIMIT = 2_000_000  # and when the cell is opened
PAGE_LIMIT = 1000        # rows in one answer
FIRST_READ = 200         # rows read before show_cursor() returns
_READ = 500              # rows per fetchmany(), between looks at `cancelled`
_JSON_INT = 1 << 53      # past this, a JSON number loses digits


def _text(value):
    if isinstance(value, (datetime.datetime, datetime.date, datetime.time)):
        return value.isoformat(" ") if isinstance(value, datetime.datetime) else value.isoformat()
    return str(value)


def cell(value):
    """A database value as JSON can carry it, with no digits lost."""
    if value is None or isinstance(value, bool):
        return value
    if isinstance(value, int):
        return value if -_JSON_INT <= value <= _JSON_INT else str(value)
    if isinstance(value, float):
        return value if math.isfinite(value) else str(value)
    if isinstance(value, (bytes, bytearray, memoryview)):
        return f"<{memoryview(value).nbytes} bytes>"
    text = _text(value)
    return text if len(text) <= CELL_LIMIT else text[:CELL_LIMIT] + "\u2026"


def whole(value):
    """The same value as text, for the window that opens on one cell."""
    if value is None:
        return None
    if isinstance(value, (bytes, bytearray, memoryview)):
        return bytes(value[:WHOLE_LIMIT // 3]).hex(" ")
    return _text(value)[:WHOLE_LIMIT]


def _is_number(value):
    return isinstance(value, (int, float, decimal.Decimal)) and not isinstance(value, bool)


class Source:
    """One result: the rows read so far, and where the rest come from."""

    def __init__(self, names, read, total=None, cancel=()):
        self.names = names
        self.total = total
        self.cancel = tuple(cancel)  # what stops a read that is under way
        self._read = read            # read(n) -> up to n rows; fewer is not the end, none is
        self._rows = []
        self._done = False
        self._lock = threading.Lock()

    def fill(self, count, cancelled):
        """Reads until `count` rows are held, or there are no more."""
        with self._lock:
            while len(self._rows) < count and not self._done and not cancelled():
                got = self._read(min(_READ, count - len(self._rows)))
                if got:
                    self._rows.extend(got)
                else:
                    self._done = True

    def columns(self):
        out = []
        for i, name in enumerate(self.names):
            values = [r[i] for r in self._rows[:FIRST_READ] if r[i] is not None]
            number = bool(values) and all(map(_is_number, values))
            out.append({"name": str(name), "kind": "number" if number else "text"})
        return out

    def page(self, offset, limit, cancelled):
        offset, limit = max(0, offset), max(0, min(limit, PAGE_LIMIT))
        # One more than asked for, to know whether there are more.
        self.fill(offset + limit + 1, cancelled)
        rows = self._rows[offset:offset + limit]
        # `count` is how many rows there are to scroll through so far. Asking
        # for a page far ahead reads up to it, and says how far that got.
        return {"rows": [[cell(v) for v in r] for r in rows], "count": len(self._rows),
                "more": not self._done}

    def value(self, row, col):
        return whole(self._rows[row][col])


def cursor_source(cursor, cancel):
    names = [d[0] for d in cursor.description]
    return Source(names, cursor.fetchmany, cancel=cancel)


def rows_source(names, rows, cancel):
    rows_iter = iter(rows)
    total = len(rows) if hasattr(rows, "__len__") else None
    return Source(list(names), lambda n: list(itertools.islice(rows_iter, n)), total, cancel)
