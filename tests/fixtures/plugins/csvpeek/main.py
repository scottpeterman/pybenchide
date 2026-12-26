import csv
from pybenchide_plugin import Plugin, button, column, label, row, table

plugin = Plugin()


@plugin.on_start
def start(ctx):
    ctx.show(column(
        row(button("open", "Open..."), label("No file is open", id="where")),
        table("rows")))


@plugin.on("open", "click")
def choose(ctx, event):
    path = ctx.pick_file("Open a CSV file")
    if path:
        show(ctx, path)


@plugin.on_open
def show(ctx, path):
    with open(path, newline="", encoding="utf-8-sig") as f:
        lines = list(csv.reader(f))
    if not lines:
        raise ValueError(f"{path.name} is empty")
    ctx.table("rows").show_rows(lines[0], lines[1:])
    ctx.update("where", text=str(path))
    ctx.title(f"CSV: {path.name}")
    ctx.status(f"{len(lines) - 1} rows")


plugin.run()
