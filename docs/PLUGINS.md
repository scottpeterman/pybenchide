# Plugins

[README](../README.md) · [Guide](GUIDE.md) · [Design](PLUGIN-DESIGN.md) · [Roadmap](../ROADMAP.md)

A plugin is a separate Python program that shows itself in a tab. pybenchide starts it when its tab opens, draws what it describes, and stops it when the tab closes. Plugins are optional: pybenchide is complete with none installed.

- [Using the plugins](#using-the-plugins): SQL Bench, SSH, SFTP, Markdown, Images and Mermaid
- [Adding and removing](#adding-and-removing)
- [Writing a plugin](#writing-a-plugin): a working one in 35 lines, then testing and sharing it
- [The Python module](#the-python-module), [parts](#parts-and-their-events) and [`plugin.json`](#on-disk): the reference
- [Protocol 1](#protocol-1): what goes over the wire
- [Security](#security)

**Protocol 1 is frozen, since 2026-12-26.** A plugin written for it now goes on working. [What that promises](#what-frozen-means) is below, and why it is built this way is in the [design](PLUGIN-DESIGN.md).

## Using the plugins

1. Download `pybenchide-plugin-sqlbench-….zip` from the [releases page](https://github.com/scottpeterman/pybenchide/releases), then **View → Plugins → Manage Plugins → Add from Zip**. If your browser has unzipped it, as Safari does, use **Add from Folder**; `plugins/sqlbench` in a checkout of this repository works too.
2. **Open Database** in its tab. SQLite only, so far, and read-only until you press **Allow Changes**.
3. Ctrl+Enter (Cmd+Enter on a Mac) runs the statement the caret is in, or what is selected. **Stop** ends a long one.
4. Double-click a table to see its rows. **Find** then keeps those with some text in any column, and **Export CSV** writes all of the result to a file.
5. With changes allowed, double-click a value to type over it (Enter and F2 do the same, and Escape leaves it). **Set to NULL** is on the right-click menu, and **Undo Edit** goes back one edit at a time until you change databases or go back to read-only.

What can be edited is a table's own rows, and a plain `select` of columns from one table, with any `where`, `order by` and `limit`. A join, a `group by`, a view or a computed column can't be, and nor can a row's key (an `INTEGER PRIMARY KEY`, or the primary key of a `WITHOUT ROWID` table) or bytes. An edit is saved at once, unless you have run `BEGIN`. It is refused if the row has changed since it was read.

**Recent Queries**, at the end of the tree, keeps the last 50 statements in the plugin's data folder, as they were typed. Its right-click menu removes them.

![SQL Bench: a value being edited in a query over a made-up network's devices](../screenshots/pybenchide-plugin-sqlbench.png)

**SSH** (`plugins/ssh`) is added the same way. pybenchide says which packages it needs (paramiko 4.0.0, the last with the old ciphers, cryptography and PyYAML) and installs them in a venv made for it.

**Connect To** takes an address, and **New Session** saves one: a double click connects to it, and its right-click menu edits, duplicates and deletes it. Sessions are kept in the folder/sessions YAML that terminaltelemetry2 uses, in the plugin's own folder unless you choose a file with **Open File** or **New File**. What other apps keep in that file is left as it is. Questions are asked in the terminal, as `ssh` does, and passwords are never saved. It tries your key files first, and Enter at a passphrase prompt goes on without that key. **Defaults** sets the user, login, key file and jump host for sessions that don't have their own. For a device that only takes passwords, set **Log in with** to Password; for one with only old ciphers, set **Legacy ciphers** to Allow.

For old gear, check **Allow legacy ciphers** in New or Defaults, choose **Connect with Legacy Ciphers** on a session's right-click menu, or give the session `legacy: true` (netlapse's `legacy_ssh` is read too). Without it, about what today's `ssh` offers is offered. With it, the SHA-1 key exchanges, CBC and 3DES, MD5 and `ssh-rsa` host keys are added after those, and if a device fails at something newer it said it could do, it is tried once more with the old ones first. When a device has only those, you are shown what it has and asked whether to allow them for that connection. **Log** lists what every device has, what was agreed, and which ways to log in it takes.

![SSH: a terminal on a made-up switch, with the sessions in folders](../screenshots/pybenchide-plugin-ssh.png)

**SFTP** (`plugins/sftp`) copies files and folders to and from a server. Connect with **Sessions**, which lists the SSH plugin's sessions if that is installed, or by typing an address. It logs in as the SSH plugin does and asks its questions in the strip at the bottom, where a copy's progress is shown too.

- **Upload** and **Download** copy what is selected on one side to the folder selected on the other, and say beside the button what that is. A double click copies a file, or opens a folder. The same is on the right-click menu.
- **Go** opens the folder that is typed, and reads it again if it is the same one.
- **Filter** shows only the names that match: part of a name, or a pattern such as `*.zip`. Press Enter to apply it, and empty it to see everything. It is for the folder at the top of the side, not for those opened below it, and going to another folder clears it.
- **Hide Dotfiles** is for both sides, and is remembered. It is only about what is shown: a folder is copied with its dotfiles.
- One file or one folder at a time. Folders can be opened during a copy, and **Stop the Copy** ends it, keeping the files that are done.
- If files are there already, it asks whether to replace them all, or to copy only the rest.
- A file is written as `NAME.part` and renamed when it is whole, so a copy that fails or is stopped leaves the old one as it was. That takes room for both on the far end. Permissions and times are kept, except that Windows has no permissions to keep.
- Links to files are copied as the file. Links to folders inside a folder are left out, and listed.
- The server needs an SFTP subsystem. If a device has only SCP, the plugin logs in, says there is no SFTP and disconnects.

![SFTP: a zip uploaded to the selected folder of a server](../screenshots/pybenchide-plugin-sftp.png)

**Markdown** (`plugins/markdown`) shows Markdown files, to be read. It needs markdown-it-py, and pybenchide 0.9.5.

- Right-click a file in the project tree, or its tab, and choose **Open in Markdown**. In Settings → File Types, `*.md` can be set to open there with a double click.
- **Contents** lists the headings: a click goes to one, and **Edit Here** on its right-click menu opens the editor at that line. Below it are the files opened lately and the project's own.
- **Edit** opens the file in the editor. What is saved there shows in the tab a second later, at the same place. What isn't saved yet doesn't.
- Paragraphs that start with `Validate:`, `Gate:` or `Verify:` are green callouts, `Warning:`, `Caution:` or `Important:` amber, `Danger:` or `Stop:` red, and `Note:`, `Tip:` or `Info:` blue. GitHub's alerts (`> [!WARNING]`) are callouts too.
- Checklists can be ticked while you work through them. The file isn't changed.
- A link to another Markdown file opens it in the same tab, and **Back** returns. Other files open in the editor, and web addresses in your browser. Hovering a link shows where it goes. A picture on the web is a link to it, unless its address is a file on GitHub of the repository the page is in: then it is shown from your checkout, as that is now. Of an animation, the first picture is shown.
- Edit → Find and View → Zoom work in it. **Save as PDF** is on the right-click menu.
- Files over 2 MB aren't taken.

![Markdown: a made-up switch upgrade, with its contents](../screenshots/pybenchide-plugin-markdown.png)

**Images** (`plugins/images`) shows PNG, JPEG, GIF and SVG pictures. It needs resvg_py, which draws the SVGs, and pybenchide 0.13.0.

- Right-click a picture in the project tree and choose **Open in Images**. In Settings → File Types, `*.png` and the others can be set to open there with a double click.
- Ctrl and the wheel (Cmd on a Mac), a pinch on a Mac's trackpad, or View → Zoom, zooms. Dragging moves the picture, and a double click goes between all of it and 100%. **Copy Picture** is on the right-click menu.
- **Previous** and **Next** go through the pictures of its folder.
- A file that changes is shown again, at the same place. An SVG is drawn again as it is zoomed, so it stays sharp.
- Text that an SVG has as HTML (`foreignObject`) is not drawn, and the line below says so. The SVGs that Mermaid's own tools write have theirs that way.
- Of an animated GIF, the first picture is shown.

**Mermaid** (`plugins/mermaid`) shows Mermaid diagrams, from `.mmd` and `.mermaid` files and from the ` ```mermaid ` blocks of a Markdown file. It needs pynaiad, a port of Mermaid to Rust, and pybenchide 0.13.0. There is no browser in it, and nothing is sent anywhere.

- Right-click a file and choose **Open in Mermaid**. With several diagrams in it, they are listed at the left by the heading they are under.
- **Edit** opens the file in the editor at the diagram. What is saved there shows a second later. If it can't be drawn, the last picture stays, the line below says which line is wrong, and **Edit** goes to that line.
- Zooming and dragging are as in Images.
- **Export** writes an `.svg` or `.png`, in the light colours.
- It is not Mermaid itself, so a layout can differ from GitHub's.
- There is no package of pynaiad for 32-bit Raspberry Pi OS.

![Mermaid: a made-up network, from a Markdown file with three diagrams](../screenshots/pybenchide-plugin-mermaid.png)

## Adding and removing

**View → Plugins → Manage Plugins** lists what is there, with its version and the state of its packages:

- **Add from Zip** and **Add from Folder** copy the plugin in, then make its venv and install what it requires, with the output on show. The files are read first and nothing of them runs until you say yes. The zip has `plugin.json` at its top, or in the one folder it holds, as GitHub's do. A folder's own `.venv`, `venv` and `.git` are not copied.
- **Link Folder** uses a plugin where it is, for someone writing one. One with a `.venv` or `venv` in its folder runs under that, and pybenchide leaves it alone. A linked plugin is used rather than an added one with its id; adding one that is linked unlinks it.
- **Rebuild Packages** makes the venv again.
- **Remove** deletes an added one and its packages, and asks whether to delete its `data/`.

**When packages are installed.** Each venv records the `requires` it was made for and its Python's version. Opening a plugin compares them, and asks to install again if `requires` is different, if `python` no longer allows that version, or if the Python underneath has gone. The venv is made from the tools interpreter unless you pick another.

**Updating** is adding a newer version over the old one. It replaces `app/` and leaves `data/` alone. If the packages don't install, or you stop them, the old version and its packages stay as they were. Its tab has to be closed first.

Left out for now: a catalogue, updates by themselves, and installing from a URL. Each needs an answer to who vouches for the code.

## Writing a plugin

A plugin can't add to the editor, the debugger, the project tree, menus or toolbars, except to be offered for the files it says it opens. If a tool only needs a terminal, a terminal tab already runs it, with no plugin at all.

You need pybenchide and a text editor. This one shows a CSV file as a table. It is `tests/fixtures/plugins/csvpeek` in the repository, so the tests run it.

**1. Make a folder** with two files in it. `plugin.json` says what it is:

```json
{
  "id": "csvpeek",
  "name": "CSV Peek",
  "version": "0.1.0",
  "description": "Look at a CSV file as a table",
  "protocol": 1,
  "pybenchide": ">=0.9.5",
  "main": "main.py",
  "opens": ["*.csv"],
  "python": ">=3.10"
}
```

`main.py` is the plugin:

```python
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
```

- `on_start` runs once and shows the first screen.
- `on("open", "click")` is for the button with the id `open`. The ids are yours to choose, and no two parts on a screen can share one.
- `on_open` is called with a file that was opened in the plugin, because `plugin.json` says it `opens` them.
- The `ValueError` needs no handling: an exception in a handler is a message in the tab and a traceback in its **Log**.

**2. Link it.** View → Plugins → Manage Plugins → **Link Folder** uses the plugin where it is, and **Open** shows its tab. Right-click a `.csv` file in the project tree and it is under **Open in**.

**3. Change it.** Edit `main.py`, then **Restart** in the tab. `print()` goes to the tab's Log.

**4. Use a package.** Add `"requires": ["openpyxl>=3.1"]` to `plugin.json` and restart. You are asked, and it is installed in a venv made for the plugin, outside its folder. A linked folder with a `.venv` or `venv` of its own runs under that instead, and pybenchide leaves it alone.

**5. Test it** without pybenchide or Qt, using `FakeApp`:

```python
from pybenchide_plugin.testing import FakeApp

def test_a_file(tmp_path):
    (tmp_path / "devices.csv").write_text("name,mtu\ndenver1,9192\n")
    with FakeApp("csvpeek/main.py", tmp_path) as app:
        app.open(tmp_path / "devices.csv")
        assert app.columns("rows") == ["name", "mtu"]
        assert app.rows("rows") == [["denver1", "9192"]]
```

`FakeApp` is not part of pybenchide's packages. Use it from a checkout, with `resources/python` on `PYTHONPATH`. `app.event("open", "click")` presses a button, `app.answers` holds what the user says to a question, and an error from a handler is raised as `RpcError`.

**6. Share it.** Zip the folder, with `plugin.json` at the top or in the one folder the zip holds. **Add from Zip** installs it. Raise `version` for each one you hand out: adding it over an older one then says it is an update. Unlink your own copy first if you want to try the zip as others will.

For more to copy from, `plugins/sqlbench` has a tree, a big table and editing; `plugins/ssh` a terminal; `plugins/sftp` long work with progress; and `plugins/markdown` a document. `scripts/package-plugins.sh` zips those for a release, from what is committed.

### A slow query, and Stop

A database in 20 lines, which is `tests/fixtures/plugins/scratchdb`. `on_cancel` is what makes the tab's **Stop** end a query, and the rows are read as you scroll:

```python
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
```

## The Python module

`pybenchide_plugin` comes with pybenchide and matches it, so it is never in `requires`. It needs only the standard library.

| On the plugin | Called with | When |
|---|---|---|
| `@plugin.on_start` | `ctx` | Once. Show the first screen here. |
| `@plugin.on(id, event)` | `ctx, event` | The user did something: see [the events](#parts-and-their-events). |
| `@plugin.on_open` | `ctx, path` | A file was opened in the plugin (0.9.5). |
| `@plugin.children(id)` | `ctx, key` | A tree node is opened. Return its `node()`s. `key` is `None` for the top ones. |
| `@plugin.on_input(id)` | `ctx, data` | Bytes were typed or pasted into a terminal. |
| `@plugin.on_resize(id)` | `ctx, columns, rows` | A terminal changed size. |
| `@plugin.on_appearance` | `ctx` | Light or dark changed. See `ctx.dark`. |
| `@plugin.on_stop` | `ctx` | The tab is closing. There are two seconds. |
| `plugin.run()` | | The last line of `main.py`. |

`ctx` is the tab, and there is one for as long as the plugin runs. Keep your own things on it: `ctx.db = ...`.

| On `ctx` | What it does |
|---|---|
| `show(part)` | Replaces the whole screen |
| `update(id, **props)` | Changes a part: see [what can be changed](#changing-a-part) |
| `refresh(id, node=None)` | Loads a tree node's children again, or the whole tree |
| `table(id)` | `show_rows(columns, rows)`, `show_cursor(cursor)`, `clear()`, `editable(columns)`, `changed(*rows)`, `version` |
| `terminal(id)` | `write(data)`, `size`, `focus()` |
| `title(text)`, `status(text, error=False)` | The tab's title, and the line below it |
| `busy(on)` | For an open connection: closing the tab asks first. A running handler counts by itself. |
| `message(text)`, `confirm(text, ok="OK")` | A message box; a question, `True` if the user agreed |
| `pick_file(title, save=False, folder=False)` | The path chosen, or `None` |
| `open_file(path, line=1)` | Opens a file in pybenchide's editor |
| `cancelled`, `on_cancel(call)` | Whether Stop was pressed; something to call when it is |
| `data_dir`, `project_dir`, `dark`, `app_version` | Where to keep settings; the open project's folder, or `None`; dark or light; pybenchide's version |

What the module takes care of:

- **`print()` doesn't break anything.** stdout is the protocol, so the module keeps the real one for itself and points descriptor 1 at stderr. A stray print ends up in the log, from a C library or a child process too.
- **Slow work doesn't block the tab.** Handlers run on worker threads, one at a time for each part. Filling a tree is apart from the tree's events, so a click in it doesn't wait for a slow folder. A handler can check `ctx.cancelled`, or give `ctx.on_cancel` something to call, such as `connection.interrupt`. A result shown by the handler keeps that, so reading a later page can be stopped too.
- **What was selected is known.** Any event waits for the `select` handlers of what was selected before it, so a button acts on the line the user sees selected. Keep those handlers quick.
- **An exception in a handler** is a message in the tab and a traceback in the log, not the end of the process.

### Parts and their events

A screen is made of these, all imported from `pybenchide_plugin`. What the user did is on `event`, by the names given here.

| Part | Event | Has |
|---|---|---|
| `button(id, text, runs=None)` | `click` | |
| `form(id, *fields, submit="OK")` | `submit` | `values`, by field name |
| | `change` | `name`, `value` |
| `tree(id)` | `select`, `activate` (a double click, or Enter) | `node`, the key you gave it |
| | `menu` | `node`, `item` |
| `table(id, menu=None)` | `select` | `row`, `column` |
| | `menu` | `item`, `row`, `column`, `version` |
| | `edit` | `row`, `column`, `value`, `version` |
| `editor(id, language=None, text=None)` | `run` (Ctrl+Enter, Cmd+Enter on a Mac) | `text`, `selection`, `cursor`, in characters |
| `document(id, blocks=None)` | `link` | `href` |
| | `check` | `item`, `checked` |
| `image(id, path=None, size=None, zoom="fit", text=None)` (0.13.0) | `zoom` | `zoom`, `fit`, `dots` |
| `terminal(id)` | None: `@plugin.on_input(id)` | |
| `label(text, id=None)` | None | |
| `row(...)`, `column(...)`, `split(..., direction, sizes)` | None: they hold other parts | |

- `field(name, label=None, kind="text", value=None, choices=None)` is one line of a form. `kind` is `text`, `password`, `number`, `choice`, `check` or `file`. In `values`, a `check` is `True` or `False`, a `number` is a number or `None`, and the rest are text.
- `node(key, text=None, leaf=False, menu=None, open=False)` is one line of a tree. `menu` is a list of the items on its right-click menu.
- A button with `runs` presses that editor's Run, and has no `click` of its own.

### Changing a part

`ctx.update(id, ...)` takes, for any part, `enabled`, `visible` and `focus`. A part needs an `id` to be changed.

| Part | Also |
|---|---|
| `label`, `button` | `text` |
| `editor` | `text`, `language` |
| `form` | `values`, for the fields it names, and `submit`, the button's text |
| `document` | `blocks`, `scroll` |
| `image` | `path`, with its `size` if it has one; `zoom`, `text` |
| `tree`, `table` | Use `ctx.refresh()` and `ctx.table()` |

## On disk

```
~/.pybenchide/plugins/
    sqlbench/
        app/            the plugin, as it was added; replaced by an update
            plugin.json
            main.py
        venv/           made by pybenchide if it requires packages; can be rebuilt at any time
        data/           the plugin's own: settings, history; survives an update
```

`plugin.json`:

```json
{
  "id": "sqlbench",
  "name": "SQL Bench",
  "version": "0.1.0",
  "description": "Browse and query databases",
  "protocol": 1,
  "pybenchide": ">=0.9.4",
  "main": "main.py",
  "opens": ["*.sql"],
  "python": ">=3.10",
  "requires": ["psycopg[binary]>=3.2"],
  "homepage": "https://github.com/..."
}
```

- `id` is the folder's name: lower-case letters, digits, `-` and `_`. Anything else is refused, so an id can never be a path.
- `protocol` is the version it was written for. pybenchide refuses one it doesn't speak, and says which side is too old.
- `pybenchide` is the oldest version that can run it, for a plugin that uses something added to protocol 1 later. An older one refuses it and says which it needs. Leave it out if any will do. It is read since 0.9.4; before that it is ignored, so a plugin that would do harm in 0.9.3 has to look at `ctx.app_version` as well.
- `opens` is the files it can be handed, by name or wildcard (0.9.5). They then have **Open in** with its name on the right-click menu of the project tree and of their tab, and Settings → File Types can choose it for a double click. Nothing is opened in it otherwise. Only for a plugin with an `on_open`; leave it out if there is none.
- `requires` is passed to pip. A plugin with none has no venv.
- `version` is shown, and compared when a plugin is added over itself: the question then says update, replace, or go back to an older one. It doesn't decide whether packages are installed again: `requires` does.
- Unknown keys are ignored, so later versions can add some.

## Life of a tab

1. **Open.** The tab appears at once, saying "Starting". If its packages aren't installed, you are asked about those first. The process is `venv/bin/python -m pybenchide_plugin` with the full path of `app/main.py`, and with `data/` as its working directory.
2. **`initialize`.** pybenchide sends the protocol version, its own version, the data folder, the project folder if one is open, and light or dark. The plugin has 15 seconds to answer.
3. **`ui/set`.** The plugin sends its first screen.
4. **Events and updates** go both ways until the tab closes.
5. **Close.** pybenchide sends `shutdown`, then `exit`, and kills the process if it is still there after two seconds. That is what it does with the language server today.

If the process ends by itself, the tab stays, with the reason and a **Restart** button. What was typed in an editor is there after a Restart. Everything the plugin writes to stderr goes to the tab's **Log**.

A plugin that doesn't stop when asked, because a library is busy in C, gets the same Restart button after five seconds.

Plugin tabs don't come back when pybenchide restarts. Reconnecting to a production database because the editor was reopened should be something a person does.

## Protocol 1

`pybenchide_plugin` does all of this for you. It is here for anyone who wants to know, or to write a plugin without it.

### What frozen means

- **What is on this page stays.** Messages, parts, events, properties, the keys of `plugin.json`, and the names in the Python module keep their meaning. A plugin written for protocol 1 isn't broken by a newer pybenchide.
- **It can still grow.** New properties, messages and functions can be added, and never needed from a plugin that doesn't use them. This page says which version each came with. A plugin that uses one says so with `pybenchide` in its `plugin.json`, and an older version then refuses it by name instead of failing half way.
- **A change that would break plugins is protocol 2,** and pybenchide would then say which one a plugin speaks.
- **Not promised:** how things look, the wording of what pybenchide says to the user, what the module keeps under names that start with `_`, and `FakeApp`, which is for tests.

### Messages

Requests expect an answer; notifications don't. Either side can send `$/cancelRequest` with the id of a request it no longer wants, as in LSP.

| Method | Sent by | Kind | What it does |
|---|---|---|---|
| `initialize` | app | request | See above. The plugin answers with the protocol it speaks and its Python's version. |
| `shutdown`, `exit` | app | request, notification | Close down. |
| `appearance` | app | notification | Light or dark changed. Only of interest to a plugin that picks its own colours. |
| `ui/set` | plugin | notification | Replaces the whole screen: `{"root": part}`. |
| `ui/update` | plugin | notification | Changes properties of parts, by id. |
| `ui/event` | app | request | The user did something: `{"id": "query", "event": "run", "data": {"text": "..."}}`. Answered when the plugin's handler has finished, with its error if it had one. |
| `file/open` | app | request | The user opened a file in this plugin: `{"path": "/full/path.md"}`. After the first screen, again after a Restart, and in a tab that is open already if it isn't busy. |
| `table/rows` | app | request | A page of a table. |
| `table/cell` | app | request | The whole of one value, when its cell is opened. |
| `tree/children` | app | request | What is under a tree node, asked when it is first opened. |
| `terminal/output` | plugin | notification | Bytes to show, in base64. |
| `terminal/input`, `terminal/resize` | app | notification | Keys typed, and the new size. |
| `terminal/ack` | app | notification | That many more bytes have been shown. See [Terminals](#terminals). |
| `tab/update` | plugin | notification | The tab's title, a status line, and `busy`, for work that outlives a handler, such as an open connection. Closing a busy tab asks first. |
| `host/message`, `host/confirm` | plugin | request | A message box, or a yes/no question. |
| `host/pickFile` | plugin | request | A file dialog. |
| `host/openFile` | plugin | request | Opens a file in an editor tab, at a line. |

**Why `ui/event` is a request.** A request has an id, so `$/cancelRequest` can stop the query a click started. The tab also knows when the plugin is working without being told, and a handler's error comes back as the answer.

An unknown method gets the standard JSON-RPC error. An unknown property on a part is ignored and logged, so a newer plugin still works in an older pybenchide, with less.

### Parts

The screen is a tree of parts. Every part has a `type`, and an `id` if anything will refer to it.

| Part | For | Events |
|---|---|---|
| `row`, `column`, `split` | Layout. A `split` has a handle to drag. | |
| `label` | Plain text. No HTML. | |
| `button` | With `runs`, it presses an editor's Run instead | `click` |
| `form` | Fields: `text`, `password`, `number`, `choice`, `check`, `file` | `change`, `submit`, with the values. With one field, the button is beside it. |
| `document` | Formatted text to read. See [Documents](#documents). | `link`, `check` |
| `image` | One picture, to zoom and drag. See [Images](#images). | `zoom` |
| `tree` | Objects or saved sessions, loaded as nodes are opened. A node with `open` starts open. | `select`, `activate`, `menu` |
| `table` | Query results, loaded in pages. A double click opens the whole value. | `select`, `menu`, `edit` |
| `editor` | anyeditqt, with a language (`"sql"`) | `run` (Ctrl+Enter, Cmd+Enter on a Mac), with the text, the selection and the caret |
| `terminal` | anytermqt | None: what is typed goes as `terminal/input` |

**That is the whole list for protocol 1, and it should be hard to add to.** Every plugin will want one more widget, and each one is something pybenchide has to draw, theme, test on every platform and never break. A new part needs two plugins that can't do without it.

An example screen:

```json
{
  "type": "split", "direction": "horizontal", "sizes": [1, 3],
  "children": [
    {"type": "tree", "id": "schema"},
    {"type": "split", "direction": "vertical", "sizes": [1, 2], "children": [
      {"type": "editor", "id": "query", "language": "sql"},
      {"type": "table", "id": "result"}
    ]}
  ]
}
```

### Tables

A query can return more rows than anyone will look at, so rows are never pushed. The plugin says what the columns are, and pybenchide asks for the rows it is about to show:

```
plugin -> ui/update    {"id": "result", "version": 7, "total": null, "columns": [{"name": "device", "kind": "text"}, {"name": "mtu", "kind": "number"}]}
app    -> table/rows   {"id": "result", "version": 7, "offset": 0, "limit": 200}
plugin -> (answer)     {"rows": [["denver1", 9192], ["denver2", 1500]], "count": 2, "more": false}
```

- `version` goes up with each result. A request for an older one is answered `{"stale": true}`, and an answer that crossed with a new result is dropped, so a slow page can't land in the next query's table.
- `total` can be null: counting is often as expensive as the query. `count` is then how many rows have been read, and the table is that long. Reaching its end asks for a page further on, twice as far each time.
- `null` is drawn differently from an empty string.
- JSON can't hold everything a database can. `pybenchide_plugin` sends decimals, dates and integers over 2^53 as text, so no digits are lost, and bytes as their length. `kind` still says to align a number to the right.
- **Editing.** `editable`, a list of column numbers, says which values can be typed over (`ctx.table(id).editable([1, 2])`; a new result starts with none). An `edit` event has `row`, `column`, `value`, which is always text, and `version`. The table shows the old value until the plugin has made the change and sends `changed`, the rows to read again. `edit` and `menu` carry `version` because a result can be replaced while one is on its way, and row 5 of the next one is another row: compare it with `ctx.table(id).version`.
- A cell is cut at 1,000 characters in the table. Opening it asks for the whole value.
- `show_cursor` reads forward and keeps what it has read, in the plugin's memory, because a page can be asked for again. A million rows of 12 columns took about 700 MB in a trial. pybenchide itself keeps only the pages around what is on screen.
- Copy works on the rows that have been loaded. Sorting and filtering are left out of protocol 1: SQL does both better.

### Documents

Added in 0.9.5. A document is a list of blocks, and pybenchide draws them in its own fonts and colours, light or dark. There is no HTML in it: all text is shown as it is.

```json
{"type": "document", "id": "doc", "blocks": [
  {"type": "heading", "level": 1, "text": ["Upgrade"], "anchor": "upgrade"},
  {"type": "paragraph", "text": ["Run ", {"text": "show version", "code": true}, " first."]},
  {"type": "quote", "tone": "warning", "blocks": [{"type": "paragraph", "text": ["One path only."]}]}
]}
```

| Block | Has |
|---|---|
| `heading` | `level` 1 to 6, `text`, and an `anchor` to go to |
| `paragraph` | `text` |
| `code` | `text`, one string. It has a Copy link. |
| `quote` | `blocks`, and a `tone` if it is a callout: `good`, `note`, `warning` or `danger` |
| `list` | `items`, each with `blocks`; `ordered` and `start`. An item with `checked` has a box, and its `item` comes back in the `check` event. |
| `table` | `header`, a list of cells; `rows`, a list of those; `align`, `left`, `center` or `right` for each column. A cell is what `text` is elsewhere. |
| `rule` | |

`text` is a list of runs. A run is a string, or an object with `text` and any of `bold`, `italic`, `strike`, `code` and `link`. `{"break": true}` is a new line, and `{"image": "/full/path.png", "text": "a map"}` a picture on this machine.

- **Changing `blocks`** keeps the place that is being read. `scroll` goes to an anchor, or to the top when it is empty.
- **A link** is not followed: the plugin gets `{"href": "..."}`. The exception is `#anchor`, which goes there.
- **A tick** is not shown by itself either: `{"item": 3, "checked": true}` comes, and the plugin sends the blocks again.
- **A picture** is only ever a file here. One on the web or on another machine's share is not looked at, since that alone would tell somebody it was read.
- Edit → Find, View → Zoom, copying and Save as PDF are pybenchide's, for any document.

### Images

Added in 0.13.0. The picture is a file on this machine, as in a document. pybenchide reads PNG, JPEG, GIF and BMP, and does the zooming and dragging.

```json
{"id": "picture", "path": "/tmp/pybenchide-x/3.png", "size": [501, 422], "zoom": "fit"}
```

- **`size`** is what the picture is at 100%, for one drawn with more dots than that. It goes with `path` every time. Without it, 100% is one dot of the picture to one of the screen.
- **`zoom`** is `"fit"`, all of it but no larger than 100%, or a number: 1 is 100%. A `path` without a `zoom` keeps the zoom and the place, also when it is the same file, which is read again.
- **The `zoom` event** comes a moment after the zoom has changed, and for a picture of another size. `dots` is how many of the screen's there now are for each unit of `size`. A plugin that has a vector can draw it with that many and send it with the same `size`: it is then sharp, at the same place.
- **`text`** is shown while there is no picture, which is what an empty `path` gives.

### Terminals

pybenchide draws the terminal; the plugin supplies the bytes. anytermqt already allows for this. `qtpyte::PtySession` is an interface, so a small subclass that sends and receives over the protocol can be attached to the same `TerminalWidget` the terminal tabs use, and **anytermqt doesn't change**.

`terminal/ack` is what keeps a runaway `show tech` from filling memory. `ctx.terminal(id).write()` waits while 256 KB has not been shown yet, so a plugin that reads, writes, and reads again stops reading from the network, and the far end then slows down by itself. In a test that floods the terminal, the window's longest pause was 13 ms and Ctrl+C reached the plugin in 52 ms.

**Keys.** `src/terminalkeys.*` gives a terminal Tab, Shift+Tab and Ctrl+letter before Qt's focus handling and pybenchide's shortcuts take them, in the bottom panel's terminals too. Ctrl+Shift+letter and the function keys stay pybenchide's.

**In a plugin:**

```python
@plugin.on_input("term")
def typed(ctx, data):          # bytes, in order, on a thread of their own
    ctx.channel.sendall(data)

@plugin.on_resize("term")
def resized(ctx, cols, rows):
    ctx.channel.resize_pty(cols, rows)
```

### Speed

A trial of this framing, one Python process talking to another on a cloud Linux machine: a page of 200 rows by 12 columns took 0.8 ms there and back, and terminal output in base64 moved at about 220 MB/s. Neither is a limit in practice. With Qt on the receiving end, `plugintab_a_million_rows_scroll` measures a million-row SQLite table on the same kind of machine: 1.3 s to scroll to its end from a cold start, then at most 19 ms to jump to any row and draw it.

## Security

**A plugin can do anything you can.** It is a program running under your account; being a separate process protects the app from crashes, not you from the plugin. The Add page says that, with the plugin's name and what it will install, before anything runs. pip runs code while installing, so that counts as running it.

What pybenchide does do:

- Nothing in a plugin's folder runs until a person has added it. A project can't bring a plugin with it.
- A zip is unpacked with every path checked before any file is written. An absolute path, a `..` or a symbolic link refuses the whole file.
- Text from a plugin is shown as plain text. A database value or an SSH banner is somebody else's data, and must not be able to become a link or load an image.
- `host/openFile` opens a file in the editor. It never runs one.
- `password` fields are blanked in the traffic log. So is what a terminal is sent and what is typed in it.

**Passwords.** The reference plugins never save one: SSH and SFTP ask each time, and SQL Bench has none to ask for. Saving them, even in the system's keychain, is deferred for what it would mean for security. A plugin must never write a password to `data/`.
