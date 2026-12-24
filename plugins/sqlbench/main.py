"""SQL Bench: browse and query databases, in a pybenchide tab.

The reference plugin for forms of data: a tree filled as it is opened, a big
table read as it is scrolled, and queries that can be stopped.
"""
import pathlib
import sqlite3
import time

from pybenchide_plugin import Plugin, button, column, editor, label, node, row, split, table, tree

import sqlite
from store import Store

plugin = Plugin()

SHOW, CREATE = "Show Rows", "Show CREATE"
USE, REFRESH, FORGET = "Use for Queries", "Refresh", "Remove from List"
ALLOW, READ_ONLY = "Allow Changes", "Make Read-Only"


@plugin.on_start
def start(ctx):
    ctx.store = Store(ctx.data_dir)
    ctx.db = ctx.current = None
    ctx.show(split(
        column(button("open", "Open Database\u2026"), tree("schema")),
        split(column(row(button("run", "Run", runs="query"), label("", id="where")),
                     editor("query", language="sql", text=ctx.store.sql or None)),
              table("result"),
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
    if ctx.current is None:
        ctx.update("where", text="No database is open")
        ctx.title("SQL Bench")
        return
    name = pathlib.Path(ctx.current["path"]).name
    ctx.update("where", text=name + (" \u00b7 read-only" if ctx.current["readonly"]
                                     else " \u00b7 changes allowed"))
    ctx.title(f"SQL Bench: {name}")


def use(ctx, connection):
    """Makes `connection` the one queries run on."""
    ctx.db = sqlite.open_db(connection["path"], connection["readonly"])
    ctx.current = connection
    show_where(ctx)


@plugin.on("open", "click")
def open_database(ctx, event):
    path = ctx.pick_file("Open an SQLite Database")
    if path is None:
        return
    connection = {"path": str(path), "readonly": True}
    use(ctx, connection)  # an error here leaves it off the list
    ctx.current = ctx.store.add(str(path))
    if not ctx.current["readonly"]:  # on the list already, with changes allowed
        use(ctx, ctx.current)
    ctx.refresh("schema")
    ctx.status(f"Opened {path}")


# --- the tree. A key is [path], [path, table] or [path, table, column] ---

@plugin.children("schema")
def schema(ctx, key):
    if key is None:
        return [node([c["path"]], pathlib.Path(c["path"]).name + ("" if c["readonly"] else " *"),
                     menu=[USE, REFRESH, ALLOW if c["readonly"] else READ_ONLY, FORGET])
                for c in ctx.store.connections]
    # Its own connection, so that looking around does not wait for a query.
    db = sqlite.open_db(key[0], readonly=True)
    try:
        if len(key) == 1:
            return [node(key + [name], name + (" (view)" if kind == "view" else ""),
                         menu=[SHOW, CREATE])
                    for name, kind in sqlite.objects(db)]
        return [node(key + [name], f"{name}  {declared}".rstrip() + ("  \u00b7 key" if pk else ""),
                     leaf=True)
                for name, declared, pk in sqlite.columns(db, key[1])]
    finally:
        db.close()


@plugin.on("schema", "activate")
def activated(ctx, event):
    if len(event.node) == 1:
        use(ctx, ctx.store.add(event.node[0]))
    elif len(event.node) == 2:
        show_rows(ctx, *event.node)


@plugin.on("schema", "menu")
def menu(ctx, event):
    path, item = event.node[0], event.item
    connection = ctx.store.add(path)
    if item == USE:
        use(ctx, connection)
    elif item == REFRESH:
        ctx.refresh("schema", event.node)
    elif item == SHOW:
        show_rows(ctx, *event.node)
    elif item == CREATE:
        ctx.table("result").show_rows(["sql"], [[create_sql(path, event.node[1])]])
        ctx.status("Double-click the cell to read all of it.")
    elif item in (ALLOW, READ_ONLY):
        if item == ALLOW and not ctx.confirm(
                f"Allow changes to {pathlib.Path(path).name}? Every statement you run on it is "
                "then carried out at once, and there is no undo.", ok="Allow Changes"):
            return
        connection["readonly"] = item == READ_ONLY
        ctx.store.save()
        if connection is ctx.current:
            use(ctx, connection)
        ctx.refresh("schema")
    elif item == FORGET:
        ctx.store.remove(path)
        if connection is ctx.current:
            ctx.db = ctx.current = None
            show_where(ctx)
        ctx.refresh("schema")


def create_sql(path, name):
    db = sqlite.open_db(path, readonly=True)
    try:
        return sqlite.create_sql(db, name)
    finally:
        db.close()


def show_rows(ctx, path, name):
    connection = ctx.store.add(path)
    if connection is not ctx.current:
        use(ctx, connection)
    execute(ctx, [f"select * from {sqlite.quote(name)}"], f"{name}: ")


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
        execute(ctx, statements)


def execute(ctx, statements, title=""):
    db = ctx.db
    ctx.on_cancel(db.interrupt)
    changes, shown = db.total_changes, False
    begun = time.monotonic()
    for i, sql in enumerate(statements, 1):
        if ctx.cancelled:
            return
        try:
            cursor = db.execute(sql)
            if cursor.description is not None:
                ctx.table("result").show_cursor(cursor)
                shown = True
        except sqlite3.Error as e:
            if len(statements) == 1:
                raise
            raise RuntimeError(f"statement {i} of {len(statements)}: {e}") from e
    took = time.monotonic() - begun
    took = f"{took * 1000:.0f} ms" if took < 1 else f"{took:.1f} s"
    changed = db.total_changes - changes
    if not shown:
        ctx.table("result").clear()
    if changed or not shown:
        ctx.status(f"{title}{changed:,} row{'' if changed == 1 else 's'} changed in {took}")
    else:
        ctx.status(f"{title}first rows in {took}")


plugin.run()
