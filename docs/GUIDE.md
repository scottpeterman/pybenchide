# pybenchide guide

[README](../README.md) · [Raspberry Pi](RASPBERRY-PI.md) · [Changelog](../CHANGELOG.md)

Everything pybenchide does, in detail: [A tour](#a-tour) · [Debugging](#debugging) · [Code intelligence](#code-intelligence) · [Workspace](#workspace) · [Interpreters](#interpreters) · [Project settings](#project-settings) · [Known gaps](#known-gaps)

## A tour

![pybenchide in light mode, paused at a breakpoint inside summarise()](../screenshots/pybenchide-light.png)

Paused at a breakpoint on its third pass through the loop: the Project tree on the left, the `report` dict opened in Variables, two watches, the call stack, and the run's own tab in the bottom panel. The toolbar holds the interpreter, the arguments, the run configuration, then Run, Debug, Resume, Pause, Stop and the step buttons. View → Appearance switches between dark and light.

**Run and Debug, side by side.** Run starts a script with no debugger in it; Debug starts it under debugpy. Each configuration gets its own tab in the bottom panel, and any number run at once: here `poller.py` keeps running under Run while `inventory` is paused under Debug. The panes follow whichever run's tab is in front; the status bar counts the others.

![poller running under Run while inventory is paused under Debug](../screenshots/pybenchide-runs.png)

**Right-click in the editor.** Run and Debug the file, the clipboard, Toggle Comment, Go to Definition and Find References, then the line's breakpoint (Add, Remove, Disable, Edit), and Evaluate and Add to Watches on the name you clicked.

![The editor's right-click menu on report while paused](../screenshots/pybenchide-editor-menu.png)

**Run configurations.** The box beside Run and Debug says what they start, whichever tab is in front: the script, its parameters, working directory and interpreter, edited in Run/Debug Configurations and kept in the project.

![Run/Debug Configurations with two configurations](../screenshots/pybenchide-runconfigs.png)

**Evaluate Expression and View Value.** Option+F8 evaluates in the paused frame and the result expands like Variables; right-click an item to re-centre on it. View Value shows a whole value, pretty-printed and wrapped, where Variables cuts it short.

![The Evaluate Expression dialog on the report dict, and View Value on INTERFACES](../screenshots/pybenchide-evaluate.png)

**Hover.** While paused, hovering a name shows its live value. Otherwise it shows the signature and first paragraph of its documentation; F1 opens all of it.

![Hovering report while paused shows its value](../screenshots/pybenchide-hover-value.png)

![Hovering append shows its signature and documentation](../screenshots/pybenchide-hover.png)

**Completion.** After `.`, after two letters of a name, or on Ctrl+Space, from the project's own interpreter: a netmiko `conn.` lists netmiko's methods.

![Completion after report. listing dict methods](../screenshots/pybenchide-completion.png)

**Find References and the bottom panel.** Every use of a name, by file, in a References tab next to Messages, Problems, the run tabs and terminal tabs.

![Find References on classify](../screenshots/pybenchide-references.png)

**Terminals.** Local shells in the bottom panel, opened in the project root with its venv activated. Run in Terminal runs the script in one, so `input()` and `getpass` work.

![A terminal tab in the project root](../screenshots/pybenchide-terminal.png)

## Debugging

- **Breakpoints:** click the lane left of the line numbers, or press F9. They stay on their code while you edit. A breakpoint debugpy could not bind shows as a hollow ring. If debugpy moves a breakpoint (one on a blank line goes to the nearest statement), the dot moves with it, with its properties.
- **Breakpoint properties:** right-click the dot (or the line), or Debug → Edit Breakpoint, for a condition (a Python expression), a hit count (`5` or `==5` for the fifth hit, `>=5` from the fifth on, `%3` for every third) and a log message, which makes it a logpoint: it prints to the Run tab, with `{expressions}` filled in, and never stops. Remove once hit takes the breakpoint out the first time it stops the program. Changing any breakpoint in a file while it runs starts the hit counts in that file again. Disable Breakpoint keeps it without sending it, drawn in the gutter's text colour. Hovering the dot shows what it carries. Debug → View Breakpoints (Ctrl+Shift+F8, Cmd+Shift+F8 on a Mac) lists every breakpoint in the open files, to check off, edit, remove or go to, with the exception breakpoints (raised, uncaught, and raised in your code but caught in a library's) below. Debug → Mute Breakpoints keeps them all and stops at none, in every run, with a red note in the status bar while it is on.
- **Run and Debug:** two buttons, as in PyCharm. **Run** (Ctrl+F5; Ctrl+R on a Mac) starts the script under its interpreter with no debugger in it: no debugpy, no adapter process, breakpoints ignored, so a run costs no more than running it from a shell (on a 2 GB Pi that is most of the difference). **Debug** (Shift+F9; Ctrl+D on a Mac) starts it under debugpy. Both always start what the toolbar's box shows, and the Debug menu names it (Run 'inventory', Debug 'inventory'), so picking another configuration in the box, or another tab with Current File, starts a second run while the first is paused. **Resume** continues the selected paused run (Cmd+Option+R on a Mac). **F5** does what VS Code's does: resume the selected run if it is paused and is what the box shows, otherwise debug what the box shows.
- **Several at once:** each run configuration gets its own tab in the bottom panel, with its output and its exit line, reused by its next run. Any number run side by side: a server under Run while a client is paused under Debug, or two configurations of one script under Debug. The run whose tab you bring forward is the selected one: the Call Stack, Variables, Watch, Evaluate, hover values, the REPL line, the step buttons and the execution arrow all follow it, and selecting its tab selects its configuration in the box. A run that pauses takes the panes unless the selected one is paused too. Breakpoints belong to the editor and reach every debug run, including ones set while they run. Starting a configuration that is already running asks whether to stop and rerun it. **Rerun** (Ctrl+Shift+F5; Cmd+Shift+F5 on a Mac) does it without asking: it starts the selected run again as it was, Run or Debug, stopping it first if it is going, and starts one that has ended. Stop stops the selected run; its drop-down, and Debug → Stop All, reach the others. Closing a run's tab stops it.
- **Run configurations:** the box left of Run and Debug says what they start, whichever tab is in front. With Current File selected, they start the tab in front and save it as a configuration named after the file, then select it, as PyCharm does. Right-click → Run or Debug in the tree does the same for that file. Edit Configurations (at the bottom of the box, or Debug → Edit Run Configurations) adds, copies and removes them and edits each one's script, parameters, working directory (blank: the project root), interpreter (blank: the Python box) and environment. The Args box edits the selected configuration's parameters. Double or single quotes keep an argument with spaces together (`--filter 'a b'`, `--filter='a b'`), empty quotes are an empty argument, and a `~` that starts an unquoted argument is your home folder (`-i ~/.ssh/id_rsa`), as in a shell. They need a project; without one, Run and Debug start the current tab, and each file gets its own run tab.
- **Environment variables:** each configuration has an Environment box, one `KEY=VALUE` per line, and an Env file: a `.env` read every time it starts, so editing the file needs no trip through the dialog. The file takes `#` comments, an optional `export `, and single or double quotes; `${VAR}` expansion and values over several lines are not supported. Values typed in the dialog win over the same names in the file, and the file wins over pybenchide's own environment, as VS Code's `env` and `envFile` do. They reach the script under Run, Debug and Run in Terminal alike. Each start prints the names it set and where each came from (`[pybenchide] env: NETLAPSE_VAULT_PASSWORD (from .env), NETLAPSE_PORT`), never a value. A missing env file stops the start with a message instead of running without it. Typed values are saved in `.pybenchide/project.json`, so keep secrets in the env file, out of git.
- **Modules:** a configuration runs a script or a module, as `python -m`. In Edit Configurations, Run → Module (python -m) takes a dotted name (`sc2`, `sc2.tools.probe`) in place of a script; the working directory, the project root unless set, goes first on `sys.path`, so a package in the project imports as it does from a shell there, relative imports included. A package's `__main__.py` starts as its module wherever it is started from: Run and Debug in the tree and the editor menu say `Run 'sc2'`, and Current File with it in front makes an `sc2` module configuration. Switching an existing `__main__.py` script configuration to Module fills in the name. Debug uses debugpy's `module` launch, so breakpoints anywhere in the package bind as usual. A module is not checked for on disk, since it can be installed in the venv (`pytest`).
- **Stepping:** the toolbar's icons are the usual ones (hover for the name and key). Run (Ctrl+F5; Ctrl+R on a Mac), Debug (Shift+F9; Ctrl+D on a Mac), Resume, F5 for either, Pause (F6), Stop (Shift+F5), Step Over (F10), Step Into (F11), Step Out (Shift+F11). On a Mac, where F11 is Show Desktop, the step keys are PyCharm's: Step Over F8, Step Into F7, Step Out Shift+F8. The arrow marks where execution is, and a band marks the frame you are looking at. After a step out of a call, or over one, Variables shows what it returned, as `(return) name`.
- **Run to Cursor:** Alt+F9 (Option+F9 on a Mac), or right-click a line, or the lane beside it, while paused: the program goes on to that line, or to a breakpoint before it. It leaves no breakpoint behind, stops on a line whose own breakpoint has a condition or is muted, and holds for one stop only. A line the debugger cannot stop at, such as one in library code with Step Into Library Code off, leaves the program paused and says so.
- **Library code:** by default Step Into stays in your code and steps over calls into installed packages and the standard library (debugpy's `justMyCode`). Debug → Step Into Library Code, read at the next run, lets it go into them. A file it reaches outside the project, or in any `site-packages`, opens read-only under a yellow bar that names it, with an **Edit Anyway** button. Library frames are greyed in the Call Stack, library tabs are greyed too, and they are not saved with the workspace or added to the recent files. With the option on, Break on Raised Exceptions also stops on raises inside libraries.
- **Call Stack:** click a frame to see its source line, variables and watches. The arrow stays on the line that is actually executing.
- **Variables:** Locals and Globals, expanded lazily, so a large dict costs nothing until you open it.
- **Watch:** type an expression and press Enter. Watches are evaluated in the selected frame each time execution pauses, and saved between runs (per project when one is open). Double-click one to edit it; press Delete to remove it.
- **Evaluate Expression:** Debug → Evaluate Expression (Option+F8 on a Mac, Alt+F8 elsewhere) while paused. The field starts with the editor's selection, or the dotted name under the caret (`self.conn.host`). Enter evaluates in the selected frame; statements run too. Up and Down step through the history, which is kept between sessions. Add to Watches (Cmd+Shift+Enter on a Mac, Ctrl+Shift+Enter elsewhere) puts the expression in Watch. The dialog stays open while you step.
- **Right-click a variable** (in Variables, Watch, or the Evaluate dialog's result): Evaluate Expression opens the dialog already evaluated on it, and from inside the dialog Evaluate Here re-centres it on that item. View Value opens the whole value in its own window: a str as text with its line breaks (or as its repr), anything else pretty-printed to the window's width (or as its repr). Also Copy Value, Copy Name and Add to Watches.
- **Hover values:** while paused, hovering a name shows its value.
- **Exceptions:** the debugger pauses on uncaught exceptions and shows the type and message, for example `ZeroDivisionError: division by zero`. Debug → Break on Raised Exceptions pauses on every raise.
- **Run in Terminal:** Debug → Run in Terminal (also on the toolbar) runs or debugs the script in its own terminal tab, beside its run tab, so `input()`, `getpass` and curses work. The tab is named after the script and reused by that configuration's next run. With it off, the script's output comes to its run tab and its stdin is closed.
- **When a run will not start:** Debug → Log Debugger Traffic shows every DAP (and language server) message in a Debugger Log tab. A run configuration's environment variables never travel in a DAP message, so they are not in it. Debug → Write debugpy Log Files has debugpy write its own logs, to `~/Library/Application Support/pybenchide/debugpy-logs` on a Mac and `~/.local/share/pybenchide/debugpy-logs` on Linux; it is off by default and not remembered, because debugpy's launcher writes the program's whole environment into its log, secrets included. `scripts/dap_smoke.py` runs the same handshake outside the app, which tells you whether a problem is in the environment or in the app.
- **Tracebacks:** a `File "x.py", line 42` in a run tab's output is a link: click it to open that line, and Navigate → Back returns. The `x.py:42:` that pytest and Python's warnings print at the start of a line is one too. Relative paths are taken from the run's working directory, library code opens read-only, and only files that exist are linked. Terminal tabs don't have links yet.

### Attaching to a running program

For a program in a container, on another machine, or started by something else. debugpy has to be installed where it runs. Start it with:

```
python -m debugpy --listen 5678 app.py
```

Add `--wait-for-client` before `app.py` to hold it until you attach, for a bug at startup. Then, in Edit Configurations, Run → Attach to a running program:

| Field | Holds |
|---|---|
| Address | `localhost:5678`, or only the port |
| Local folder | The files here; blank is the project root |
| Remote folder | The same files there, such as `/app`; blank if the path is the same |

Debug attaches; there is nothing for Run to do. Breakpoints, stepping, Variables, Watch and Evaluate work as they do for a program started here, and so do child processes started while attached. What it prints while you are attached comes to its run tab, and a traceback's links open your copy of the file. If breakpoints stay hollow, the two folders don't match.

**Stop lets go and leaves the program running,** also when it is paused, and you can attach again. So does closing the window.

**The port has no password, and whoever reaches it can run code as that program.** `--listen 5678` accepts connections from its own machine only. Reach another machine through SSH, and attach to `localhost:5678`:

```
ssh -N -L 5678:localhost:5678 jump
```

In a container debugpy has to listen on `0.0.0.0:5678`. Publish the port on the host's own loopback, with `-p 127.0.0.1:5678:5678` in `docker run` or `"127.0.0.1:5678:5678"` in a compose file.

## Code intelligence

jedi-language-server runs under the tools interpreter (`tools.python` in `settings.json`, see [Interpreters](#interpreters)), or under the project's interpreter when that isn't set. Either way it reads the project's venv, so completion and Go to Definition reach its packages. Without it the editor and debugger work as before, the status bar says "Python LS: off", and Messages says why.

- **Go to Definition:** F12, Cmd+B, or Cmd+click (Ctrl+click off the Mac). It reaches into the standard library and the venv's `site-packages`. Navigate → Back (Cmd+[ on a Mac, Alt+Left elsewhere) returns.
- **Find References:** Shift+F12 or Option+F7: every use, by file, with each line's text, in a References tab. Double-click jumps.
- **Completion:** opens after `.` or two letters of a name, or on Ctrl+Space (the Control key on a Mac too; Cmd+Space is Spotlight). Up/Down choose, Enter or Tab insert, Esc closes, and Cmd+Z takes an insertion back in one step.
- **Signature help:** after `(` or `,`, the call's signature above the line, the current parameter in bold.
- **Documentation:** hovering a name shows its signature and the first paragraph of its docstring. Navigate → Quick Documentation (F1) opens the whole docstring in a window, its hand-wrapped lines joined back into paragraphs.
- **Problems:** syntax errors, undefined names and unused imports are listed in the Problems tab and underlined in the editor where they are, with the message on hover: red for errors, amber for warnings. They appear once typing pauses, so a line is not flagged in the middle of typing `conn.`. While a file has a syntax error, only that is shown; Python stops at the first one.
- **What ruff checks:** undefined names and unused imports come from ruff, running beside jedi-language-server. It leaves library code, files outside the project, and an `__init__.py`'s imports alone. A `# noqa` comment silences a line. A project's own ruff settings (`builtins`, `per-file-ignores`, `exclude`) are followed, except for which rules to report: that is `lint` in `settings.json`, which is `["F401", "F821", "F823"]` when it isn't there. Give it a list of [ruff rules](https://docs.astral.sh/ruff/rules/) to report others, or `false` to turn it off:

  ```json
  "lint": ["F", "E711"]
  ```
- **Structure:** View → Structure (Alt+7; Cmd+7 on a Mac, with the focus in the editor) lists the file's classes, functions and variables, nested as they are in it, without what it imports. Click one, or press Enter on it, to go there; Navigate → Back returns. The one the caret is in is selected as you move, and the list follows your edits once typing pauses. Closed until you open it, then remembered with the window's layout.
- Navigate → Restart Language Server restarts it by hand; it also restarts when the Python box changes.

## Workspace

- **Projects:** File → Open Folder makes a folder the project, as in VS Code and PyCharm (File → New Project makes one; see below). The Project tree on the left shows its files, folders first, and follows the active tab. Double-click opens a file. Right-click offers Debug 'x.py', New File, New Folder, Cut, Copy, Paste, Duplicate, Rename, Delete (to the trash), Open with System App, Copy Path and Reveal in Finder / Explorer. Shift and Ctrl/Cmd clicks select several items; with several selected the menu offers only what applies to all of them (Open for the files among them, Cut, Copy, Delete, Copy Paths), not Run, New, Paste or Rename, which need one item or one folder. Rename selects the name without its extension, and a renamed file's highlighting follows the new extension. Renaming or moving a file open with unsaved changes keeps the changes in its tab; Delete names any such files in its confirmation, since closing them loses the changes. Runs use the project root as their working directory. Settings live in `.pybenchide/` in the project (see below).
- **Several windows:** File → New Window (Cmd+Shift+N on a Mac) opens an empty one, and File → Open Folder in New Window one with a project. Opening a project while another is open asks which window it should go in; while programs run in this one, only a new window is offered.
  - **Each window is a pybenchide of its own,** with its own language server, terminals and runs, so one that hangs or crashes leaves the others alone. Each has its own icon in the Dock or taskbar, and each takes its own [memory](BENCHMARKS.md).
  - **A project is open in one window at a time.** Opening it again, from a menu or with `pybenchide path/to/project`, brings that window forward. Where the system does not let it come to the front, its icon bounces or flashes.
  - **At the next start,** the project opened last comes back, and not every window.
- **New Project:** File → New Project asks for a location and a name, a base interpreter, and whether to make a venv in the project (`venv/` by default, any name) or use the interpreter as it is. In an existing folder it keeps the files, and offers to install `requirements.txt` and, from `pyproject.toml`, the project itself (`pip install -e .`). It can `git init` with a Python `.gitignore` (added to, never replaced) and write a `main.py` as the first run configuration. The project opens at once; the venv and the installs run in a **Setup** tab in the bottom panel, where pip's progress and errors can be read, and the language server restarts on the new venv when they finish. With uv on PATH, a checkbox uses `uv venv` and `uv pip install` instead.
- **Create venv:** a project that has `requirements.txt` or `pyproject.toml` but no venv and no interpreter set gets a bar above the editor offering one, or File → Create Virtual Environment at any time. Same steps, same Setup tab. Dismiss hides the bar for the session.
- **Interpreter picker:** the ▾ beside the toolbar's Python box, the interpreter fields in Settings and the run configurations' Interpreter lists the interpreters found on this machine with each one's version: venvs in and beside the project first, then PATH, pyenv, Homebrew, python.org's framework builds, uv's managed Pythons and conda. One file is listed once, however many names it has. Search Again looks again; typing a path still works for anything not found.
- **Go to File:** Navigate → Go to File (Cmd+P on a Mac; Ctrl+Shift+N elsewhere, or Ctrl+P from the editor and the tree) lists the project's files and narrows as you type. The best name comes first, then the best path: `ssh` finds `ssh.py` before `ssh_client.py`, and `mwed` finds `mainwindow_editors.cpp`. `ssh.py:42` opens it at line 42, `ssh.py:42:7` at a column too, and a `/` matches folders. Recent files are first when nothing is typed. What the tree excludes and any venv are left out. Without a project it lists the folder of the file in front.
- **Tabs:** right-click a tab for Close, Close Others, Close to the Right, Close All, Copy Path and Reveal. Unsaved changes are asked about once, for all of them together. File → Reopen Closed Tab (Cmd+Shift+T, Ctrl+Shift+T) brings back the last one closed with its caret, as many times as there were tabs.
- **Files that aren't text:** a binary file (a NUL in its first 8 KB, or a known kind such as a PDF, an image or an archive) opens a question instead of a tab: open it with the system's app, reveal it in the file manager, or open it as text anyway. The system's app isn't offered for a program, since that would run it. A text file over 10 MB asks first. Open with System App is in the tree's menu for any file.
- **Word wrap and zoom:** View → Word Wrap, and View → Zoom (Cmd or Ctrl with `+`, `-` and `0`, with the focus in the editor). Both apply to every tab and are remembered. Zoom is on top of the editor font size in Settings, which Actual Size goes back to.
- **Rename:** Edit → Rename (Shift+F6), or right-click a name. It lists every place the name is used, in every file of the project, before changing any; untick what should stay. Under **Not sure** are the comments, strings and objects whose type can't be told that use the same word: tick any to rename them too. Files that aren't open are written directly. Tabs with nothing unsaved are saved; one with unsaved changes gets the new name and is left for you to save. Undo works tab by tab. A name from a library or the standard library can't be renamed.
- **Reformat File:** Edit → Reformat File (Cmd+Option+L on a Mac; Ctrl+Alt+L or Alt+Shift+F elsewhere) runs `ruff format` on the tab, with the project's own ruff settings if it has any. Only the lines that differ change, so breakpoints and folds stay where they are, and one Undo takes it back. It needs ruff, which Help → Set Up Python Tools installs.
- **Folding:** click the triangle beside a line number, or use View → Folding: Fold and Unfold (Cmd+Shift+`[` and `]` on a Mac, Ctrl+Shift elsewhere), Fold All and Unfold All. Python folds by `def`, `class` and block, multi-line imports, calls and docstrings; YAML, TOML, INI, Markdown, JSON and most languages with braces fold too. Find, Go to Definition and a debugger stop open the fold they land in. Closed folds are remembered with the project.
- **Move by word:** Ctrl+Left and Right, with Shift to select (Option on a Mac, where Cmd goes to the end of the line).
- **Save:** File → Save, **Save As** (Ctrl+Shift+S; Cmd+Shift+S on a Mac) and **Save All** (Cmd+Option+S on a Mac), which saves every tab with unsaved changes. After Save As the tab is the new file, breakpoints included, and the old file stays as it was last saved. A file open in another tab is not written over.
- **Status bar:** the caret's line and column in characters, with how much is selected; click it for Go to Line. Beside it is the language the file is coloured as.
- **Language:** click the language in the status bar, or View → Language, to choose from everything the editor can colour. The choice is for that tab until it closes, or, with the box ticked, for every file of that kind. That writes `syntaxAssociations` in `settings.json`, which can also be edited by hand. A pattern is a file name or a wildcard; an exact name wins, then the longest wildcard:

  ```json
  "syntaxAssociations": { "*.cfg": "cisco_ios", "running-config": "cisco_ios", "setup.cfg": "ini" }
  ```

  Settings → File Types has the same list, and what opens each kind of file.

- **File associations:** Settings → File Types has a row for each file name or wildcard, with what opens it from the project tree and Go to File: Default, Editor, System app, a plugin that opens files, or a program (type a command, or Choose Program). Default opens text in the editor and asks about anything else. A command gets the file as its last argument, or where `{file}` is written. When another program opens a file, **Open in Editor** is in the tree's menu too. File → Open, stack frames and search results always use the editor, as does a file already open in a tab. System app never starts a program, such as a `.bat`. The setting is `fileAssociations` in `settings.json`, where an entry can also differ by platform; a project can't set it:

  ```json
  "fileAssociations": { "*.png": "system", "*.log": "editor", "*.drawio": { "mac": "open -a draw.io", "linux": "drawio" } }
  ```

- **Packages:** View → Packages lists what is installed for the project's interpreter, with each package's version and summary. Hover a name to see which packages need it.
  - **Install:** type what you would after `pip install`: names, `"rich>=13"`, `-r requirements.txt`, `-e .`. A pasted `pip install ...` works too.
  - **Upgrade and Uninstall** act on the selected packages. Uninstall asks first, and says what else needs them. Upgrade leaves out editable ones, since PyPI's version would replace the one you are working on.
  - **Check for Updates** asks PyPI, and puts what can be upgraded at the top. Nothing is asked until you click it.
  - The commands run in the Setup tab, where you can read what they say. It goes back to the list when they succeed.
  - It uses the interpreter's pip, or `uv` when there is no pip, as in a venv that uv made. A system Python that refuses packages is shown but not changed; use Create venv.

  ![Packages, after Check for Updates](../screenshots/pybenchide-packages.png)

- **Edit menu:** Undo, Redo, Cut, Copy, Paste and Select All (on whatever line edit has the focus, otherwise the editor), Indent and Unindent, **Toggle Comment** (Cmd+/ on a Mac, Ctrl+/ elsewhere), **Duplicate Line or Selection** (Cmd+D / Ctrl+D) and **Go to Line** (Cmd+L on a Mac, Ctrl+G elsewhere; `42` or `42:7`, and Navigate → Back returns). Toggle Comment uses the file type's marker: `#` for Python, shell and YAML, `!` for Cisco configs, `//`, `--` and so on; it comments a block at its smallest indent and uncomments it when every line is already commented. Each command is one undo step.
- **Files in the tree:** Cut, Copy and Paste (Ctrl+X/C/V, Cmd on a Mac, with the focus in the tree, or the Edit menu) use the system clipboard in the formats Nautilus, Dolphin, Explorer and Finder use. Files copied or cut in the file manager paste into the tree, and files copied here paste there. A cut pastes as a move, except into Finder, which has no cut. Paste opens a Copy (or Move) dialog as PyCharm's does: for one item, a new name prefilled with its own, and the destination folder, both editable. A name already taken asks Replace, Skip or Keep both. Drag and drop: inside the tree a drag moves (Ctrl copies; Option on a Mac); a drop from the file manager copies (Shift moves; Command on a Mac); a drag out of the tree is always a copy. The folder a drop lands in is shaded, and a collapsed folder opens under a hovering drag. Delete (Cmd+Delete on a Mac) sends the selection to the trash, and F2 or Shift+F6 renames. Copies and moves run on a worker thread with their progress in the status bar, write each file under a temporary name and rename it into place, and copy symlinks as links. A move carries open tabs, breakpoints and run configurations along, as a rename does. The engine and clipboard code come from anyfileqt.
- **Right-click in the editor:** Run and Debug the file (Python files; the same as the tree's: its configuration, added if needed, becomes the selected one), Cut, Copy, Paste, Select All, Toggle Comment, Go to Definition and Find References, then Add or Remove Breakpoint on that line, Evaluate and Add to Watches. Evaluate and Add to Watches name what they will use, the selection or the dotted name you clicked (`conn.host`); Evaluate needs a paused run, and a watch can be added any time. A right-click outside the selection moves the caret there first, as in PyCharm and VS Code. Entries that do not apply are greyed, and a read-only library tab refuses the edits and the runs. Right-click in the breakpoint lane for that line's breakpoint alone.
- **Find and Replace:** Edit → Find (Cmd+F on a Mac, Ctrl+F elsewhere) and Replace (Cmd+R / Ctrl+R) open a bar under the editor, filled from the selected text. Every match is highlighted, with a count such as "3 of 17", and Match Case, Whole Word and regular expressions are toggles on the bar. Enter, the arrows, F3 and Shift+F3 (Cmd+G and Cmd+Shift+G on a Mac) step through them; Replace and All replace, each as one undo step, and on a very large file Replace All runs with a progress bar and Cancel. Esc closes the bar. The replacement is literal text: `$1` is not a capture group. The bar is anyeditqt's.
- **Find in Files:** Edit → Find in Files (Cmd+Shift+F on a Mac, Ctrl+Shift+F elsewhere) searches the project, or without one the folder of the file in front, and lists the matches in a Find tab in the bottom panel, grouped by file; a one-line selection fills the field and searches at once. Match Case, Whole Word and regular expressions mean what they do in the find bar, and a file mask (`*.py`, `*.py, *.txt`) narrows the files. What the Project tree excludes is skipped, along with any folder holding a `pyvenv.cfg` whatever its name, binary files (a NUL in the first 8 KB) and files over 10 MB; the status line counts what was skipped. Open tabs are searched as they stand, unsaved edits included. Activating a result opens the file with the match selected; Esc goes back to the editor. Stops at 10,000 matches and says so.
- **Files changed on disk:** after a `git pull`, a checkout, or an edit in another editor, an open tab with no unsaved changes reloads by itself and keeps its caret and breakpoints by line (a breakpoint past the new end of the file is dropped). A tab with unsaved changes is left as it is, under a yellow bar with **Reload** and **Keep Mine**; until one is chosen, Save asks before overwriting the newer file. A deleted file's tab is marked "(deleted)" and keeps its text, with **Close** and **Keep** on the bar; Save writes the file again, and if the file comes back (switching to a branch that has it), the tab reloads. Files are compared by content, so a save of your own or a checkout that rewrote the same bytes is not reported. Everything is checked again when the app comes back to the front.
- **Bottom panel:** tabs along the bottom of the window. **Messages** has what pybenchide itself has to say (settings, the language server, a file it could not open). Each **run tab** has one configuration's stdout and stderr (stderr in red) and, for a debug run, a REPL line that evaluates in the selected frame while paused; its icon says whether it is running, paused or done. **Problems** and **References** are the language server's. **Terminal** tabs are local shells on anytermqt: + in the panel's corner, View → New Terminal, or Ctrl+Shift+`. Each opens in the project root with the project's venv activated.
- **Light and dark:** View → Appearance → System, Light or Dark, saved between runs. System keeps the native style and follows the desktop as it changes; Light and Dark switch to Qt's Fusion style so the whole window honours the choice. The editor and the terminals follow too.
- **Replace in Files:** Edit → Replace in Files (Cmd+Shift+R on a Mac, Ctrl+Shift+R elsewhere) adds a replacement field to the Find tab, a tick beside each match, and a column showing each line as it will be. Replace changes the ticked matches. The text goes in as typed, with regular expressions too: `$1` is a dollar and a one. If one of the files has changed since the search, or can't be written, nothing is replaced. Files that aren't open are written directly, which can't be undone from pybenchide, so it asks first. Tabs follow the same rules as Rename.
- **Settings:** File → Settings (Cmd+, on a Mac, where it is in the application menu; Ctrl+Alt+S elsewhere) has three tabs. **Global**: the tools interpreter, the interpreter used without a project, View → Appearance, the three fonts and the splash. **Project**: the project's interpreter and what the tree and Find in Files leave out. **File Types**: what opens each kind of file, and the language it is coloured as. Each interpreter field has Browse (which keeps a venv's `bin/python` link rather than following it to the base Python) and a line under it saying what that interpreter is: its version, and whether debugpy and jedi-language-server import under it wherever it would have to run them. Apply and OK write `settings.json` and `project.json` and the window follows at once: fonts, the language server, the toolbar's Python box, the tree. Keys in `settings.json` that the dialog doesn't know are kept; a file that doesn't parse is reported and left alone.
- **Recent:** File → Open Recent lists the last ten projects and files. The last project is reopened at launch unless it is open in another window, File → Reopen Last Project at Startup is off, or you closed it with File → Close Project.
- **Fonts:** `~/.pybenchide/settings.json` sets the font family and size for the app, the editor, and the terminals (Messages, the run tabs, the Debugger Log and the REPL line follow the terminal font). It is written with the defaults on first launch; File → Settings edits it, View → Open Settings File opens it in a tab, and saving it applies the change at once. An empty family or a size of 0 means the system's choice:

  ```json
  {
    "fonts": {
      "ui":       { "family": "", "size": 13 },
      "editor":   { "family": "Menlo", "size": 14 },
      "terminal": { "family": "", "size": 12 }
    },
    "tools": { "python": "~/.pybenchide/tools/bin/python" },
    "splash": true
  }
  ```

- **Splash:** the mountain lion at launch, with the version and what is loading. Once the window is up it stays in front of it until OK (or Enter, or Esc). Ticking "Don't show this at startup" writes `"splash": false` to the same file, changing only that value; set it back to `true` to see it again. `--no-splash` on the command line starts without it once. A number of seconds from an earlier version still reads, 0 as off and anything else as on.
- **Tools interpreter:** `tools.python` in the same file is the Python that has debugpy, jedi-language-server and ruff (see [Interpreters](#interpreters)). Saving a new one restarts the language server under it; the debugger uses it from the next run.

  A file that doesn't parse is reported in Messages and left as it is; the fonts already in use stay.

## Interpreters

pybenchide uses two: the project's, which runs your script, and the tools interpreter, which has debugpy, jedi-language-server and ruff.

pybenchide sets that venv up. The first time it starts, and from Help → Set Up Python Tools, it lists the Pythons on the machine, and Install makes `~/.pybenchide/tools` from the one picked, installs the three packages there and sets it as the tools interpreter once all import. [Plugins](PLUGINS.md) have environments of their own. Python 3.10 or later is needed; 3.11 to 3.13 are what it has been tested with, and the list says so beside any other. On Debian, Ubuntu and Raspberry Pi OS, `python3-venv` has to be installed first.

To do it by hand instead:

```bash
python3 -m venv ~/.pybenchide/tools
~/.pybenchide/tools/bin/pip install debugpy jedi-language-server ruff
```

Then set it as the tools interpreter in File → Settings → Global (Browse to it; the line under the field should show ✓ for debugpy, jedi-language-server and ruff), or in `~/.pybenchide/settings.json` (View → Open Settings File):

```json
"tools": { "python": "~/.pybenchide/tools/bin/python" }
```

Set the project's interpreter in the **Python** box on the toolbar. It defaults to `python3` (`python` on Windows). In a project with a `.venv/` or `venv/` in its root, that venv's interpreter is the default instead, shown greyed in the box. A relative path in the box (`.venv/bin/python`) is taken from the project root.

The two are kept apart the way VS Code and PyCharm keep them: the script runs under the project's interpreter, and debugpy and the language server come from the tools venv, so a project's venv needs neither installed. debugpy's adapter runs under the tools interpreter and starts the script with its own copy of debugpy, by path; the language server reads the project's venv through Jedi. The project can be a different Python version from the tools, as long as debugpy supports it (3.8 and up for debugpy 1.8). debugpy's compiled speedups are built for the tools' Python version, so a project on another version runs under its pure-Python tracer, which can be slower in tight loops.

With `tools.python` empty, they run under the project's interpreter as before, and then have to be installed in each project's venv.

## Project settings

The first time a folder is opened, `.pybenchide/` is created in it:

| File | Holds | Share it? |
|---|---|---|
| `project.json` | `interpreter` (the toolbar's Python box), `run` (the run configurations and the one selected), `args` (Current File's arguments), and `exclude`, the names and wildcards the tree hides | Yes |
| `workspace.json` | open tabs, their caret positions and closed folds, the current tab, watches, expanded tree folders | No: `.pybenchide/.gitignore` lists it |

Paths inside the project are stored relative to its root. Breakpoints are not saved: they last as long as their tab. Edit `exclude` by hand and reopen the project to apply it; the default hides `.git`, `__pycache__`, `.venv`, `venv`, `node_modules`, `.pybenchide`, `*.pyc`, `.DS_Store`, `.idea`, `.vscode`, `.mypy_cache` and `.pytest_cache`. A settings file that does not parse is reported in the console and left untouched rather than overwritten.

## Known gaps

The plan, phase by phase, is in the [roadmap](../ROADMAP.md). The main gaps today:

- **New projects:** the interpreter picker probes each candidate's version but not whether it is broken in other ways.

- **Breakpoint looks:** a conditional breakpoint and a logpoint are drawn as plain dots; the tooltip says which. A mark of their own needs new marker kinds in anyeditqt. Breakpoints are not saved with the project, and logpoint lines can interleave with the script's own output mid-line, since debugpy sends them separately.
- **Attaching:** only to a program started under debugpy, not to any process by its pid.
- **Subprocesses:** children are shown in a process box, not yet a process / thread / frame tree, and Pause pauses the main process only.
- **Platforms:** CI builds, tests and packages Linux (x86_64 and arm64) and Windows, the macOS package is built by hand, and it has been run by hand on all three, on a Raspberry Pi 3 under 32-bit Raspberry Pi OS, and on Debian Bookworm arm64 in a container (see [Raspberry Pi](RASPBERRY-PI.md)). Windows sees the least daily use; path comparison between the editor and debugpy's frames (drive-letter case) is the likeliest thing to need work there.
