# Plugins: design

[Plugins](PLUGINS.md) · [Internals](INTERNALS.md) · [Roadmap](../ROADMAP.md)

Why plugins are built the way they are. How to use one, how to write one and the protocol itself are in [Plugins](PLUGINS.md).

## Why

pybenchide stays a Python IDE. A database browser or an SSH client is useful beside one, but doesn't belong in it. Plugins give those a place, without adding to the size, start-up time or maintenance of the app for anyone who doesn't use them. Plugins are optional: pybenchide is complete with none installed, and what it can run on (a 1 GB Raspberry Pi) is not a limit that every plugin has to fit.

**A plugin is** a separate Python program that shows itself in a tab. pybenchide starts it when its tab opens, draws what it describes, and stops it when the tab closes.

**A plugin is not** a way to change the IDE. It can't add to the editor, the debugger, the project tree, menus or toolbars, except to be offered for the files it says it opens. If a feature needs that, it is an IDE feature and goes on the roadmap.

Two reference plugins shape the design, because they need opposite things: a **database** client (forms, trees, big tables, long queries) and an **SSH** client (a live terminal).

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

`document` bends the rule that a new part needs two plugins: there is one so far. It was added before protocol 1 was frozen, and in place of letting plugins send HTML.

### Images and Mermaid

- **Screen:** one picture. Mermaid has a list of the file's diagrams beside it.
- **Added for them:** the `image` part (0.13.0). A document shows a picture no larger than it is and no wider than its text, and a diagram has to be zoomed. Two plugins can't do without it.
- **Vectors are drawn by the plugin,** which is told how many dots are wanted. pybenchide then needs no QtSvg, and what draws them can be anything.
- **What draws Mermaid:** naiad (`pynaiad`). merman's SVG has its labels in HTML by default, which only a browser draws, and mermaid-rs-renderer put labels on top of each other in a sequence diagram. Mermaid itself needs a browser.
- **Shared by copying:** `shown.py` is in both. The one in `plugins/images` is the one to edit, and a test fails when they differ.

## What it added to pybenchide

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
| `src/pluginimage.*` | The image part |
| `src/pluginterminal.*` | The `PtySession` that is a plugin |
| `src/mainwindow_plugins.cpp` | The menu, and opening and closing tabs |
| `resources/python/pybenchide_plugin/` | The Python side |
| `plugins/sqlbench/`, `plugins/ssh/`, `plugins/sftp/`, `plugins/markdown/`, `plugins/images/`, `plugins/mermaid/` | The reference plugins |

**Reused as they are:** `DapClient::frame` and `takeMessage` (the framing), `projectsetup`'s runner, `InterpreterProbe`, `launchenv`.

**One refactor first (done):** `src/jsonrpcprocess.*` holds the process, the handshake, the pending requests, cancelling and shutting down, split out of `LspClient`, which keeps what is particular to jedi and ruff. Plugins get a base that is already tested against two real servers, and against `tests/fixtures/rpc_peer.py`, which misbehaves on request.

**The main tab area** holds editors and plugin tabs. Closing the project closes its plugin tabs too, after asking if one is busy.

## Build order

All four steps are done. Step 3 was started before step 2, because a terminal is the harder test of the protocol.

Each step is a pull request or two, and leaves something that works.

1. **Prove it.** `JsonRpcProcess`, the client, the tab with every part except `terminal`, `pybenchide_plugin`, and SQL Bench with SQLite. Loaded with Link Folder only. *Done when* a query over a million-row table scrolls smoothly on a desktop, a long query can be cancelled, and killing the plugin leaves the IDE untouched.
2. **Manage it.** Manage Plugins, venvs, zips, removing. *Done when* someone who has never seen it can add SQL Bench from a zip on Windows.
3. **SSH.** The `terminal` part and the SSH plugin. *Done when* it does a day's work on real devices, old ones included.
4. **Freeze it.** The minimum pybenchide version in `plugin.json` and what SFTP showed about trees are in (0.9.4), and so is what Markdown needed (0.9.5). After this protocol 1 only grows. *Done when* all four plugins have been added from their zips and used on Windows, which they were on 2026-12-26, with 0.9.7. Server databases are not part of it.

If step 1 feels wrong, stopping there costs one plugin and one refactor that was worth having anyway.

**Testing.** The C++ side runs plugins that hang at start, die in the middle of a message or send nonsense (`tests/test_pluginclient.cpp`, `tests/test_jsonrpc.cpp`). The Python side has `pybenchide_plugin.testing.FakeApp`, a pretend pybenchide that needs no Qt.

## Settled questions

Agreed on 2026-12-23:

1. **The reference plugins live in this repo** until protocol 1 is frozen, because every change to one changes the other. Now they can move to repos of their own; when is not decided.
2. **They are not in the download.** Each release attaches them as zips, so adding one goes the way anyone else's would.
3. **One process per tab,** not one per plugin. Ten SSH tabs are then ten Pythons, which a Pi will notice, but a hang takes down one tab and not all ten.
4. **Debugging a plugin in pybenchide comes later.** It needs attaching to a running process (Phase 8), so it is not in the first steps.
