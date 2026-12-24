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
    # The module fetches from the cursor as pages are asked for.
    ctx.table("result").show_cursor(ctx.db.execute(event.text))


plugin.run()
