# Plugins: design

[README](../README.md) · [Internals](INTERNALS.md) · [Roadmap](../ROADMAP.md)

**Status: the design is agreed, and steps 1 to 3 of the [build order](#build-order) are built.** Names, messages and the Python API can all change until protocol 1 is frozen (step 4).

## Why

pybenchide stays a Python IDE. A database browser or an SSH client is useful beside one, but doesn't belong in it. Plugins give those a place, without adding to the size, start-up time or maintenance of the app for anyone who doesn't use them. Plugins are optional: pybenchide is complete with none installed, and what it can run on (a 1 GB Raspberry Pi) is not a limit that every plugin has to fit.

**A plugin is** a separate Python program that shows itself in a tab. pybenchide starts it when its tab opens, draws what it describes, and stops it when the tab closes.

**A plugin is not** a way to change the IDE. It can't add to the editor, the debugger, the project tree, menus or toolbars, except to be offered for the files it says it opens. If a feature needs that, it is an IDE feature and goes on the roadmap.

Two reference plugins shape the design, because they need opposite things: a **database** client (forms, trees, big tables, long queries) and an **SSH** client (a live terminal).

## Trying it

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

**Working on a plugin?** **Link Folder** uses it where it is, so Restart in its tab picks up an edit or a `git pull`. Its packages are installed for it just the same, outside its folder. If its `requires` has changed by the next start, you are asked before they are installed again.

`scripts/package-plugins.sh` makes the release's zips, in `dist/`, from what is committed.

## The decisions

| Question | Decision | Because |
|---|---|---|
| C++ or Python? | Python | Database drivers and SSH libraries are a `pip install`. A C++ plugin has to match pybenchide's Qt version and compiler, and needs a build for every platform. |
| In the app, or its own process? | Its own process, one per open tab | A crash or a hang is one tab's problem. It can use any Python and any packages. It costs nothing until it is opened. |
| Who draws the tab? | pybenchide, from a description the plugin sends | One process can't reliably show its window inside another's, least of all on macOS and Wayland. Drawn here, a plugin matches the theme and fonts, and needs no Qt of its own. |
| How do they talk? | JSON-RPC 2.0 over stdin and stdout, with `Content-Length` framing | It is what LSP uses, so the framing is written and tested. No port to open or guard. |
| Where do the packages go? | A venv per plugin | One plugin's drivers can't break another's, or the tools environment. Setting up the tools again empties that one. A plugin that requires nothing needs no venv, and runs under the tools interpreter. |
| Who keeps the settings? | The plugin, in a folder it is given | pybenchide doesn't need to know what a plugin's settings mean. |

### What was ruled out

- **Embedding a Python interpreter in the app.** It ties pybenchide to one Python version, and a bad plugin takes the editor down with unsaved work in it.
- **A web page in the tab.** That means QtWebEngine, which pybenchide avoids on purpose: it would dwarf the rest of the app and shut out a small Raspberry Pi.
- **A text interface in a terminal tab.** This already works with no plugin system at all, for any program. It is the right answer for some tools, but not for a results table with a million rows.

## How it fits together

```mermaid
flowchart LR
    subgraph app[pybenchide]
        M[Plugin manager] --> T[Plugin tab]
        T --> C[Plugin client]
    end
    subgraph proc[One process per tab, in the plugin's venv]
        S[pybenchide_plugin] --> P[The plugin]
    end
    C <-->|JSON-RPC, stdin and stdout| S
    P --> X[(Database, SSH host, ...)]
```

- **Plugin manager:** knows what is installed, makes the venvs, adds and removes.
- **Plugin tab:** a tab in the main area, beside the files. It turns the description into Qt widgets and sends back what the user does.
- **Plugin client:** the process and the wire.
- **`pybenchide_plugin`:** a small Python module that hides the protocol. It is compiled into pybenchide, written to a temporary folder when the first plugin starts, and put on the plugin's `PYTHONPATH`, so it always matches the app. It uses only the standard library.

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
| `tree` | Objects or saved sessions, loaded as nodes are opened. A node with `open` starts open. | `select`, `activate`, `menu` |
| `table` | Query results, loaded in pages. A double click opens the whole value. | `select`, `menu`, `edit` |
| `editor` | anyeditqt, with a language (`"sql"`) | `run` (Ctrl+Enter, Cmd+Enter on a Mac), with the text, the selection and the caret |
| `terminal` | anytermqt | None: what is typed goes as `terminal/input` |

**That is the whole list for protocol 1, and it should be hard to add to.** Every plugin will want one more widget, and each one is something pybenchide has to draw, theme, test on four platforms and never break. A new part needs two plugins that can't do without it.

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

## What a plugin looks like

The whole of a tiny one. It is `tests/fixtures/plugins/scratchdb`, so the tests run it:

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

What the module takes care of:

- **`print()` doesn't break anything.** stdout is the protocol, so the module keeps the real one for itself and points descriptor 1 at stderr. A stray print ends up in the log, from a C library or a child process too.
- **Slow work doesn't block the tab.** Handlers run on worker threads, one at a time for each part. Filling a tree is apart from the tree's events, so a click in it doesn't wait for a slow folder. A handler can check `ctx.cancelled`, or give `ctx.on_cancel` something to call, such as `connection.interrupt`. A result shown by the handler keeps that, so reading a later page can be stopped too.
- **What was selected is known.** Any event waits for the `select` handlers of what was selected before it, so a button acts on the line the user sees selected. Keep those handlers quick.
- **An exception in a handler** is a message in the tab and a traceback in the log, not the end of the process.

## Adding and removing

**View → Plugins → Manage Plugins** lists what is there, with its version and the state of its packages:

- **Add from Zip** and **Add from Folder** copy the plugin in, then make its venv and install what it requires, with the output on show. The files are read first and nothing of them runs until you say yes. The zip has `plugin.json` at its top, or in the one folder it holds, as GitHub's do. A folder's own `.venv`, `venv` and `.git` are not copied.
- **Link Folder** uses a plugin where it is, for someone writing one. One with a `.venv` or `venv` in its folder runs under that, and pybenchide leaves it alone. A linked plugin is used rather than an added one with its id; adding one that is linked unlinks it.
- **Rebuild Packages** makes the venv again.
- **Remove** deletes an added one and its packages, and asks whether to delete its `data/`.

**When packages are installed.** Each venv records the `requires` it was made for and its Python's version. Opening a plugin compares them, and asks to install again if `requires` is different, if `python` no longer allows that version, or if the Python underneath has gone. The venv is made from the tools interpreter unless you pick another.

**Updating** is adding a newer version over the old one. It replaces `app/` and leaves `data/` alone. If the packages don't install, or you stop them, the old version and its packages stay as they were. Its tab has to be closed first.

Left out for now: a catalogue, updates by themselves, and installing from a URL. Each needs an answer to who vouches for the code.

## Security

**A plugin can do anything you can.** It is a program running under your account; being a separate process protects the app from crashes, not you from the plugin. The Add page says that, with the plugin's name and what it will install, before anything runs. pip runs code while installing, so that counts as running it.

What pybenchide does do:

- Nothing in a plugin's folder runs until a person has added it. A project can't bring a plugin with it.
- A zip is unpacked with every path checked before any file is written. An absolute path, a `..` or a symbolic link refuses the whole file.
- Text from a plugin is shown as plain text. A database value or an SSH banner is somebody else's data, and must not be able to become a link or load an image.
- `host/openFile` opens a file in the editor. It never runs one.
- `password` fields are blanked in the traffic log. So is what a terminal is sent and what is typed in it.

**Passwords.** The reference plugins never save one: SSH and SFTP ask each time, and SQL Bench has none to ask for. Saving them, even in the system's keychain, is deferred for what it would mean for security. A plugin must never write a password to `data/`.

## The reference plugins

### SQL Bench

- **First:** SQLite, which needs no driver and no server, so it can be tested anywhere.
- **Deferred:** PostgreSQL, and MySQL or MariaDB. They need servers to test against, and may not be done.
- **Screen:** connections and their schemas in a tree, a SQL editor, the results in a table.
- **Read-only by default** for each connection, opened that way in the database itself rather than by looking at the SQL. Turning it off is a setting on the connection.
- **Editing** is for results whose every row is known to be one row of one table. Python's `sqlite3` can't say which column a value came from, so the statement is read, and anything but a plain SELECT is left alone. The UPDATE names the row by its rowid or primary key and by every value shown, so a row that has changed is not written over.
- **Proves:** forms, trees, paging, cancelling a long query, database types surviving JSON, editing.

### SSH

- **Screen:** saved sessions in a tree, a terminal beside it. Each tab is one connection.
- **From terminaltelemetry2:** the legacy algorithms old network gear needs, jump hosts, cancelling, and the session files. Not its Qt interface, prompt detection or parsing.
- **Changed: the two-pass connect.** It was for RSA keys, whose signatures old devices only take with SHA-1, but ran after any failure, so a mistyped password was sent twice. The plugin asks the server first, as OpenSSH does, and most servers then say which signatures they take. Only an RSA key on a server that doesn't say is tried both ways. A password is sent once for each time it is typed.
- **Authentication:** key files by default and passwords for devices that need them. Never the SSH agent. Passwords are asked for each time, and not saved. paramiko is pinned to 4.0.0, because 5 drops the SHA-1 signatures, and `cryptography` is held below 52, because 3DES comes from it. paramiko 4 has no DSA, so a device with only an `ssh-dss` host key can't be reached.
- **Changed: one service request.** paramiko's usual `Transport` sends a new one before each login, which OpenSSH lets pass and stricter servers hang up on. The plugin uses its `ServiceRequestingTransport`, which sends one.
- **Devices that hang up.** Refused keys count as failed logins, and can use up what a device allows before the password's turn. The plugin then connects again without the keys. It never sends again something that was typed, and says "hung up" rather than "did not accept" when no answer came.
- **Changed: host keys.** That client accepts any it is shown, a fair choice for a collector, but not for something a person types passwords into. The plugin checks `~/.ssh/known_hosts` and its own, shows the fingerprint the first time, and refuses a key that has changed.
- **Proves:** terminals, flow control, `host/confirm`, long-lived connections.

omegasshqt was the other candidate for SSH. It works, but brings a Go library that would have to be built for each platform, which is the problem a Python plugin avoids.

### SFTP

- **Screen:** two trees, and a terminal for questions and progress. The sessions make way for them once it is connected.
- **From sftpqt:** scanning before copying, one question about what is there already, and `.part` files.
- **Shared with SSH by copying.** An added plugin has to hold all its own files, whether it came from a zip or a folder, so `algorithms`, `connection`, `hostkeys`, `prompter` and `sessions` are in both. The ones in `plugins/ssh` are the ones to edit, and a test fails when the copies differ.
- **Two channels on one connection,** so that folders can be opened during a copy. A server that allows only one gets one, and folders wait.
- **What it changed in protocol 1's module:** a tree's events waited behind the folders it was reading, but a button's didn't, so Upload could copy to the folder selected before. The plugin worked around that itself until `pybenchide_plugin` saw to it, in 0.9.4.
- **What it does without:** trees select one line and have one column. Selecting several can be added later as a property, without breaking a plugin that doesn't ask for it.
- **Proves:** a plugin can be built on another's code, and trees that change under the user.

### Markdown

- **Screen:** contents and files in two trees, a document beside them.
- **From MOPView:** what it shows, its colours, its callouts, its anchors and following the file. Not its page: that needs a web engine. markdown-it-py takes marked's place.
- **Proves:** the `document` part, and a plugin that is handed files.
- **What it does without:** MOPView marks the section being read in its contents, and scrolls a long line of code sideways. Here code wraps, and Copy gives the lines as they were.

`document` bends the rule that a new part needs two plugins: there is one so far. It was added before protocol 1 is frozen, and in place of letting plugins send HTML.

## What changes in pybenchide

| New | What it is |
|---|---|
| `src/pluginmanifest.*` | Reads and checks `plugin.json` |
| `src/pluginstore.*` | What is installed, zips, the venvs |
| `src/pluginsetupdialog.*` | Asks, then installs the packages |
| `src/pluginmanager.*` | The list: add, link, rebuild, remove |
| `src/pluginclient.*` | The process and the wire |
| `src/plugintab.*` | The tab: parts to widgets, events back |
| `src/plugintable.*` | The table's model, a page at a time |
| `src/plugindocument.*` | The document part |
| `src/pluginterminal.*` | The `PtySession` that is a plugin |
| `src/mainwindow_plugins.cpp` | The menu, and opening and closing tabs |
| `resources/python/pybenchide_plugin/` | The Python side |
| `plugins/sqlbench/`, `plugins/ssh/`, `plugins/sftp/`, `plugins/markdown/` | The reference plugins |

**Reused as they are:** `DapClient::frame` and `takeMessage` (the framing), `projectsetup`'s runner, `InterpreterProbe`, `launchenv`.

**One refactor first (done):** `src/jsonrpcprocess.*` holds the process, the handshake, the pending requests, cancelling and shutting down, split out of `LspClient`, which keeps what is particular to jedi and ruff. Plugins get a base that is already tested against two real servers, and against `tests/fixtures/rpc_peer.py`, which misbehaves on request.

**The main tab area** holds editors and plugin tabs. Closing the project closes its plugin tabs too, after asking if one is busy.

## Build order

Step 3 was started before step 2, because a terminal is the harder test of the protocol.

Each step is a pull request or two, and leaves something that works.

1. **Prove it.** `JsonRpcProcess`, the client, the tab with every part except `terminal`, `pybenchide_plugin`, and SQL Bench with SQLite. Loaded with Link Folder only. *Done when* a query over a million-row table scrolls smoothly on a desktop, a long query can be cancelled, and killing the plugin leaves the IDE untouched.
2. **Manage it.** Manage Plugins, venvs, zips, removing. *Done when* someone who has never seen it can add SQL Bench from a zip on Windows.
3. **SSH.** The `terminal` part and the SSH plugin. *Done when* it does a day's work on real devices, old ones included.
4. **Freeze it.** The minimum pybenchide version in `plugin.json` and what SFTP showed about trees are in (0.9.4), and so is what Markdown needed (0.9.5). After this protocol 1 only grows. This page becomes a guide to writing a plugin. *Done when* all four plugins have been added from their zips and used on Windows. Server databases are not part of it.

If step 1 feels wrong, stopping there costs one plugin and one refactor that was worth having anyway.

**Testing.** The C++ side runs plugins that hang at start, die in the middle of a message or send nonsense (`tests/test_pluginclient.cpp`, `tests/test_jsonrpc.cpp`). The Python side has `pybenchide_plugin.testing.FakeApp`, a pretend pybenchide that needs no Qt, so a plugin can be tested by itself with pytest or unittest:

```python
from pybenchide_plugin.testing import FakeApp

def test_a_query(tmp_path):
    with FakeApp("path/to/main.py", tmp_path) as app:
        app.event("query", "run", text="select 1 as n")
        assert app.rows("result") == [[1]]
```

`FakeApp` is not part of the packages; for now, use it from a checkout, with `resources/python` on `PYTHONPATH`.

## Settled questions

Agreed on 2026-12-23:

1. **The reference plugins live in this repo** until protocol 1 is frozen, because every change to one changes the other. Then they move to repos of their own.
2. **They are not in the download.** Each release attaches them as zips, so adding one goes the way anyone else's would.
3. **One process per tab,** not one per plugin. Ten SSH tabs are then ten Pythons, which a Pi will notice, but a hang takes down one tab and not all ten.
4. **Debugging a plugin in pybenchide comes later.** It needs attaching to a running process (Phase 8), so it is not in the first steps.
