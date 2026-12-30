# Roadmap

PyCharm's debugger is the reference for how pybenchide should feel. With anytermqt's terminal (Phase 2) and a language server (Phase 4) beside it, the debugger grows into a small Python IDE built from the same pieces: anyeditqt's editor, anyfileqt's tree, anytermqt's terminal. For every feature below, debugpy already does the work: the `initialize` response captured on the work Mac (debugpy 1.8.22) advertises each capability named here. What's left in each case is UI.

Status as of 0.15.0 (0.4.0 was the last release as anydebugqt): Phases 1 (projects and recents), 2 (the bottom panel and terminals), the parts of 3 in use (Evaluate Expression, View Value, hover values), 4's first stages (the language server: definition, references, diagnostics, completion, hover) and 6a (Run and Debug, several at once) are done, as is 7's run as module, with most of 10 (the file watcher, the Edit menu, Find / Replace, Find in Files, the editor context menu, Structure), 12's Settings dialog, and 13's copy and paste in the tree, pulled forward. Run configurations carry environment variables and an env file. Phase 5's breakpoint properties, the Breakpoints window, Mute and the exception breakpoints are in, and Phase 11's New Project, interpreter picker and Create venv. A debugged script's child processes are debugged with it (0.5.9). Set Up Python Tools makes the tools interpreter on the first run (0.7.0). Builds and packages for Linux (x86_64 and 64-bit Raspberry Pi) and Windows come from CI; the macOS one is built by hand. Plugins are in, with SQL Bench and SSH as the first two (0.9.0) and SFTP as the third (0.9.2), Markdown as the fourth (0.9.5), and Images and Mermaid (0.13.0). Several windows (0.14.0) and remote attach (0.15.0). In daily use on the work Mac against live devices through netmiko, and tried on Linux and Windows.

**In maintenance since 2026-12-30.** 0.15.0 is the finished feature set: from here, releases fix bugs and add nothing, starting with 0.15.1 (the stop fixes). Every feature still open below is deferred, and may not be done: the thread selector and attaching by PID (Phase 8), Set Next Statement and Smart Step Into (Phase 6), pausing a chosen subprocess, marker looks for conditions and logpoints, per-exception filters, function breakpoints, the uv download in first-run setup, a PyCharm keymap, and splitting `MainWindow`. Plugin protocol 1 stays frozen, so a plugin, such as the [MicroPython plugin](#next-micropython-a-plugin), can still be built in its own repository and released on its own, with no change to pybenchide.

**Bugs still to look at:** the write path in `changeFiles()`, which has not been reviewed; and a language server that stops answering, which should be noticed and offered a restart, as completions and hovers otherwise stop with no word.

**Deferred, and may not be done:** PostgreSQL and MySQL in SQL Bench, which need servers to test against, and saved passwords in plugins, for what they would mean for security.

## Phase 1: Projects and recents (done)

Make testing easier first: open a folder as a project, and get straight back to recent files and projects. VS Code (`.vscode/`) and PyCharm (`.idea/`) both work this way.

| Feature | Model | Notes |
|---|---|---|
| Open Folder as a project | File → Open Folder... (PyCharm: Open) | The project is the folder. Its root is the tree's root and the working directory for runs. Loose tabs open at the time stay open and join the project's workspace. |
| `.pybenchide/` in the project | `.idea/`, `.vscode/` | Created on first open. `project.json` holds shareable settings: interpreter, script arguments and the tree's exclusions, and run configurations. `workspace.json` holds per-user state: open tabs and caret positions, the current tab, watches, expanded tree folders. A `.pybenchide/.gitignore` listing `workspace.json` is written alongside, so committing the folder shares only the settings. A file that doesn't parse is reported and never overwritten. |
| Watches per project | Both IDEs | In `workspace.json` while a project is open; the app-wide QSettings list applies with no project. |
| Breakpoints | n/a | Not saved, by choice: they last as long as their tab. |
| Interpreter and args from the project | Project interpreter (PyCharm), selected interpreter (VS Code) | The toolbar's Python and Args boxes are the project's `interpreter` and `args`, saved as soon as an edit is finished. With the box empty, a `.venv/` or `venv/` in the root is the default, shown as the placeholder. A relative path is resolved against the root. Pulled forward from Phase 7. |
| Recent files and projects | File → Open Recent | Two lists in QSettings, 10 entries each, with missing paths dropped when the menu opens. The last project reopens at launch (PyCharm's default) unless File → Reopen Last Project at Startup is off; Close Project forgets it. A folder on the command line, or dropped on the Dock icon, opens as the project. |
| Several windows (done, 0.14.0) | Both IDEs | A window is a process (`src/instances.*`). VS Code has one per window too, behind one app; PyCharm has all its projects in one. File → New Window, Open Folder in New Window, and PyCharm's question when a project is opened over another. A project is open in one window at a time, which is found through a local socket named after it. Not built: one Dock icon for all, and reopening every window at launch. |
| Project tree | Project tool window (PyCharm), Explorer (VS Code) | A left dock, full height, adapted from anyfileqt's `NavPane`; see below. |
| Debug from the tree | Right-click → Debug 'x.py' | Opens the file, selects its run configuration (adding one if needed) and starts it. |

### Project tree: what comes from anyfileqt

`app/navpane.{h,cpp}` in anyfileqt (about 760 lines) is copied and adapted as `src/projecttree.{h,cpp}`, not linked: anyfileqt is an application, not a library. The provenance is noted in the file header, and the licence is the same (GPLv3, same author). If a third app needs this tree, extracting a shared library becomes worth it.

Kept as is, because these are the hard parts:
- Listing on a worker thread in two passes: names first, then a look-ahead for subfolders. A slow folder or a macOS privacy prompt shows one "Loading..." row instead of freezing the window.
- `QFileSystemWatcher` changes merged into the existing rows, so the tree follows edits on disk without collapsing what was open.
- `revealPath()`: expands down to a path and selects it. Here it follows the active editor tab, like PyCharm's Always Select Opened File.
- Natural sort, and results delivered through a `QPointer`, so a listing that finishes after the pane has gone does nothing.

Changed:
- Files as well as folders, folders first. The `.py` files get a distinct icon.
- One root, the project folder. Quick access and This PC are dropped, along with volume watching.
- An exclusion list, editable in `project.json`: `.git`, `__pycache__`, `.venv`, `venv`, `node_modules`, `.pybenchide`, `*.pyc`, `.DS_Store`, `.idea`, `.vscode`, `.mypy_cache`, `.pytest_cache`. A folder holding only excluded entries has no arrow.
- Hidden files are shown (a project's `.env` and `.gitignore` are worth seeing); the exclusion list does the hiding, so anyfileqt's hidden-file toggle is dropped.
- Double-click opens the file. The context menu offers: Debug 'x.py', Open, New File, New Folder, Rename, Delete (to the trash, `QFile::moveToTrash`), Copy Path, Reveal in Finder / Explorer. Renaming or deleting a file or folder with open tabs moves or closes those tabs.
- Cut, copy, paste and drag and drop arrive in 0.5.6 as `src/fileops.*`: anyfileqt's `FileJob` and `OperationQueue` cut down to copy and move, its clipboard formats and naming helpers, and its conflict dialog. Copied rather than linked, because anyfile::core carries the archive engine and libarchive. Paste opens a PyCharm-style Copy / Move dialog (`src/pastedialog.*`).
- Takes along two anyfileqt helpers, in `src/fsutil.*`: natural sort and Reveal in Finder / Explorer.

Tests: anyfileqt's `navtree_*` cases (reveal, natural sort, following changes without collapsing, a stalled look-ahead, an unreadable folder) are ported. New cases cover exclusions, file rows, file operations, restoring expanded folders, `.pybenchide/` round trips, broken settings files, venv detection, the recent lists, and the window restoring a project, following renames and deletes, and debugging from the tree with the root as working directory.

### Also in Phase 1: light and dark

View → Appearance: System, Light, Dark, taken from anyeditqt's `app/theme.*`. Not themes: one light and one dark look. Hand-built `QPalette`s and Fusion for an explicit choice, because `QStyleHints::setColorScheme()` is Qt 6.8+ and the sandbox builds against 6.4. System follows the desktop through `ApplicationPaletteChange`/`ThemeChange`, which every Qt 6 delivers, rather than the 6.5+ `colorSchemeChanged`. The editor switches between Dayfold and Tomorrow Night with it.

## Phase 2: Bottom panel: console and terminals (anytermqt) (done)

The Console dock becomes one tabbed panel holding the running app's output and local shells, like PyCharm's Run/Debug and Terminal tool windows sharing the bottom of the window. Pulled forward from the old Terminal phase, ahead of Evaluate, so the rest of the work is tested with a shell beside it.

anytermqt's `qtpyte::TerminalWidget` and `PtySession` give native shells on macOS and Linux (a pty) and Windows (ConPTY), with no other dependencies. Built with its default `pyte` core, which is plain C++17, so no new toolchain: the ghostty core is opt-in, needs a Zig-built libghostty-vt, and isn't used here.

| Feature | PyCharm / VS Code | DAP | Notes |
|---|---|---|---|
| Tabbed bottom panel | Run, Debug and Terminal tool windows; VS Code's panel | n/a | One bottom dock holding a `QTabWidget`, not tabified docks: tabified docks can be torn apart, and a tab widget gives close buttons and a corner + button. The dock keeps the `consoleDock` object name, so saved window state still restores it. |
| Console tab | Debug Console | `output` events | Today's console and its REPL line, moved into the first tab. Always present and not closable. Selected when a run starts, and when the program writes to stderr while another tab is showing. |
| Debugger log tab | Not in PyCharm | n/a | Log Debugger Traffic writes to its own tab instead of the console, so the JSON never floods program output. The tab appears when the option is turned on. Fixes the doubled-lines known issue. |
| Terminal tabs | Terminal tool window, integrated terminal | n/a | The + button, View → New Terminal and Ctrl+Shift+` open a local shell in a new tab: "Terminal 1", "Terminal 2". Starts in the project root, or the home folder with no project. The shell comes from `$SHELL` (falling back to `/bin/sh`), or `ComSpec` on Windows. When the shell exits, the tab shows the exit code and stays until closed. Closing a tab, or the window, terminates its session. Tabs aren't restored at launch: a shell's state can't be. |
| Project venv in terminals | PyCharm activates the project interpreter; VS Code sends the activate command | n/a | With a project venv, the shell is started and then sent `source <venv>/bin/activate` (`activate.fish` for fish, `activate.bat` for cmd), as VS Code does. Setting `VIRTUAL_ENV` and `PATH` in the environment alone doesn't survive on macOS: the login shell needed to get the user's PATH (a bundle launched from the Dock inherits launchd's minimal one) runs `path_helper` from `/etc/zprofile`, which moves `/usr/bin` ahead of the venv. |
| Terminal look | n/a | n/a | The palette follows View → Appearance; the font is the console's monospace font. |
| Run in a terminal tab | Run/Debug console that takes input | launch `console: integratedTerminal`, answered with the `runInTerminal` reverse request | Debug → Run in Terminal, also on the toolbar, off by default and saved app-wide. When on, the request's `args` start in a tab named after the script, with its `cwd` and `env`, reused on the next run. Gives the script real stdin (`input()`, `getpass`), colours and curses; with `internalConsole` stdin is closed and they get EOF. The Console tab keeps the debugger's own messages and the REPL. |

Build: anytermqt by FetchContent, pinned to `bea4985` (v0.2.3), as anyeditqt is, adding only its `pyte/` and `qtpyte/` directories, with `QTPYTE_VT_BACKEND=pyte`, `QTPYTE_BUILD_TESTS` and `QTPYTE_BUILD_APP` off, and the Python bindings off. No changes to anytermqt: other projects depend on it, and the pin means its next release is never a surprise here. If a change ever becomes unavoidable, vendor `pyte/` and `qtpyte/` into `third_party/` rather than patching upstream.

Working directory without an anytermqt change: `PtySession::start()` takes no working directory, but both backends spawn the child inside `start()` (a `fork()` on POSIX, `CreateProcessW` with a null `lpCurrentDirectory` for ConPTY), so the child inherits the parent's. The app sets its working directory to the project root (or `runInTerminal`'s `cwd`) with `QDir::setCurrent()`, calls `start()`, and restores it, in one small helper on the UI thread. The project tree's worker thread lists absolute paths only, so the brief change doesn't reach it; anything added later that runs off the UI thread has to keep to absolute paths too.

Needed here for Run in a terminal tab: `DapClient` answers every reverse request with a refusal today (`src/dapclient.cpp`). It has to hand `runInTerminal` to the window and send back the started process's id, and the `initialize` request has to say `supportsRunInTerminalRequest: true`, or debugpy never asks.

Tests: the panel's tabs (Console can't be closed, the log tab follows the option, + opens a terminal), a terminal started with `/bin/sh` in the project root answering `pwd` with the root, a venv project's terminal resolving `python` inside the venv, an exited shell leaving its tab and exit code, and a `runInTerminal` run reading a line from stdin.

### Also in Phase 2: settings.json

`~/.pybenchide/settings.json` holds app-wide settings a person edits; machine-local state (window layout, recents) stays in QSettings. To start, three fonts: `ui` (the app's widgets), `editor`, and `terminal` (terminals, Console, Debugger Log, REPL line), each a `family` and a `size` in points, empty or 0 for the system's. Written with the defaults on first launch, opened in a tab by View → Open Settings File, watched and applied on save. A file that doesn't parse is reported and never overwritten. A settings dialog comes later; it will write this file rather than replace it.

## Phase 3: Evaluate and variables (done)

The rows marked dropped were decided against: the three-column Variables view and the separate Watch line stay as they are.

| Feature | PyCharm | DAP | Notes |
|---|---|---|---|
| Evaluate Expression dialog (done) | Option+F8 opens a modal with an expression field, a result tree and history | `evaluate` (context `repl`) | The result tree reuses the variables model, expanding lazily. Keep a history of expressions, and support Add to Watches (Shift+Cmd+Enter in PyCharm). Built non-modal, as PyCharm's actually is: stepping works with it open, and a step clears the result, whose references end with the pause. History: 50 entries, app-wide. |
| Evaluate selected text (done) | Selecting text in the editor and pressing Option+F8 pre-fills the dialog | `evaluate` | Use the editor selection, or the word under the caret if nothing is selected. The word is the dotted name the caret is in or just after: `self.conn.host` from a caret on `host`. |
| Variables context menu (done) | Right-click: Evaluate Expression, Set Value, Copy Value, Copy Name, Add to Watches, Inspect | `evaluate`, `setVariable`, `evaluate` (context `clipboard`) | Evaluate pre-fills the dialog with the item's `evaluateName`. Copy Value uses the `clipboard` context, which debugpy supports, so long values are copied whole rather than cut short. Built: Evaluate Expression (evaluated at once; Evaluate Here inside the dialog re-centres it), View Value, Copy Value, Copy Name, Add to Watches, in Variables, Watch and the dialog's result. debugpy's `clipboard` context still shortens containers, so View Value builds its text in Python instead (below). |
| Set Value (dropped) | F2 on a variable, edited in place | `setVariable` (or `setExpression` for a watch) | After setting, refresh the scope, since other values may depend on the one changed. |
| Evaluate / add watch bar (dropped) | A field above Variables: Enter evaluates, Shift+Cmd+Enter adds a watch | `evaluate` | Replaces the separate Watch input line. |
| Type shown with the name (dropped) | `name = {type} value`, type greyed | already in `variables` | Layout only: PyCharm's single-column form instead of three columns. |
| Hover values (done) | Hovering a name while paused shows its value, expandable | `evaluate` (context `hover`) | Built in Phase 4's `src/codeassist.*`. Not expandable. |
| Inline values (dropped) | `app: <PyQt6...QApplication object>` written after the line in the editor | `variables` of the current frame | Needs end-of-line decorations in `EditorWidget`. This is the larger anyeditqt change. |
| View long values (done) | "View as..." opens a long string or repr in its own window | `evaluate` (context `clipboard`) | Right-click → View Value. The text is built by Python and returned as base64, because the variables view and debugpy's `clipboard` context both shorten (`58, ...]`): a str as text and as its repr, anything else `pprint.pformat` (to the window's width, `compact=True`) and as its repr. Capped at 2,000,000 characters. Wrapped, scrollable, Copy; one window per value, not modal. |

## Phase 4: Language server (in progress)

`jedi-language-server` (Jedi behind the Language Server Protocol) under the project's interpreter, over stdio, started the way `debugpy.adapter` is. Running it in the project's venv is what makes completion know the venv's packages. Installed with pip like debugpy; without it the editor still works and says what to install. The editor side speaks only LSP, so a different server (basedpyright for types, `ruff server` for lint) can sit beside or replace it later.

LSP uses the same `Content-Length` framing over stdio as DAP. Factor that out of `DapClient` into one JSON-RPC stream that both clients use; what differs is the envelope (LSP is JSON-RPC 2.0, `id`/`method`/`result`; DAP is `seq`/`command`/`body`).

| Feature | PyCharm | LSP | Notes |
|---|---|---|---|
| Document sync (done) | n/a | `didOpen`, `didChange` (incremental), `didSave`, `didClose` | anyeditqt's core already reports edits as range deltas, which map onto incremental changes. Positions: LSP counts columns in UTF-16 units by default; `positionEncodings` (LSP 3.17) is negotiated, UTF-32 first, and columns converted. |
| Diagnostics (done) | Inspection highlighting | `publishDiagnostics` | Squiggles under the range, the message on hover, and a count in the status bar. jedi-language-server reports syntax errors; `ruff server`, run beside it since 0.8.2, undefined names and unused imports (`lint` in `settings.json`). |
| Completion (done) | Ctrl+Space, and as you type | `completion`, `completionItem/resolve` | A popup at the caret, with the item's kind and its signature or doc. |
| Hover and signature help (done) | Quick Documentation, Parameter Info | `hover`, `signatureHelp` | Uses Phase 3's hover signal. While paused, hovering a name shows its value (DAP); otherwise its documentation (LSP). |
| Go to definition, find references (done) | Cmd+B, Find Usages | `definition`, `references` | Opens the target with `openPath`, including into the venv's `site-packages`. |
| Rename (done) | Shift+F6 | `references` and `definition`, not `rename` | `src/rename.*`, wired in `src/mainwindow_refactor.cpp`. jedi stops after 30 files that use a name and does not say so, so each use of the word its answer left out is asked about on its own; what it can't place is listed unticked. |
| Reformat File (done) | Reformat Code | not the server: `ruff format` on the tab's text | Applied line by line (`editcmd::applyText`), so markers and folds stay. Format on save, and a selection only: later. |

Built so far without any anyeditqt change. The editor already offers what most of this needs: a `Document` listener for every edit (an `aced::Delta`, which maps straight onto an incremental `contentChange`), `positionForPoint()` for Cmd+click and tooltips, the caret's rectangle through `inputMethodQuery(Qt::ImCursorRectangle)` to place a popup, and row highlights. Positions are negotiated as UTF-32, one unit per character: jedi-language-server passes Jedi's character columns straight through whatever was agreed, so UTF-8 put everything after an accent in the wrong column (0.8.1). Diagnostics are underlined where they are (red for errors, amber for warnings) through `EditorWidget::addUnderline()`, with the message on hover and in a Problems tab. Navigate → Back keeps 100 places. The server starts with the first Python file or the project, restarts when the Python box changes, and Navigate → Restart Language Server does it by hand; with Log Debugger Traffic on, its messages go to the Debugger Log too. jedi-language-server has no `__main__`, so it runs as `python -c "...cli()"`.

Stage 2, also without anyeditqt changes, in `src/codeassist.*`: completion as a popup child of the editor's viewport (so it never takes the keyboard) placed from the caret rectangle and lined up with the name being completed, opened by `.`, two typed letters or Ctrl+Space (Control on a Mac too; Cmd+Space is Spotlight), filtered locally as you type, and inserted with `Document::replace()` between two `UndoManager::mark()`s, so it is one undo step. Signature help after `(` and `,`, above the line, wrapped at the editor's width, the active parameter in bold. Hover: while paused, the live value (debugpy `evaluate`, context `hover`), falling back to the language server's documentation (Markdown rendered by `QTextDocument`); a diagnostic on the row is shown first. After use on real netmiko code: the hover shows the signature and the docstring's first paragraph only (netmiko's `send_command` docstring filled the screen), F1 (Navigate → Quick Documentation) opens all of it in a window, and hand-wrapped docstring lines are joined back into paragraphs. Diagnostics wait for typing to pause (900 ms) before they are shown, so `conn.` is not tinted red mid-word. Left for later: `completionItem/resolve` for per-item documentation, and `()` after a function.

Originally listed as needed in anyeditqt's `EditorWidget`: a completion popup anchored at the caret (or the caret's screen rectangle, for the host to place its own), underline decorations for diagnostic ranges (done, anyeditqt PR #6), the hover signal (shared with Phase 3), and Cmd/Ctrl+click on a word. As anyeditqt PRs, like PR #3.

## Phase 5: Breakpoints (mostly done)

| Feature | PyCharm | DAP | Notes |
|---|---|---|---|
| Breakpoint properties (done) | Right-click the dot: condition, Suspend on/off, log message, Remove once hit | `setBreakpoints` with `condition`, `hitCondition`, `logMessage` | Built: `src/breakpointdialog.*`, from the dot's menu, the editor menu and Debug → Edit Breakpoint (Add Conditional Breakpoint on a line without one). Enabled, a condition, a hit count (debugpy's `5`, `==5`, `>=5`, `%3`, checked as typed) and a log message, which is a logpoint: printed, never stopping. Kept in `MainWindow` by marker id (`src/mainwindow_breakpoints.cpp`), carried through an adapter move and a reload from disk, and sent only when set. The dot's tooltip names them. Still to do: their own marker looks (a dot with a `?`, a diamond for a logpoint), which need new `LineMarker` kinds in anyeditqt. Remove once hit is the window's: `MainWindow::removeIfOnce()` on the stop. |
| Enable / disable (done) | The Enabled checkbox in the popup | not sent | anyeditqt's `DisabledBreakpoint` marker: kept, drawn in the gutter's text colour, left out of `setBreakpoints`. From the menus, the dialog and the Breakpoints window. |
| Breakpoints window (done) | Cmd+Shift+F8: every breakpoint, with enable/disable and its properties | n/a, client side | Built: `src/breakpointswindow.*`, Debug → View Breakpoints on Ctrl+Shift+F8 (Cmd+Shift+F8 on a Mac). Grouped by file, a checkbox each, double-click to go there, Edit, Remove, Remove All, rebuilt on `breakpointsChanged`. Open files only: breakpoints are not saved, by choice. |
| Mute breakpoints (done) | One toggle disables them all | `setBreakpoints` with empty lists | Debug → Mute Breakpoints: the markers stay and every run gets empty lists; a red "Breakpoints muted" in the status bar while on. |
| Exception breakpoints (done, fixed list) | Configured in the breakpoints window | `setExceptionBreakpoints`, `exceptionOptions` | Raised (also Debug → Break on Raised Exceptions), uncaught (on by default) and userUnhandled, in the Breakpoints window, to every run. The list is debugpy's three, not read from `exceptionBreakpointFilters`. Later: per-exception-type filters. |
| Function breakpoints | Break on a function by name | `setFunctionBreakpoints` | Low priority. |

## Phase 6: Run control

| Feature | PyCharm | DAP | Notes |
|---|---|---|---|
| PyCharm keymap | Step Over F8, Step Into F7, Smart Step Into Shift+F7, Step Out Shift+F8, Resume Cmd+Option+R, Toggle Breakpoint Cmd+F8, Run to Cursor Option+F9, Evaluate Option+F8 | n/a | Offer both keymaps; today's are VS Code's (F5, F10, F11), except the step keys on macOS, which are already PyCharm's (F8, F7, Shift+F8) because macOS takes F11. Make PyCharm's the default if that's what you use. Check each binding against PyCharm's own keymap before shipping. |
| Run to Cursor (done) | Option+F9 | temporary breakpoint, then `continue` | Built: `DebugSession::runTo()`. The temporary line is the session's own, so no dot shows. It is sent first and the program continues only once debugpy says it can stop there; the next stop, wherever it is, takes it out. This process only, not its children. |
| Smart Step Into | Choose which call on the line to step into | `stepInTargets`, then `stepIn` with `targetId` | debugpy supports both. |
| Step Into My Code | Skips library frames | `justMyCode` | Built as Debug → Step Into Library Code, a per-run toggle (app-wide, off by default). Library files open read-only under a bar with Edit Anyway (anyeditqt's `setReadOnly`); library frames are greyed in the Call Stack. |
| Set Next Statement | Drag the arrow, or Jump to Line | `gotoTargets`, then `goto` | debugpy supports both. Moving to a line can skip code, so it should look and feel like a deliberate act. |
| Return values (done) | After stepping out, the returned value is shown in Variables | launch `showReturnValue: true` | The launch option; debugpy puts `(return) name` in Locals. |
| Rerun (done) | One button | `disconnect`, then launch again | `MainWindow::rerun()`: the selected run, in the mode it had, without asking. Ctrl+Shift+F5, Cmd+Shift+F5 on a Mac. |
| Restart frame | Drop Frame | `restartFrame` | debugpy doesn't advertise `supportsRestartFrame`. Skip it unless that changes. |

## Phase 6a: Run and Debug, several at once (done)

Pulled ahead of Phase 10: everything after it assumes more than one thing can run. Before this, every start went through debugpy, and the window held one `DebugSession` with one Console, one run terminal and one set of debug panes, so a second start had to wait for the first to end. The session itself was already one self-contained run (its own adapter process over stdio, its own `DapClient`, no port), so this was a change to the window, not to the protocol layer.

| Feature | PyCharm / VS Code | Notes |
|---|---|---|
| Run, apart from Debug | Run and Debug buttons; Run Without Debugging (Ctrl+F5) | `RunProcess`: the interpreter on the script, no debugpy and no adapter. Breakpoints are ignored. In the Console, stdout and stderr are read apart, `PYTHONUNBUFFERED` is set and stdin is closed, as under debugpy's `internalConsole`; with Run in Terminal, the interpreter starts in the run's terminal tab. Stop sends SIGTERM (a kill on Windows), then a kill after two seconds. Ctrl+F5, or Ctrl+R on a Mac, where Cmd+F5 is VoiceOver. |
| A tab per configuration | Run and Debug tool windows, a tab per configuration | `RunInstance`: a configuration's tab (output, exit line, and a REPL line for a debug run) and the `RunProcess` or `DebugSession` behind it, made on first use and reused by the next start. Keyed by the configuration's name, or the script's path without a project. The tab's icon says running, paused or done. |
| Several at once | Any number of sessions | Each is its own process tree over its own pipes; nothing is shared but the editors. |
| The selected run | Clicking a session's tab in the Debug window | The run whose tab comes forward. The Call Stack, Variables, Watch, Evaluate, hover values, the REPL line, the step buttons and the arrow all follow it; selecting it also selects its configuration in the toolbar box. A run that pauses takes the panes, unless the selected one is paused too. |
| Run, Debug, Resume | Run 'x', Debug 'x', Resume Program | Three menu items and toolbar buttons. Run and Debug always start what the box shows and say so in the menu, so another configuration in the box (or another tab, with Current File) starts while a run is paused. Resume continues the selected paused run. Keys: Run Ctrl+F5 (Ctrl+R on a Mac), Debug Shift+F9 (Ctrl+D), Resume Cmd+Option+R on a Mac. F5, a key with no menu item, resumes the selected run when it is paused and is what the box shows, and debugs what the box shows otherwise. |
| Breakpoints | Shared by every session | They stay the editors'. A change goes to every live debug session; a new one gets the current set at its start. `Break on Raised Exceptions` goes to every live session too. |
| Rerun | "Process is running. Stop and rerun?" | One instance per configuration, PyCharm's default. Starting one that is running asks; Yes stops it and starts it again in the same tab, as Run or Debug. |
| Stop | Stop, Stop All | Stop stops the selected run (or the only one running); its drop-down lists every run by name, and Debug → Stop All ends them all. Closing a run's tab stops that run. |
| Messages | Event Log | The old Console tab is now Messages: pybenchide's own notes. A program's output never goes there. |

Not done: "Allow multiple instances" of one configuration (two copies of the same configuration at once), and a Debug tool window with per-session sub-tabs. Two configurations of one script cover the first.

Tests: `tests/test_runs.cpp` -- a Run with no debugger loaded and stdin closed, a run beside a paused debug run, the panes and arrow following the selected run, a breakpoint set while two debug runs go stopping both, rerun asked and refused or accepted, closing a running tab, Run in a terminal tab, and `RunProcess` alone.

## Phase 7: Run configurations

| Feature | PyCharm | DAP | Notes |
|---|---|---|---|
| Named configurations | Script or module, parameters, interpreter, working directory, environment variables, kept per project | launch: `program` or `module`, `args`, `python`, `cwd`, `env` | Done for scripts and modules: the toolbar box, Current File, Edit Configurations, `run` in `project.json`. Environment variables too, in 0.5.7: typed `KEY=VALUE` lines and an env file read at each start (`src/envvars.*`), typed over file over pybenchide's own, sent as debugpy's launch `env` and set on the process for Run. |
| `~` and quoting in parameters (done) | Handled like a shell | n/a | `src/runargs.*`: a `~` that starts an unquoted argument, double and single quotes, and empty arguments. A single quote opens only at the start of an argument or after `=`, and only if another closes it, so `C:\Users\O'Brien` keeps its apostrophe. |
| Interpreter picker | Lists project venvs and system interpreters | n/a | Moved to Phase 11, with New Project. Run configurations get it for their Interpreter field. |
| Run as module (done) | `-m package` | launch `module` | `RunProcess::startModule()` and `DebugSession::startModule()` (debugpy's `module` launch); a configuration's `module` in `project.json` in place of `script`. Edit Configurations has Run: Script / Module (python -m), Module a dotted name, checked; switching a package's `__main__.py` fills in its name. The working directory defaults to the project root, first on `sys.path`, so the package imports without `PYTHONPATH`. A package's `__main__.py` starts as its module from the tree, the editor menu and Current File (`Project::moduleFor()`), and the menus say `Run 'sc2'`. Not checked on disk: a module can be installed in the venv. |
| Django, Flask, pytest | Run configuration types | launch `django: true`, `jinja: true`, or `module: pytest` | Later. |

## Phase 8: Threads, processes, attach

| Feature | PyCharm | DAP | Notes |
|---|---|---|---|
| Thread selector | Dropdown above the frames | `threads`, `stackTrace` per thread | `thread` events are tracked already; the selector isn't. |
| Subprocesses (done) | Attaches to child processes automatically ("Attach to subprocess automatically while debugging") | launch `subProcess: true`, initialize `supportsStartDebuggingRequest`, answered with `startDebugging` | Built: each child is a `DebugSession` in attach mode, owned by the run's root session, reached through a stdio-to-TCP relay under the tools interpreter (the app itself still opens no socket; see `dapclient.h`). Debug > Attach to Subprocesses, on by default; off sends `subProcess: false`, so children get no debugpy. A process box over the Call Stack, shown when a run has more than one process; the process that pauses takes the panes unless the one shown is paused or being stepped, and Continue hands them to the next paused one. Breakpoints and exception filters reach every child; output comes through the inherited stdout once (`redirectOutput: false` on the child's attach, or every line came twice). Stop disconnects the root with `terminateDebuggee`, which ends the tree; children close their relays without a disconnect of their own (debugpy prints a NoMoreMessages traceback otherwise). Tested with `multiprocessing.Pool(2)` under fork and spawn (`tests/test_subprocess.cpp`). Not done: a tree view (process, thread, frame) in place of the box; Pause pauses the main process only. |
| Attach to process | Attach to Process by PID | attach `processId` | debugpy injects itself into the process; on macOS that is subject to SIP. |
| Remote attach (done, 0.15.0) | Remote debug server configuration | attach with `connect: {host, port}` and `pathMappings` | A run configuration of its own kind (`attach`, `remoteRoot` in project.json). The root session uses the relay the children use, straight to the listening port, and disconnects without `terminateDebuggee`. Never kills by pid: the pid is another machine's. Tested against a real `debugpy --listen` with a copy of the files (`tests/test_attach.cpp`). Not built: listening for a program that connects to the IDE. |

## Phase 9: Packaging and release (done)

- `scripts/bundle-linux.sh`, `bundle-mac.sh` and `bundle-windows.bat`, each smoke-testing what it made.
- GitHub Actions builds, tests and packages Linux (x86_64 and arm64) and Windows, and publishes the release from a `v*` tag. The macOS and 32-bit Raspberry Pi packages are built by hand.
- Left: macOS notarization, if it is worth a Developer ID.

## Phase 10: Editor basics

Most of this exists in anyeditqt's own app (`app/findbar.*`, its Edit menu and tests) or in its core (`aced::Search`: regex, case, whole word). The work is porting it into this window, not writing it.

| Feature | PyCharm / VS Code | Notes |
|---|---|---|
| Reload files changed on disk (done) | Both reload silently when the buffer is clean, ask when it is not | Built in `src/filewatch.*`: content hashes rather than timestamps, so our own saves and same-byte rewrites are not news; each file's folder watched too, so a replace-by-rename or a delete and recreate is followed; everything rechecked when the app comes back to the front. A modified tab's bar offers Reload / Keep Mine, and until one is chosen Save asks before overwriting. A deleted file's tab is marked "(deleted)" with Close / Keep. First, because it is the only item here that loses work. Today a tab keeps its old text after `git pull` or `git checkout`, and Save writes it back over the new file. A `QFileSystemWatcher` on open files (the tree already uses one): reload a clean buffer in place and keep the caret and breakpoints by line; for a modified one, a bar like the library bar with Reload / Keep Mine. A deleted file marks its tab. |
| Edit menu (done) | Undo, Redo, Cut, Copy, Paste, Select All | Built: those six plus Indent / Unindent show their keys but never take them, as in anyeditqt, so the REPL line, the Python and Args boxes and the terminals keep theirs; chosen from the menu they act on a focused line edit, else the editor. Toggle Comment (Cmd+/; the marker comes from the mode, `#`, `!` for Cisco, `//`, `--`..., none for Markdown), Duplicate Line or Selection (Cmd+D) and Go to Line (`42` or `42:7`; Cmd+L on a Mac, Ctrl+G elsewhere, and Navigate → Back returns) are bound to the editor tabs only, so Ctrl+D in a Linux terminal is still EOF. All in `src/editcommands.*`, one undo step each, refused on read-only library tabs. |
| Editor context menu (done) | Right-click in the text | Built on `EditorWidget::contextMenuRequested`, in `MainWindow::buildEditorMenu()`. Run '<file>' and Debug '<file>' first, as PyCharm puts them (Python files only; `runFile()` / `debugFile()`, so the same as the tree's menu, and refused on library tabs). Then the Edit menu's own Cut, Copy, Paste, Select All and Toggle Comment, so state and keys match; Go to Definition and Find References; Add / Remove Breakpoint on the clicked line, Evaluate '<expr>' (paused only) and Add '<expr>' to Watches, naming the selection or the clicked dotted name. A click outside the selection moves the caret first. Entries that cannot apply are disabled, not hidden. The marker lane has its own menu: that row's breakpoint, the place for Phase 5's breakpoint properties. Run to Cursor joins it with Phase 6. Also fixed: the dark palette's disabled Light role was Qt's white, so Fusion etched every greyed menu entry with a white shadow. |
| Find / Replace in file (done) | Cmd+F, Cmd+R | Ported anyeditqt's `FindBar` into `src/findbar.*` with its 18 tests: under the tabs, every match painted with a count ("3 of 17"), case / whole word / regex, Enter and the arrows step, Replace and Replace All as one undo step, a threaded Replace All with progress and Cancel past 50,000 lines, refreshing as the file changes (a disk reload included). Seeded from a one-line selection. Cmd+F, Cmd+R (Ctrl+F, Ctrl+R off the Mac), F3 / Shift+F3 and on a Mac Cmd+G / Cmd+Shift+G, bound to the editor tabs and the bar only. Replacing is refused on a read-only library tab. Replacements are literal (`$1` is not a capture group), as in anyeditqt. |
| Find in Files (done) | Cmd+Shift+F | Built in `src/findinfiles.*`, wired in `src/mainwindow_find.cpp`. A Find tab in the bottom panel, grouped by file like References, with Aa / Word / .* and a file mask (`*.py`, `*.py, *.txt`). The search is `aced::Search` (the find bar's engine, so the options mean the same and columns are UTF-8 bytes) on a worker thread, cancelled by a newer search or by closing the window. Skips what the tree excludes (the matcher moved to `fsutil::NameFilter`, shared with the tree), any folder with a `pyvenv.cfg` whatever its name, symlinked folders, binary files (`fsutil::looksBinary`: a NUL in the first 8 KB, for Phase 13 too) and files over 10 MB, and counts what it skipped. Open tabs are searched as they stand, unsaved edits included. A one-line selection seeds the field and searches at once; a result opens with its match selected. Without a project it searches the front file's folder. Stops at 10,000 matches and says so. |
| Replace in Files (done) | Cmd+Shift+R | The Find tab with a second row. Works on the ticked results of the last search (`findfiles::Hit::text`), through `MainWindow::changeFiles()`, which Rename uses as well: every file is worked out before any is written. The replacement is literal, as in the find bar. |
| Go to File (done) | Shift Shift / Cmd+Shift+O; Cmd+P | Built: `src/gotofile.*`. A child of the window rather than a popup, so it gets the keyboard under Wayland. The file walk is `fsutil::listFiles()`, shared with Find in Files, on a worker thread each time it opens. Off the Mac, Ctrl+P is bound to the editor and the tree only: in a terminal it is the shell's. |
| Tab menu (done) | Close Others, Close All, Close to the Right, Reopen Closed Tab | Built: `MainWindow::buildTabMenu()`, with Copy Path and Reveal too. Cmd+Shift+T reopens; the list is per project and not saved. |
| Structure (done) | Structure tool window; Outline | Built: `src/structureview.*`, a dock on the left, closed until opened (Alt+7; Cmd+7 on a Mac). `textDocument/documentSymbol` through `LanguageService::symbols()`, which drops the imports jedi lists as if the file defined them. Asked for only while the dock shows, 700 ms after typing stops, and not for files over 30,000 lines. |
| Links in output (done) | Traceback links in the Run window | Built: `src/outputlinks.*`, over each run tab's console. Terminal tabs (Run in Terminal) are anytermqt's and have none yet. |
| Save As, Save All (done) | File menu | `MainWindow::saveEditorAs()` and `saveAll()`. Save As over a file open in another tab is refused. |

## Phase 11: New project and interpreters (mostly done)

Takes over Phase 7's interpreter picker. debugpy and jedi-language-server stay in the tools interpreter; nothing here installs them into a project venv.

| Feature | PyCharm / VS Code | Notes |
|---|---|---|
| File → New Project (done) | New Project dialog: location, interpreter, new or existing environment | Built: `src/newprojectdialog.*` and `src/projectsetup.*`, wired in `src/mainwindow_newproject.cpp`. Location and name (an existing folder keeps its files); base interpreter with the picker and its version under it; a new venv in the project (`venv/`, any valid name) or the interpreter as it is, written to `project.json`; `requirements.txt` and `pip install -e .` offered when the folder has the files; `git init` with a Python `.gitignore`, added to rather than replaced; `main.py`, made the first run configuration and the selected one. Then opens it as the project and starts the setup. |
| Interpreter picker (done) | Add Interpreter: lists system, pyenv, Homebrew, conda interpreters | Built: `src/interpreterfinder.*` and the ▾ of `src/interpreterpicker.*`, beside the toolbar's Python box, the three interpreter fields in Settings and a run configuration's Interpreter. Looks on `PATH`, in `~/.pyenv/versions`, `/opt/homebrew/bin`, `/usr/local/bin`, `/usr/bin`, `/Library/Frameworks/Python.framework`, uv's managed Pythons, conda installs and their envs (on Windows: pyenv-win, `%LOCALAPPDATA%\Programs\Python`, uv's, conda's; not the Store aliases), and venvs in and beside the project. One file is listed once, except venvs. Versions from `python -I -c ...`, four at a time with a timeout; one scan shared by every picker until Search Again. The fields stay editable. |
| Create venv for an open folder (done) | PyCharm offers it when a folder has `requirements.txt` and no interpreter | A bar above the editor when a project opens with `requirements.txt` or `pyproject.toml`, no venv and no interpreter set; Dismiss hides it for the session. Also File → Create Virtual Environment. The same dialog in its venv-only mode. |
| Package output (done) | Shown in a run window | The steps run in a **Setup** tab in the bottom panel: `python -m venv` and `pip install`, or with uv on `PATH` and its box checked, `uv venv` and `uv pip install`. A small Python runner started with the base interpreter runs them in turn (each an argv, passed as JSON in the environment), prints each command, and stops at the first failure with its exit code; no shell quoting on any platform. The language server restarts on success. |
| Packages view (done) | Python Packages tool window | `src/packages.*` and `src/packagesview.*`. Lists with `importlib.metadata`, not `pip list`: it works in venvs without pip, and knows what needs what. The commands run in the Setup tab. |

### First-run setup: the tools interpreter (done, apart from the uv download)

Built: `src/toolssetup.*` and `src/toolssetupdialog.*`, wired in `src/mainwindow_toolssetup.cpp`. Shown when `settings.json` does not exist at launch, after the splash, and from Help → Set Up Python Tools. The venv is `~/.pybenchide/tools`, the folder the README already gave, not `~/.pybenchide/venv`. The output is in the dialog rather than a Setup tab, so a failure is read where it is answered. The last step imports both packages under the new venv; `tools.python` is written only after that. On a Mac without the command line tools, the finder skips `/usr/bin/python3`, a stub that opens Apple's install prompt. **Still to do:** path 2, the uv download, and the project-interpreter question at the end. The plan, as written before:

A new user's first run has no `~/.pybenchide/`, so no tools interpreter: Debug then fails with a hint to `pip install debugpy`, which assumes the user knows what debugpy and jedi-language-server are and where they go. Settings covers it for someone who already knows Python. A first-run wizard should cover everyone else, shown when `~/.pybenchide/settings.json` does not exist (and again from Help or Settings).

Its paths, in order of preference:

1. **A Python already on the machine (the default).** List what `InterpreterFinder` finds, as the ▾ picker does, and let the user pick one. Make `~/.pybenchide/venv` from it and install debugpy and jedi-language-server in a Setup tab with `projectsetup`'s runner, then set `tools.python`. No new download code. This covers macOS and Linux almost always, and Windows for anyone who writes Python.
2. **No usable Python found** (mostly a fresh Windows machine, where `python.exe` is the Store alias the finder skips). Offer to download uv's single binary, pinned by version and checksum, and have it install a managed Python (python-build-standalone, which covers macOS arm64, Linux x86_64 and armv7, Windows x64), make the venv and install the two packages. Not a Python build hosted in this repository, and not one bundled in pybenchide's own packages: 30-50 MB more per download, mostly for people who have Python already, and a project still needs its own interpreter anyway.
3. **Fallback:** python.org, or `winget install Python.Python.3.13`, then the wizard scans again.
4. **Skip:** set it later in Settings, as now.

**Python versions.** The tools' own packages set the floor: debugpy 1.8.23, jedi and jedi-language-server 0.47 require Python 3.10 or newer, and pygls 3.0 (under jedi-language-server) requires 3.11. Run with so far: 3.11, 3.12 and 3.13 (the sandbox's three; CI uses 3.12; the Mac 3.12.6; the Raspberry Pi 3.13). So the picker in the wizard sorts candidates into three tiers rather than offering a free choice:

- **Tested** (3.11 to 3.13): offered first, and preselected.
- **Newer than tested** (3.14 and up, which Homebrew already ships): offered, with a line saying it has not been tested.
- **Too old** (below 3.10, such as macOS's `/usr/bin/python3`, 3.9): listed but not selectable, with the reason.

Whatever is picked, the wizard is not done until `InterpreterProbe` has confirmed that debugpy and jedi-language-server import under the new venv's interpreter; a failed install stays on the wizard with the Setup tab's output, rather than writing a `tools.python` that does not work.

Still to decide: the same question for the PROJECT interpreter. debugpy is loaded into the debugged script by path from the tools venv, so a project on a Python that version of debugpy no longer supports (a 3.9 project, say) may fail to start under Debug even when Run works. The run should say so in words rather than end in a traceback; that needs a test with a 3.9 project first.

## Phase 12: Settings and polish

| Feature | Notes |
|---|---|
| Settings dialog (done, pulled forward) | Built in `src/settingsdialog.*`, wired in `src/mainwindow_settings.cpp`; File → Settings, Cmd+, on a Mac (PreferencesRole: the application menu) and Ctrl+Alt+S elsewhere. Tabs rather than PyCharm's page tree, so pages are added as tabs: **Global** (the tools interpreter, the interpreter without a project, appearance, the three fonts, the splash) and **Project** (its interpreter and its exclusions; with no project open, how to get one). Each interpreter field has Browse (`DontResolveSymlinks`, so a venv's `bin/python` is kept) and a line from `src/interpreterprobe.*`: the version, and debugpy and jedi-language-server wherever that interpreter would run them. Apply and OK write through `AppSettings::write()`, which keeps keys it does not know and refuses a file that does not parse, and through `project.json`; the window applies fonts, the language server, appearance, the Python box and the tree at once. Not modal to the app. Still to come here: Phase 11's interpreter picker in place of typing a path, and Phase 13's file types and external openers as more tabs. |
| Font zoom (done) | Cmd+= / Cmd+- / Cmd+0 for the editor. Saved apart from `fonts.editor.size`, so Actual Size returns to the size chosen in Settings. |
| Code folding (done) | View → Folding over the editor's own folds. `src/editorfolds.*` keeps closed folds across a reload from disk and in `workspace.json`. |
| Word wrap (done), whitespace, rulers | View → Word Wrap is built. Whitespace and a ruler at 79/88/100 from settings need anyeditqt. |
| Git in the gutter | Later: lines changed since HEAD marked in the lane, the branch in the status bar. `git diff --no-color -U0` per file on save. |

## Phase 13: Files and file types

From a day in PyCharm: the tree and the editor treat every file as a text file in the project, and they shouldn't.

| Feature | PyCharm / VS Code | Notes |
|---|---|---|
| Copy, paste and move in the tree (done) | Cmd+C / Cmd+V in the Project view; Copy / Paste in Explorer | Built in 0.5.6: `src/fileops.*` (anyfileqt's copy/move engine, clipboard formats and naming), `src/conflictdialog.*` and `src/pastedialog.*`, used by `ProjectTree`. Cut, Copy and Paste in the tree's menu and on its keys (Delete, and F2 / Shift+F6 for Rename, too), and from the Edit menu with the focus in the tree. Paste opens PyCharm's Copy / Move dialog: the new name filled in with the source's own and the stem selected, and the destination folder, both editable; a paste onto itself is refused, and a name already taken asks Replace / Skip / Keep both, never a silent overwrite. Copies and moves run on a worker thread, under a temporary name renamed into place. The system clipboard works both ways with Finder / Explorer / Nautilus / Dolphin, cut included. Drag and drop came with it: a move inside the tree (Ctrl or Option copies), a copy in from the file manager (Shift or Command moves), always a copy out. Several items can be selected, and the menu then offers only what applies to all of them. A move carries open tabs, unsaved edits, breakpoints and run configurations, as Rename does. Duplicate copies beside the original without a dialog. Still to come: updating imports on a move, as PyCharm's refactoring does. |
| Binary files don't open in the editor (done) | Both detect binary content and show a "binary file" notice instead of text | Before `openFile`: a NUL in the first 8 KB, or a known binary extension (images, archives, `.pyc`, `.so`, `.dll`, `.exe`, `.db`, `.sqlite`, `.pdf`), is treated as binary. A size limit (from settings, 10 MB to start) asks before opening a large text file. A binary file goes to its external opener (below); if it has none, a message says so with Reveal in Finder / Explorer. The Find in Files check (Phase 10) uses the same code. Built in `MainWindow::openPath()`, so every way of opening a file has it: a question with Open with System App (not for a program, which that would run), Reveal and Open as Text. The size limit is fixed at 10 MB. |
| External openers by OS (done) | Open In → Associated Application; VS Code's Open with system default | Tree context menu: Open with System Application, through `QDesktopServices::openUrl`, which uses LaunchServices on macOS, `ShellExecute` on Windows, and `xdg-open` on Linux. In settings: a `fileAssociations` map from a glob to `editor`, `system`, or a command line (`{"*.png": "system", "*.drawio": "system", "*.log": "editor"}`). A command entry can be kept per OS (`mac`, `windows`, `linux`). Double-click and Open follow the map, so a `.png` goes straight to Preview instead of the editor. Text stays `editor` unless a glob says otherwise. Built: Settings → File Types (`src/filetypespage.*`), one table for this and `syntaxAssociations`, and `MainWindow::openAssociated()` for the tree and Go to File. Not for recent files, stack frames, results or a file the desktop hands over, which need the editor. |
| Syntax by file type (done) | File Types settings; VS Code's `files.associations` and the language picker in the status bar | Built: `src/filetypes.*` and `src/languagedialog.*`. `syntaxAssociations` in `settings.json` maps a name or a glob to one of the grammar's modes (`{"*.cfg": "cisco_ios"}`): an exact name wins, then the longest glob, then a few names anyeditqt does not know (`*.j2`), then its own guess. The status bar's language button and View → Language choose one for the tab, or write the setting for every file of that kind. |

## Phase 14: Plugins (done)

Things that are useful beside a Python IDE but not part of one, starting with a database client and an SSH client. A plugin is a Python program in its own process and venv, shown in a tab that pybenchide draws from its description. How to use and write one, and the protocol, are in [docs/PLUGINS.md](docs/PLUGINS.md); the design, and what each step below was done when, in [docs/PLUGIN-DESIGN.md](docs/PLUGIN-DESIGN.md).

| Step | Status |
|---|---|
| 1. Prove it: SQL Bench with SQLite, from a linked folder | Built: View → Plugins → Link Folder, plugin tabs, SQL Bench with SQLite. In use before step 2 starts. |
| 2. Manage it: adding from zips and folders, venvs, removing | Built: View → Plugins → Manage Plugins. Used on Windows with 0.9.7: all four added from their zips. |
| 3. SSH: the `terminal` part and the SSH plugin | Built, ahead of step 2. Used on Windows with 0.9.7, on a Linux server. **Still to try there:** an old device, with legacy ciphers. |
| SFTP, a third plugin | Built on protocol 1 as it was: a second plugin that needs the SSH plugin's connection code, and trees that change under the user. Used on Windows with 0.9.7. |
| Markdown, a fourth plugin | Built (0.9.5), from MOPView. It needed three additions to protocol 1: the `document` part, being handed a file, and tree nodes that start open. Used on Windows with 0.9.7. |
| 4. Freeze protocol 1 | The minimum pybenchide version in `plugin.json` and the tree gaps SFTP showed were added first (0.9.4). Done on 2026-12-26: from here it only grows. |

### Next: MicroPython, a plugin

For Pi hobbyists, most of whom also have a Pico or an ESP32 on the desk. Thonny is installed with Raspberry Pi OS and is often kept for this alone: flashing a board, a REPL over USB serial, and copying files to it. A plugin gives pybenchide the same, on protocol 1 as it is.

| Part | How |
|---|---|
| REPL | The SSH plugin's `terminal` part, with pyserial in place of paramiko. Ctrl+C, Ctrl+D (soft reset) and paste mode pass through as keys. |
| Files on the board | The SFTP plugin's two panes, copy and progress, over mpremote's `fs` (ls, cp, rm, mkdir) in place of SFTP. |
| Run on the board | mpremote's `run` for a file: offered for `.py` files from the tree and the tab's right-click menu, since a plugin can't add to the editor or the toolbar. Stop sends Ctrl+C. |
| Flash a Pico | No tool: in BOOTSEL mode the board is a drive (`RPI-RP2`, `RP2350`); copy the `.uf2` to it. |
| Flash an ESP32 or ESP8266 | esptool (GPLv2 or later). |
| Firmware | Download from micropython.org, chosen by board. Thonny's list of boards and how its dialog leads the user are worth following (MIT); its backend is not, as mpremote does the same more simply. |

Packages, in the plugin's own venv: mpremote (MIT, MicroPython's own tool), pyserial and esptool. No debugger on the board: debugpy doesn't run on MicroPython, and Thonny doesn't debug there either. On Linux a serial port needs the `dialout` group: Raspberry Pi OS's default user has it, and the plugin says so when a port refuses to open.

## Known issues

Checked by hand on 0.5.5, on all three platforms (Linux, macOS arm64, Windows 11): a real app (seccart2 on the Mac, terminaltelemetry2 on Windows) run and debugged as a module, a breakpoint stopping with the call stack, Variables and Evaluate Expression filled, the tools interpreter running debugpy for a project venv without it, and a terminal tab with the project's venv activated. On Windows that includes the drive-letter path match between the editor and debugpy's frames, which had been the first suspect.

- `dap_smoke.py` still uses `debugpy --listen` over TCP. That's fine for its purpose, checking the environment, but it isn't the path the app uses any more. It could gain a `--stdio` mode that matches the app.
- anyeditqt's `THIRD_PARTY_NOTICES.md` has no section for the Network Tech grammars (see this repo's notices).
- Run in Terminal (a script's `input()` in a terminal tab) is tested on Linux only. Terminal tabs themselves are checked by hand everywhere: bash on the Mac with `.venv` activated, and `cmd` on Windows (ConPTY) with `venv\Scripts\activate.bat`. zsh and fish on the Mac are not checked yet.
- `runInTerminal`'s `env` entries with a null value (unset this variable) are ignored: a pty session can add to the inherited environment, not remove from it.
