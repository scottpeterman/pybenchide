"""A result, held here as well as shown: the table reads it as it is scrolled,
an export reads it to the end, and a change is made to a row of it."""
import csv
import os
import threading

READ = 200  # rows at a time


class Result:
    """The rows read so far from `cursor`, each a list, which the table's own
    copy of the result holds too: a value changed here is changed there."""

    def __init__(self, cursor, sql, origin=None):
        self.sql, self.origin = sql, origin
        self.names = [d[0] for d in cursor.description]
        self.keys = [] if origin else None  # each row's, taken off its end
        if origin:
            self.names = self.names[:-len(origin.keys)]
        self.rows = []
        self.version = None  # the table's, once it is shown
        self._cursor, self._error, self._done = cursor, None, False
        self._lock = threading.Lock()

    def fill(self, count):
        with self._lock:
            while len(self.rows) < count and not self._done:
                if self._error:  # a cursor that was interrupted would say: no more rows
                    raise RuntimeError(f"The rest was not read ({self._error}). Run it again.")
                try:
                    got = self._cursor.fetchmany(READ)
                except Exception as e:
                    self._error = e
                    raise
                if self.origin:
                    n = len(self.names)
                    self.keys.extend(r[n:] for r in got)
                    got = [r[:n] for r in got]
                self.rows.extend(map(list, got))
                self._done = not got

    def __iter__(self):
        return _Rows(self)


class _Rows:
    # Not a generator: that ends at its first error, and is then an empty one.
    def __init__(self, result):
        self._result, self._at = result, 0

    def __iter__(self):
        return self

    def __next__(self):
        rows = self._result.rows
        if self._at >= len(rows):
            self._result.fill(self._at + 1)
            if self._at >= len(rows):
                raise StopIteration
        self._at += 1
        return rows[self._at - 1]


def _plain(value):
    return value.hex() if isinstance(value, bytes) else value  # None is written as nothing


def export(result, path, cancelled):
    """Writes it all to a CSV file. Returns how many rows, or None if stopped."""
    part = path.with_name(f"{path.name}.{os.getpid()}.part")
    count = 0
    try:
        with part.open("w", encoding="utf-8", newline="") as f:
            out = csv.writer(f)
            out.writerow(result.names)
            for row in result:
                if count % 500 == 0 and cancelled():
                    return None
                out.writerow(map(_plain, row))
                count += 1
        os.replace(part, path)
        return count
    finally:
        part.unlink(missing_ok=True)
