"""SQL Bench: browse, query and edit databases, in a pybenchide tab.

The reference plugin for forms of data: a tree filled as it is opened, a big
table read as it is scrolled, values changed in it, and queries that can be
stopped.
"""
import pathlib
import sqlite3
import threading
import time

from pybenchide_plugin import (Plugin, button, column, editor, field, form, label, node, row, split,
                               table, tree)

import editing
import sqlite
from result import READ, Result, export
from store import Store

plugin = Plugin()

SHOW, COUNT, CREATE = "Show Rows", "Count Rows", "Show CREATE"
RUN, TO_EDITOR, FORGET_SQL, FORGET_ALL = "Run", "Put in Editor", "Remove", "Remove All"
SET_NULL = "Set to NULL"
RECENT = "recent"  # the tree's key for them; one of them is "recent:" and the SQL
USE, REFRESH, FORGET = "Use for Queries", "Refresh", "Remove from List"
ALLOW, READ_ONLY = "Allow Changes", "Make Read-Only"


@plugin.on_start
def start(ctx):
    ctx.store = Store(ctx.data_dir)
    ctx.db = ctx.current = None
    ctx.result = None          # the Result in the table, if it is one
    ctx.browsing = None        # (path, table) when that is what the table shows
    ctx.undo = []              # editing.Changes, the last one last
    ctx.lock = threading.RLock()  # for these, and what the table shows
    ctx.show(split(
        column(button("open", "Open Database\u2026"), tree("schema")),
        split(column(row(button("run", "Run", runs="query"), button("changes", ALLOW),
                         label("", id="where")),
                     editor("query", language="sql", text=ctx.store.sql or None)),
              column(row(button("undo", "Undo Edit"), button("export", "Export CSV\u2026"),
                         form("find", field("text", ""), submit="Find")),
                     table("result")),
              direction="vertical", sizes=[2, 3]),
        sizes=[1, 3]))
    show_where(ctx)
    ctx.status("Ctrl+Enter (Cmd+Enter on a Mac) runs the statement the caret is in, "
               "or what is selected.")


@plugin.on_stop
def stop(ctx):
    if ctx.db:
        ctx.db.close()


# --- connections ---

def show_where(ctx):
    """What can be done now, on the buttons and beside them."""
    ctx.update("changes", enabled=ctx.current is not None,
               text=ALLOW if ctx.current is None or ctx.current["readonly"] else READ_ONLY)
    ctx.update("undo", enabled=bool(ctx.undo))
    ctx.update("export", enabled=ctx.result is not None)
    ctx.update("find", enabled=ctx.browsing is not None)
    if ctx.current is None:
        ctx.update("where", text="No database is open")
        ctx.title("SQL Bench")
        ctx.busy(False)
        return
    name = pathlib.Path(ctx.current["path"]).name
    ctx.update("where", text=name + (
        " \u00b7 in a transaction, until COMMIT or ROLLBACK" if ctx.db.in_transaction
        else " \u00b7 read-only" if ctx.current["readonly"] else " \u00b7 changes allowed"))
    ctx.title(f"SQL Bench: {name}")
    ctx.busy(ctx.db.in_transaction)


def leave(ctx):
    """Whether the connection there is can be left."""
    if ctx.db is None or not ctx.db.in_transaction:
        return True
    if not ctx.confirm("A transaction is open. Leaving it undoes what was done in it. "
                       "COMMIT keeps it.", ok="Roll Back"):
        return False
    ctx.db.rollback()  # now: a result still held would keep the file locked
    return True


def use(ctx, connection):
    """Makes `connection` the one queries run on. False if the user would
    rather not."""
    db = sqlite.open_db(connection["path"], connection["readonly"])
    if not leave(ctx):
        db.close()
        return False
    with ctx.lock:
        ctx.db, ctx.current, ctx.undo = db, connection, []
        # What it shows is another connection's now, so not to be changed.
        if ctx.result:
            ctx.result.version = None
            offer_edits(ctx, ())
    show_where(ctx)
    return True


def allow(ctx, connection, changes):
    if changes and not ctx.confirm(
            f"Allow changes to {pathlib.Path(connection['path']).name}? Statements you run on it, "
            "and values you type over in its rows, are then carried out at once. Undo Edit takes "
            "back a value; nothing takes back a statement.", ok=ALLOW):
        return
    before, connection["readonly"] = connection["readonly"], not changes
    if connection is ctx.current:
        result, browsing = ctx.result, ctx.browsing
        if not use(ctx, connection):
            connection["readonly"] = before
            return
        if result is not None:
            # Read through the new connection: one half read through the old
            # would keep the file locked against changes.
            if result.origin:
                execute(ctx, [result.sql], browsing=browsing)
            else:
                show_nothing(ctx)
    ctx.store.save()
    ctx.refresh("schema")


@plugin.on("changes", "click")
def changes_button(ctx, event):
    if ctx.current:
        allow(ctx, ctx.current, ctx.current["readonly"])


@plugin.on("open", "click")
def open_database(ctx, event):
    path = ctx.pick_file("Open an SQLite Database")
    if path is None:
        return
    connection = {"path": str(path), "readonly": True}
    if not use(ctx, connection):  # an error here leaves it off the list
        return
    ctx.current = ctx.store.add(str(path))
    if not ctx.current["readonly"]:  # on the list already, with changes allowed
        use(ctx, ctx.current)
    ctx.refresh("schema")
    ctx.status(f"Opened {path}")


# --- the tree. A key is [path], [path, table], [path, table, column] or
# [path, table, name, "index" or "trigger"]; and see RECENT ---

@plugin.children("schema")
def schema(ctx, key):
    if key is None:
        recent = [node(RECENT, "Recent Queries", menu=[FORGET_ALL])] if ctx.store.recent else []
        return [node([c["path"]], pathlib.Path(c["path"]).name + ("" if c["readonly"] else " *"),
                     menu=[USE, REFRESH, ALLOW if c["readonly"] else READ_ONLY, FORGET])
                for c in ctx.store.connections] + recent
    if key == RECENT:
        return [node(f"{RECENT}:{sql}", " ".join(sql.split())[:120], leaf=True,
                     menu=[RUN, TO_EDITOR, FORGET_SQL]) for sql in ctx.store.recent]
    # Its own connection, so that looking around does not wait for a query.
    db = sqlite.open_db(key[0], readonly=True)
    try:
        if len(key) == 1:
            return [node(key + [name], name + (" (view)" if kind == "view" else ""),
                         menu=[SHOW, COUNT, CREATE])
                    for name, kind in sqlite.objects(db)]
        return [node(key + [name], f"{name}  {declared}".rstrip() + ("  \u00b7 key" if pk else ""),
                     leaf=True)
                for name, declared, pk in sqlite.columns(db, key[1])] + [
                node(key + [name, kind], f"{name}  {said}", leaf=True, menu=[CREATE])
                for name, kind, said in sqlite.extras(db, key[1])]
    finally:
        db.close()


@plugin.on("schema", "activate")
def activated(ctx, event):
    if isinstance(event.node, str):
        if event.node != RECENT:
            to_editor(ctx, event.node.partition(":")[2])
    elif len(event.node) == 1:
        use(ctx, ctx.store.add(event.node[0]))
    elif len(event.node) == 2:
        show_rows(ctx, *event.node)


@plugin.on("schema", "menu")
def menu(ctx, event):
    if isinstance(event.node, str):
        recent_menu(ctx, event.item, event.node.partition(":")[2])
        return
    path, item = event.node[0], event.item
    connection = ctx.store.add(path)
    if item == USE:
        use(ctx, connection)
    elif item == REFRESH:
        ctx.refresh("schema", event.node)
    elif item == SHOW:
        show_rows(ctx, *event.node)
    elif item == COUNT:
        count_rows(ctx, *event.node)
    elif item == CREATE:
        _, name, *more = event.node
        sql = look(path, lambda db: sqlite.create_sql(db, *(more or [name])))
        show_nothing(ctx)
        ctx.table("result").show_rows(["sql"], [[sql]])
        ctx.status("Double-click the cell to read all of it.")
    elif item in (ALLOW, READ_ONLY):
        allow(ctx, connection, item == ALLOW)
    elif item == FORGET:
        if connection is ctx.current:
            if not leave(ctx):
                return
            show_nothing(ctx)
            ctx.db = ctx.current = None
            ctx.undo = []
            show_where(ctx)
        ctx.store.remove(path)
        ctx.refresh("schema")


def look(path, call):
    """call(db), on a connection of its own."""
    db = sqlite.open_db(path, readonly=True)
    try:
        return call(db)
    finally:
        db.close()


def count_rows(ctx, path, name):
    def count(db):
        ctx.on_cancel(db.interrupt)
        return db.execute(f"select count(*) from {sqlite.quote(name)}").fetchone()[0]
    n = look(path, count)
    ctx.status(f"{name}: {n:,} row{'' if n == 1 else 's'}")


def show_rows(ctx, path, name, find=""):
    connection = ctx.store.add(path)
    if connection is not ctx.current and not use(ctx, connection):
        return
    if find:
        sql = look(path, lambda db: sqlite.rows_with(db, name, find))
    else:
        sql = f"select * from {sqlite.quote(name)}"
    if ctx.browsing != (path, name):
        ctx.update("find", values={"text": ""})
    execute(ctx, [sql], f"{name}: ", (path, name))


@plugin.on("find", "submit")
def find(ctx, event):
    if ctx.browsing is None:
        raise ValueError("Find is for a table's own rows. Double-click a table first.")
    show_rows(ctx, *ctx.browsing, event.values["text"].strip())


# --- what was run lately ---

def recent_menu(ctx, item, sql):
    if item == RUN:
        if ctx.db is None:
            raise ValueError("Open a database first.")
        execute(ctx, [sql[a:b].strip() for a, b in sqlite.split(sql)])
    elif item == TO_EDITOR:
        to_editor(ctx, sql)
    else:
        ctx.store.forget(None if item == FORGET_ALL else sql)
        ctx.refresh("schema")


def to_editor(ctx, sql):
    if ctx.confirm("Replace what is in the editor with this query?", ok="Replace"):
        ctx.update("query", text=sql)


# --- queries ---

@plugin.on("query", "run")
def run(ctx, event):
    if ctx.db is None:
        ctx.status("Open a database first.", error=True)
        return
    ctx.store.sql = event.text
    if event.selection.strip():
        statements = [event.selection[a:b].strip() for a, b in sqlite.split(event.selection)]
    else:
        statements = [sqlite.statement_at(event.text, event.cursor)]
    if any(statements):
        first = ctx.store.ran("\n".join(statements))
        ctx.refresh("schema", None if first else RECENT)
        execute(ctx, statements)


def execute(ctx, statements, title="", browsing=None):
    try:
        run_all(ctx, ctx.db, statements, title, browsing)
    finally:
        show_where(ctx)  # one of them may have been BEGIN, or COMMIT


def ask(ctx, db, sql):
    """(cursor, Origin or None)"""
    origin = editing.origin(db, sql)
    if origin:
        try:
            return db.execute(origin.sql), origin
        except sqlite3.Error:
            if ctx.cancelled:
                raise
            # As it was typed, for an error about what was typed.
    return db.execute(sql), None


def show_nothing(ctx):
    with ctx.lock:
        ctx.result = ctx.browsing = None
        ctx.table("result").clear()
    show_where(ctx)


def show_result(ctx, result, browsing):
    result.fill(READ)  # where a slow query is slow, so not with the lock held
    if ctx.cancelled:
        return
    with ctx.lock:
        ctx.table("result").show_rows(result.names, result)
        ctx.result, ctx.browsing = result, browsing
        if can_edit(ctx):
            result.version = ctx.table("result").version
            offer_edits(ctx, result.origin.editable())
        else:
            offer_edits(ctx, ())


def run_all(ctx, db, statements, title, browsing):
    ctx.on_cancel(db.interrupt)
    changes, shown = db.total_changes, False
    begun = time.monotonic()
    for i, sql in enumerate(statements, 1):
        if ctx.cancelled:
            return
        try:
            cursor, origin = ask(ctx, db, sql)
            if cursor.description is not None:
                show_result(ctx, Result(cursor, sql, origin), browsing)
                shown = True
        except sqlite3.Error as e:
            if len(statements) == 1:
                raise
            raise RuntimeError(f"statement {i} of {len(statements)}: {e}") from e
    took = time.monotonic() - begun
    took = f"{took * 1000:.0f} ms" if took < 1 else f"{took:.1f} s"
    changed = db.total_changes - changes
    if not shown:
        show_nothing(ctx)
    if changed or not shown:
        ctx.status(f"{title}{changed:,} row{'' if changed == 1 else 's'} changed in {took}")
    else:
        ctx.status(f"{title}first rows in {took}" + (
            ". Double-click a value to change it." if can_edit(ctx)
            else f". {ALLOW} lets you type over values." if could_edit(ctx) else ""))


# --- changing a value ---

def can_edit(ctx):
    return could_edit(ctx) and not ctx.current["readonly"]


def could_edit(ctx):
    """If changes were allowed."""
    return (ctx.result is not None and ctx.result.origin is not None and ctx.result.origin.editable()
            # pybenchide 0.9.3 is the first whose tables can be typed in.
            and hasattr(ctx.table("result"), "editable"))


def offer_edits(ctx, columns):
    if hasattr(ctx.table("result"), "editable"):
        ctx.table("result").editable(columns)
        ctx.update("result", menu=[SET_NULL] if columns else [])


@plugin.on("result", "edit")
def edit(ctx, event):
    change(ctx, event, event.value)


@plugin.on("result", "menu")
def result_menu(ctx, event):
    if event.item == SET_NULL:
        change(ctx, event, None)


def change(ctx, event, text):
    with ctx.lock:
        result = ctx.result
        if result is None or result.version is None or event.version != result.version:
            raise RuntimeError("Not changed: the rows shown are not the ones it was typed in.")
        origin, column, row = result.origin, event.column, result.rows[event.row]
        name, old = origin.columns[column], row[column]
        if origin.fixed[column]:
            raise ValueError(f"{name} {origin.fixed[column]}")
        if text is not None:
            if isinstance(old, bytes):
                raise ValueError(f"{name} holds bytes here, which can't be typed")
            if isinstance(old, str) and len(old) >= editing.LONGEST:
                raise ValueError(f"{name} is too long here to be edited")
        new = editing.convert(name, origin.declared[column], old, text)
        if type(new) is type(old) and new == old:
            return
        key = result.keys[event.row]
        editing.write(ctx.db, origin, key, column, new, list(zip(origin.columns, row)))
        now = editing.read(ctx.db, origin, key)
        if now:  # as the column took it, and with what a trigger did
            row[:] = now
            new = now[column]
            ctx.undo.append(editing.Change(origin, key, column, old, new))
        ctx.table("result").changed(event.row)
        show_where(ctx)
        ctx.status(f"{origin.table}.{name}: {short(old)} is now {short(new)}")


def short(value):
    if value is None:
        return "NULL"
    if isinstance(value, bytes):
        return f"<{len(value)} bytes>"
    text = " ".join(str(value).split())
    return repr(text[:40] + "\u2026" if len(text) > 40 else text) if isinstance(value, str) else text


@plugin.on("undo", "click")
def undo(ctx, event):
    with ctx.lock:
        if not ctx.undo:
            return
        last = ctx.undo[-1]
        name = last.origin.columns[last.column]
        editing.write(ctx.db, last.origin, last.key, last.column, last.old, [(name, last.new)])
        ctx.undo.pop()
        result = ctx.result
        if result and result.origin and result.origin.table == last.origin.table:
            for i, key in enumerate(result.keys):
                if key == last.key and (now := editing.read(ctx.db, result.origin, key)):
                    result.rows[i][:] = now
                    ctx.table("result").changed(i)
        show_where(ctx)
        ctx.status(f"{last.origin.table}.{name} is {short(last.old)} again")


# --- a file of it ---

@plugin.on("export", "click")
def export_csv(ctx, event):
    result = ctx.result
    if result is None:
        raise ValueError("Run a query first.")
    path = ctx.pick_file("Export as CSV", save=True)
    if path is None:
        return
    if not path.suffix:
        path = path.with_name(path.name + ".csv")
        if path.exists() and not ctx.confirm(f"{path.name} is there already. Replace it?",
                                             ok="Replace"):
            return
    count = export(result, path, lambda: ctx.cancelled)
    if count is not None:
        ctx.status(f"Wrote {count:,} row{'' if count == 1 else 's'} to {path}")


plugin.run()
