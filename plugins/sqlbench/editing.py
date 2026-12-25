"""Changing one value of a result: whether that can be done, and doing it.

A result can be changed only when each of its rows is one row of one table, and
which one is known. SQLite can say where a column came from, but Python's
module does not pass that on, so the statement is read instead: a plain SELECT
of columns, or *, from one table. Anything else is left alone, even if it
could be argued for. The statement is then run with the row's key after the
columns, where it moves nothing that ORDER BY 2 counts.
"""
import dataclasses
import math
import re

import sqlite

LONGEST = 2_000_000  # characters pybenchide is sent of a value: longer ones come cut
_TOKEN = re.compile(r"""(?P<space>\s+|--[^\n]*|/\*.*?(?:\*/|\Z))
    |(?P<quoted>"(?:[^"]|"")*"|`(?:[^`]|``)*`|\[[^\]]*\])
    |(?P<string>'(?:[^']|'')*')
    |(?P<word>[^\W\d][\w$]*)
    |(?P<other>\d[\w.]*|.)""", re.X | re.S)
_AFTER_TABLE = {"where", "order", "limit"}
# With one of these outside parentheses, a row is not one of the table's, or
# not only one table's.
_NOT_PLAIN = {"join", "group", "having", "union", "intersect", "except", "window", "select",
              "from", "values", "indexed", "not"}


@dataclasses.dataclass
class Origin:
    """Where a result's rows are from."""
    table: str
    columns: list   # the table's name for each column shown
    declared: list  # and its type
    fixed: list     # and why it can't be changed, or ""
    keys: list      # what names a row
    sql: str        # the statement, with the keys after the columns

    def editable(self):
        return [i for i, why in enumerate(self.fixed) if not why]


def _tokens(sql):
    depth, out = 0, []
    for m in _TOKEN.finditer(sql):
        kind, text = m.lastgroup, m.group()
        if kind == "space":
            continue
        if text == ")":
            depth -= 1
        out.append((kind, text, m.start(), depth))
        if text == "(":
            depth += 1
    return out


def _name(token):
    kind, text = token[:2]
    if kind == "word":
        return text
    if kind == "quoted":
        return text[1:-1].replace(text[0] * 2, text[0]) if text[0] != "[" else text[1:-1]
    return None


def origin(db, sql):
    """An Origin, or None if the rows of `sql` can't be told to be a table's."""
    tokens = _tokens(sql)
    while tokens and tokens[-1][1] == ";":
        tokens.pop()
    words = [t[1].lower() if t[0] == "word" and t[3] == 0 else None for t in tokens]
    if not words or words[0] != "select" or "from" not in words or any(
            t[1] == ";" for t in tokens):
        return None
    at = words.index("from")
    if at + 1 >= len(tokens) or (table := _name(tokens[at + 1])) is None:
        return None
    rest, called = at + 2, table
    if rest < len(tokens) and words[rest] == "as":
        rest += 1
        if rest >= len(tokens):
            return None
    if rest < len(tokens) and words[rest] not in _AFTER_TABLE:
        if (called := _name(tokens[rest])) is None or words[rest] in _NOT_PLAIN:
            return None
        rest += 1
    if rest < len(tokens) and words[rest] not in _AFTER_TABLE:
        return None  # a comma, a join, a function's arguments
    # `not` is as good in a WHERE as in NOT INDEXED, which comes before it.
    if set(words[rest:]) & (_NOT_PLAIN - {"not"}):
        return None

    found = db.execute("select name, sql from sqlite_master where type = 'table' "
                       "and name = ? collate nocase", (table,)).fetchone()
    if found is None or not found[1] or found[1].lower().startswith("create virtual"):
        return None
    if db.execute("select 1 from sqlite_temp_master where name = ? collate nocase",
                  (table,)).fetchone():
        return None  # it is the temporary one that is meant
    table = found[0]
    info = [r for r in db.execute(f"pragma table_xinfo({sqlite.quote(table)})") if r[6] != 1]
    by_name = {r[1].lower(): r for r in info}

    shown, wanted = [], tokens[1:at]
    while wanted:
        part = []
        while wanted and wanted[0][1] != ",":
            part.append(wanted.pop(0))
        if wanted:
            wanted.pop(0)
            if not wanted:
                return None
        if len(part) == 3 and part[1][1] == ".":
            if (_name(part[0]) or "").lower() != called.lower():
                return None
            part = part[2:]
        if len(part) != 1:
            return None
        if part[0][1] == "*":
            shown += info
        elif (_name(part[0]) or "").lower() in by_name:
            shown.append(by_name[_name(part[0]).lower()])
        else:
            return None
    if not shown:
        return None

    primary = [r[1] for r in sorted(info, key=lambda r: r[5]) if r[5]]
    rowid = next((n for n in ("rowid", "_rowid_", "oid") if n not in by_name), None)
    try:
        if rowid is None:
            raise ValueError
        db.execute(f"select {rowid} from {sqlite.quote(table)} limit 0")
        keys = [rowid]
        # An INTEGER PRIMARY KEY is the rowid by another name.
        whole = [r[1] for r in info if r[5] and r[2].upper() == "INTEGER"]
        held = whole if len(primary) == 1 else []
    except Exception:  # WITHOUT ROWID, or a table with a column of each name
        keys = held = primary
    if not keys:
        return None
    fixed = ["is computed" if r[6] else "is the row's key, which names the row to change"
             if r[1] in held else "" for r in shown]
    extra = "".join(f", {sqlite.quote(called)}.{k if k == rowid else sqlite.quote(k)}" for k in keys)
    cut = tokens[at][2]
    return Origin(table, [r[1] for r in shown], [r[2] for r in shown], fixed, keys,
                  f"{sql[:cut]}{extra} {sql[cut:]}")


# --- values ---

_NUMBER = re.compile(r"\s*[+-]?(\d+(\.\d*)?|\.\d+)(e[+-]?\d+)?\s*", re.I)


def _number(text):
    if not _NUMBER.fullmatch(text):
        return None
    try:
        n = int(text)
        return n if -(1 << 63) <= n < 1 << 63 else None
    except ValueError:
        n = float(text)
        return n if math.isfinite(n) else None


def convert(name, declared, old, text):
    """What was typed, as the column would have it."""
    if text is None:
        return None
    kind, number = declared.upper(), _number(text)
    if "INT" in kind or not any(k in kind for k in ("CHAR", "CLOB", "TEXT")) and any(
            k in kind for k in ("REAL", "FLOA", "DOUB")):
        needs_number = True
    elif any(k in kind for k in ("CHAR", "CLOB", "TEXT")):
        return text
    else:  # DATE, DECIMAL, nothing at all: whatever was put there
        needs_number = isinstance(old, (int, float))
    if needs_number and number is None:
        if not text:
            raise ValueError(f"{name} needs a number. Set to NULL, on the right-click menu, empties it.")
        raise ValueError(f"{name} needs a number, and {text[:40]!r} is not one SQLite can hold")
    return number if needs_number else text


# --- the change ---

@dataclasses.dataclass
class Change:
    origin: Origin
    key: tuple
    column: int
    old: object
    new: object


def _where(names):
    return " and ".join(f"{n if n in ('rowid', '_rowid_', 'oid') else sqlite.quote(n)} is ?"
                        for n in names)


def read(db, origin, key):
    """The row as it is now, or None."""
    columns = ", ".join(map(sqlite.quote, origin.columns))
    return db.execute(f"select {columns} from {sqlite.quote(origin.table)} "
                      f"where {_where(origin.keys)}", key).fetchone()


def write(db, origin, key, column, new, seen):
    """Sets one value of one row, if the row is still as it was `seen`: a list
    of (column name, value). Another program may have changed it, or a VACUUM
    given its rowid to another row."""
    seen = seen[:500]
    done = db.execute(
        f"update {sqlite.quote(origin.table)} set {sqlite.quote(origin.columns[column])} = ? "
        f"where {_where(origin.keys)}" + "".join(f" and {sqlite.quote(n)} is ?" for n, _ in seen),
        (new, *key, *(v for _, v in seen)))
    if done.rowcount != 1:
        raise RuntimeError("Not changed: the row is not as it was when it was read. "
                           "Run the query again to see it as it is.")
