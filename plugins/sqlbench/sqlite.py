"""SQLite, for SQL Bench: opening a file, what is in it, and splitting SQL."""
import pathlib
import sqlite3

MAGIC = b"SQLite format 3\0"


def quote(name):
    return '"' + name.replace('"', '""') + '"'


def open_db(path, readonly):
    """Never makes a file: a mistyped path is an error, not an empty database."""
    path = pathlib.Path(path)
    if not path.is_file():
        raise FileNotFoundError(f"{path} is not there")
    with path.open("rb") as f:
        head = f.read(16)
    if head and head != MAGIC:
        raise ValueError(f"{path.name} is not an SQLite database (or it is an encrypted one)")
    # Read-only is SQLite's own doing, not a look at the SQL. Autocommit
    # (isolation_level=None): what is run is run, as typed, BEGIN included.
    return sqlite3.connect(f"{path.absolute().as_uri()}?mode={'ro' if readonly else 'rw'}",
                           uri=True, check_same_thread=False, isolation_level=None, timeout=5)


def objects(db):
    """[(name, "table" or "view")], SQLite's own left out."""
    return db.execute("select name, type from sqlite_master where type in ('table', 'view') "
                      "and name not like 'sqlite\\_%' escape '\\' "
                      "order by type, name collate nocase").fetchall()


def columns(db, table):
    """[(name, declared type, is it in the primary key)]"""
    return [(r[1], r[2], bool(r[5])) for r in db.execute(f"pragma table_xinfo({quote(table)})")
            if r[6] != 1]  # 1: a virtual table's hidden column


def extras(db, table):
    """[(name, "index" or "trigger", what to say of it)]"""
    out = []
    for r in db.execute(f"pragma index_list({quote(table)})").fetchall():
        if r[3] != "c":  # made by a UNIQUE or PRIMARY KEY, which CREATE TABLE shows
            continue
        on = ", ".join(c[2] or "(expression)" for c in db.execute(f"pragma index_info({quote(r[1])})"))
        out.append((r[1], "index", f"({on})  \u00b7 {'unique ' if r[2] else ''}index"))
    out.sort()
    out += [(r[0], "trigger", " \u00b7 trigger") for r in db.execute(
        "select name from sqlite_master where type = 'trigger' and tbl_name = ? collate nocase "
        "order by name collate nocase", (table,))]
    return out


def create_sql(db, name, kind=None):
    kinds = [kind] if kind else ["table", "view"]
    row = db.execute("select sql from sqlite_master where name = ? and type in "
                     f"({', '.join('?' * len(kinds))})", (name, *kinds)).fetchone()
    return row[0] if row else None


def rows_with(db, table, text):
    """A SELECT of the rows with `text` in any column, in any case."""
    like = text.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_").replace("'", "''")
    tests = [f"{quote(name)} like '%{like}%' escape '\\'" for name, declared, _ in columns(db, table)
             if "BLOB" not in declared.upper()]
    return f"select * from {quote(table)} where " + ("\n   or ".join(tests) or "0")


def split(text):
    """[(start, end)] of each statement, its semicolon included. SQLite says
    where one is complete, so a trigger's body stays in one piece."""
    out, start, at = [], 0, 0
    while (semi := text.find(";", at)) >= 0:
        at = semi + 1
        if sqlite3.complete_statement(text[start:at]):
            out.append((start, at))
            start = at
    if text[start:].strip():
        out.append((start, len(text)))
    return out


def statement_at(text, cursor):
    """The statement the caret is in; just after a semicolon is still in it."""
    spans = split(text)
    for i, (start, end) in enumerate(spans):
        rest = text[end:spans[i + 1][1]] if i + 1 < len(spans) else ""
        same_line = rest.split("\n", 1)[0].strip() == ""
        if cursor <= end or (same_line and "\n" not in text[end:cursor]):
            return text[start:end].strip()
    return text[spans[-1][0]:spans[-1][1]].strip() if spans else ""
