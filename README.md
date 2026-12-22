# pybenchide

![PyBenchIDE, Python Development Workbench](resources/splash.png)

A Python debugger and small IDE in a native C++/Qt window: Run and Debug side by side, breakpoints, stepping, variables, watches and Evaluate Expression, with completion, go to definition, find references and diagnostics from a language server, and terminals in the bottom panel.

[debugpy](https://github.com/microsoft/debugpy), the debugger VS Code uses, does the debugging over the [Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/). [jedi-language-server](https://github.com/pappasam/jedi-language-server) answers the questions about the code over the Language Server Protocol, run by the project's own interpreter so it knows the venv's packages. The editor is the widget from [anyeditqt](https://github.com/scottpeterman/anyeditqt), with its 198-language highlighting and folding, and the terminals are [anytermqt](https://github.com/scottpeterman/anytermqt)'s. PyCharm's debugger is the reference for how it should feel.

**Renamed from anydebugqt** in 0.5.0. Settings now live in `~/.pybenchide/` and project settings in `.pybenchide/`; nothing is carried over from `~/.anydebug/` or `.anydebugqt/`, so set `tools.python` again (see Requirements). The old repository URL redirects here.

**New in 0.6.1:** fixes, no new features. pybenchide runs on 32-bit Raspberry Pi OS, where opening any file crashed it, and has been used on a Raspberry Pi 3 with 1 GB (see Raspberry Pi). Stop no longer sometimes ends a debug run with a `NoMoreMessages` traceback from debugpy. When a script and its child processes are debugged together, stepping one process keeps the panes on it when another stops at the same moment. Your settings and projects carry over from 0.6.0 unchanged.

**New in 0.6.0:** breakpoints with a condition, a hit count or a log message (a logpoint prints and never stops), Enable and Disable, Debug → View Breakpoints (Ctrl+Shift+F8, Cmd+Shift+F8 on a Mac) with the exception breakpoints, and Mute Breakpoints. File → New Project, with a venv made in a Setup tab (or uv's), `requirements.txt` installed, `git init` and a `main.py`; a bar offering a venv for a project with `requirements.txt` or `pyproject.toml` and none; and an interpreter picker that lists the Pythons on the machine with their versions. A terminal tab's exit code is now right when its process closes the terminal before it exits (anytermqt 0.2.5 and a fix). Your settings and projects carry over from 0.5.9 unchanged.

**New in 0.5.9:** debugging of child processes. A script's `subprocess` and `multiprocessing` children are debugged with it: breakpoints and exception filters reach every child, a process box over the Call Stack appears when a run has more than one process, and Stop ends the whole tree. Debug → Attach to Subprocesses turns it off. A run configuration's environment variables no longer travel in DAP messages, so Log Debugger Traffic never shows them; debugpy's own log files, which record the whole environment, are now a separate switch, Debug → Write debugpy Log Files, off by default and not remembered. Your settings and projects carry over from 0.5.7 unchanged.

**New in 0.5.7:** environment variables in run configurations. Each one has an Environment box (`KEY=VALUE` per line) and an Env file, a `.env` read every time it starts. Typed values win over the file's. They reach the script under Run, Debug and Run in Terminal, the Output names each variable and where it came from but never its value, and a missing env file stops the start instead of running without it. Keep secrets in the env file, out of git. Your settings and projects carry over from 0.5.6 unchanged.

**New in 0.5.6:** file management in the Project tree. Cut, Copy and Paste work with the focus in the tree, and through the system clipboard with Nautilus, Dolphin, Explorer and Finder both ways. Paste opens a Copy / Move dialog as PyCharm's does, with the new name and destination editable. Drag and drop moves inside the tree and copies in from the file manager. Shift and Ctrl/Cmd clicks select several items, and the menu offers only what applies to all of them. Renaming or moving an open file keeps its unsaved edits, breakpoints and run configuration, and Delete warns before closing a tab with unsaved changes. Your settings and projects carry over from 0.5.5 unchanged.

**New in 0.5.5:** File → Settings (Global and Project tabs, with Browse and a check of each interpreter), Find in Files, Run and Debug of modules (`python -m`, so a package's `__main__.py` works), a splash that waits for OK with "Don't show this at startup", and a fix for PySide6 and PyQt6 scripts run from the Linux package. Your settings and projects carry over from 0.5.0 unchanged.

![pybenchide in dark mode, paused at a breakpoint inside summarise(), with a project open](screenshots/pybenchide-dark.png)

![The same session in light mode](screenshots/pybenchide-light.png)

Paused at a breakpoint on its third pass through the loop: the Project tree on the left, the `report` dict opened in Variables, two watches, the call stack, and the run's own tab in the bottom panel. The toolbar holds the interpreter, the arguments, the run configuration, then Run, Debug, Resume, Pause, Stop and the step buttons. View → Appearance switches between dark and light.

Status: early, and in daily use on real network automation scripts (netmiko against live devices). Built, tested and packaged on Linux, macOS and Windows by CI; each [release](https://github.com/scottpeterman/pybenchide/releases) has a tarball for Linux and zips for macOS and Windows. Python, debugpy and jedi-language-server are not in the packages (see Requirements).

## A tour

**Run and Debug, side by side.** Run starts a script with no debugger in it; Debug starts it under debugpy. Each configuration gets its own tab in the bottom panel, and any number run at once: here `poller.py` keeps running under Run while `inventory` is paused under Debug. The panes follow whichever run's tab is in front; the status bar counts the others.

![poller running under Run while inventory is paused under Debug](screenshots/pybenchide-runs.png)

**Right-click in the editor.** Run and Debug the file, the clipboard, Toggle Comment, Go to Definition and Find References, then the line's breakpoint (Add, Remove, Disable, Edit), and Evaluate and Add to Watches on the name you clicked.

![The editor's right-click menu on report while paused](screenshots/pybenchide-editor-menu.png)

**Run configurations.** The box beside Run and Debug says what they start, whichever tab is in front: the script, its parameters, working directory and interpreter, edited in Run/Debug Configurations and kept in the project.

![Run/Debug Configurations with two configurations](screenshots/pybenchide-runconfigs.png)

**Evaluate Expression and View Value.** Option+F8 evaluates in the paused frame and the result expands like Variables; right-click an item to re-centre on it. View Value shows a whole value, pretty-printed and wrapped, where Variables cuts it short.

![The Evaluate Expression dialog on the report dict, and View Value on INTERFACES](screenshots/pybenchide-evaluate.png)

**Hover.** While paused, hovering a name shows its live value. Otherwise it shows the signature and first paragraph of its documentation; F1 opens all of it.

![Hovering report while paused shows its value](screenshots/pybenchide-hover-value.png)

![Hovering append shows its signature and documentation](screenshots/pybenchide-hover.png)

**Completion.** After `.`, after two letters of a name, or on Ctrl+Space, from the project's own interpreter: a netmiko `conn.` lists netmiko's methods.

![Completion after report. listing dict methods](screenshots/pybenchide-completion.png)

**Find References and the bottom panel.** Every use of a name, by file, in a References tab next to Messages, Problems, the run tabs and terminal tabs.

![Find References on classify](screenshots/pybenchide-references.png)

**Terminals.** Local shells in the bottom panel, opened in the project root with its venv activated. Run in Terminal runs the script in one, so `input()` and `getpass` work.

![A terminal tab in the project root](screenshots/pybenchide-terminal.png)

## What it does

### Debugging

- **Breakpoints:** click the lane left of the line numbers, or press F9. They stay on their code while you edit. A breakpoint debugpy could not bind shows as a hollow ring. If debugpy moves a breakpoint (one on a blank line goes to the nearest statement), the dot moves with it, with its properties.
- **Breakpoint properties:** right-click the dot (or the line), or Debug → Edit Breakpoint, for a condition (a Python expression), a hit count (`5` or `==5` for the fifth hit, `>=5` from the fifth on, `%3` for every third) and a log message, which makes it a logpoint: it prints to the Run tab, with `{expressions}` filled in, and never stops. Disable Breakpoint keeps it without sending it, drawn in the gutter's text colour. Hovering the dot shows what it carries. Debug → View Breakpoints (Ctrl+Shift+F8, Cmd+Shift+F8 on a Mac) lists every breakpoint in the open files, to check off, edit, remove or go to, with the exception breakpoints (raised, uncaught, and raised in your code but caught in a library's) below. Debug → Mute Breakpoints keeps them all and stops at none, in every run, with a red note in the status bar while it is on.
- **Run and Debug:** two buttons, as in PyCharm. **Run** (Ctrl+F5; Ctrl+R on a Mac) starts the script under its interpreter with no debugger in it: no debugpy, no adapter process, breakpoints ignored, so a run costs no more than running it from a shell (on a 2 GB Pi that is most of the difference). **Debug** (Shift+F9; Ctrl+D on a Mac) starts it under debugpy. Both always start what the toolbar's box shows, and the Debug menu names it (Run 'inventory', Debug 'inventory'), so picking another configuration in the box, or another tab with Current File, starts a second run while the first is paused. **Resume** continues the selected paused run (Cmd+Option+R on a Mac). **F5** does what VS Code's does: resume the selected run if it is paused and is what the box shows, otherwise debug what the box shows.
- **Several at once:** each run configuration gets its own tab in the bottom panel, with its output and its exit line, reused by its next run. Any number run side by side: a server under Run while a client is paused under Debug, or two configurations of one script under Debug. The run whose tab you bring forward is the selected one: the Call Stack, Variables, Watch, Evaluate, hover values, the REPL line, the step buttons and the execution arrow all follow it, and selecting its tab selects its configuration in the box. A run that pauses takes the panes unless the selected one is paused too. Breakpoints belong to the editor and reach every debug run, including ones set while they run. Starting a configuration that is already running asks whether to stop and rerun it. Stop stops the selected run; its drop-down, and Debug → Stop All, reach the others. Closing a run's tab stops it.
- **Run configurations:** the box left of Run and Debug says what they start, whichever tab is in front. With Current File selected, they start the tab in front and save it as a configuration named after the file, then select it, as PyCharm does. Right-click → Run or Debug in the tree does the same for that file. Edit Configurations (at the bottom of the box, or Debug → Edit Run Configurations) adds, copies and removes them and edits each one's script, parameters, working directory (blank: the project root), interpreter (blank: the Python box) and environment. The Args box edits the selected configuration's parameters. They need a project; without one, Run and Debug start the current tab, and each file gets its own run tab.
- **Environment variables:** each configuration has an Environment box, one `KEY=VALUE` per line, and an Env file: a `.env` read every time it starts, so editing the file needs no trip through the dialog. The file takes `#` comments, an optional `export `, and single or double quotes; `${VAR}` expansion and values over several lines are not supported. Values typed in the dialog win over the same names in the file, and the file wins over pybenchide's own environment, as VS Code's `env` and `envFile` do. They reach the script under Run, Debug and Run in Terminal alike. Each start prints the names it set and where each came from (`[pybenchide] env: NETLAPSE_VAULT_PASSWORD (from .env), NETLAPSE_PORT`), never a value. A missing env file stops the start with a message instead of running without it. Typed values are saved in `.pybenchide/project.json`, so keep secrets in the env file, out of git.
- **Modules:** a configuration runs a script or a module, as `python -m`. In Edit Configurations, Run → Module (python -m) takes a dotted name (`sc2`, `sc2.tools.probe`) in place of a script; the working directory, the project root unless set, goes first on `sys.path`, so a package in the project imports as it does from a shell there, relative imports included. A package's `__main__.py` starts as its module wherever it is started from: Run and Debug in the tree and the editor menu say `Run 'sc2'`, and Current File with it in front makes an `sc2` module configuration. Switching an existing `__main__.py` script configuration to Module fills in the name. Debug uses debugpy's `module` launch, so breakpoints anywhere in the package bind as usual. A module is not checked for on disk, since it can be installed in the venv (`pytest`).
- **Stepping:** the toolbar's icons are the usual ones (hover for the name and key). Run (Ctrl+F5; Ctrl+R on a Mac), Debug (Shift+F9; Ctrl+D on a Mac), Resume, F5 for either, Pause (F6), Stop (Shift+F5), Step Over (F10), Step Into (F11), Step Out (Shift+F11). On a Mac, where F11 is Show Desktop, the step keys are PyCharm's: Step Over F8, Step Into F7, Step Out Shift+F8. The arrow marks where execution is, and a band marks the frame you are looking at.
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

### Code intelligence

jedi-language-server runs under the tools interpreter (`tools.python` in `settings.json`, see Requirements), or under the project's interpreter when that isn't set. Either way it reads the project's venv, so completion and Go to Definition reach its packages. Without it the editor and debugger work as before, the status bar says "Python LS: off", and Messages says why.

- **Go to Definition:** F12, Cmd+B, or Cmd+click (Ctrl+click off the Mac). It reaches into the standard library and the venv's `site-packages`. Navigate → Back (Cmd+[ on a Mac, Alt+Left elsewhere) returns.
- **Find References:** Shift+F12 or Option+F7: every use, by file, with each line's text, in a References tab. Double-click jumps.
- **Completion:** opens after `.` or two letters of a name, or on Ctrl+Space (the Control key on a Mac too; Cmd+Space is Spotlight). Up/Down choose, Enter or Tab insert, Esc closes, and Cmd+Z takes an insertion back in one step.
- **Signature help:** after `(` or `,`, the call's signature above the line, the current parameter in bold.
- **Documentation:** hovering a name shows its signature and the first paragraph of its docstring. Navigate → Quick Documentation (F1) opens the whole docstring in a window, its hand-wrapped lines joined back into paragraphs.
- **Problems:** syntax errors are listed in the Problems tab, their rows are tinted, and the message shows on hover. They appear once typing pauses, so a line is not flagged in the middle of typing `conn.`.
- Navigate → Restart Language Server restarts it by hand; it also restarts when the Python box changes.

### Workspace

- **Projects:** File → Open Folder makes a folder the project, as in VS Code and PyCharm (File → New Project makes one; see below). The Project tree on the left shows its files, folders first, and follows the active tab. Double-click opens a file. Right-click offers Debug 'x.py', New File, New Folder, Cut, Copy, Paste, Rename, Delete (to the trash), Copy Path and Reveal in Finder / Explorer. Shift and Ctrl/Cmd clicks select several items; with several selected the menu offers only what applies to all of them (Open for the files among them, Cut, Copy, Delete, Copy Paths), not Run, New, Paste or Rename, which need one item or one folder. Rename selects the name without its extension, and a renamed file's highlighting follows the new extension. Renaming or moving a file open with unsaved changes keeps the changes in its tab; Delete names any such files in its confirmation, since closing them loses the changes. Runs use the project root as their working directory. Settings live in `.pybenchide/` in the project (see below).
- **New Project:** File → New Project asks for a location and a name, a base interpreter, and whether to make a venv in the project (`venv/` by default, any name) or use the interpreter as it is. In an existing folder it keeps the files, and offers to install `requirements.txt` and, from `pyproject.toml`, the project itself (`pip install -e .`). It can `git init` with a Python `.gitignore` (added to, never replaced) and write a `main.py` as the first run configuration. The project opens at once; the venv and the installs run in a **Setup** tab in the bottom panel, where pip's progress and errors can be read, and the language server restarts on the new venv when they finish. With uv on PATH, a checkbox uses `uv venv` and `uv pip install` instead.
- **Create venv:** a project that has `requirements.txt` or `pyproject.toml` but no venv and no interpreter set gets a bar above the editor offering one, or File → Create Virtual Environment at any time. Same steps, same Setup tab. Dismiss hides the bar for the session.
- **Interpreter picker:** the ▾ beside the toolbar's Python box, the interpreter fields in Settings and the run configurations' Interpreter lists the interpreters found on this machine with each one's version: venvs in and beside the project first, then PATH, pyenv, Homebrew, python.org's framework builds, uv's managed Pythons and conda. One file is listed once, however many names it has. Search Again looks again; typing a path still works for anything not found.
- **Edit menu:** Undo, Redo, Cut, Copy, Paste and Select All (on whatever line edit has the focus, otherwise the editor), Indent and Unindent, **Toggle Comment** (Cmd+/ on a Mac, Ctrl+/ elsewhere), **Duplicate Line or Selection** (Cmd+D / Ctrl+D) and **Go to Line** (Cmd+L on a Mac, Ctrl+G elsewhere; `42` or `42:7`, and Navigate → Back returns). Toggle Comment uses the file type's marker: `#` for Python, shell and YAML, `!` for Cisco configs, `//`, `--` and so on; it comments a block at its smallest indent and uncomments it when every line is already commented. Each command is one undo step.
- **Files in the tree:** Cut, Copy and Paste (Ctrl+X/C/V, Cmd on a Mac, with the focus in the tree, or the Edit menu) use the system clipboard in the formats Nautilus, Dolphin, Explorer and Finder use. Files copied or cut in the file manager paste into the tree, and files copied here paste there. A cut pastes as a move, except into Finder, which has no cut. Paste opens a Copy (or Move) dialog as PyCharm's does: for one item, a new name prefilled with its own, and the destination folder, both editable. A name already taken asks Replace, Skip or Keep both. Drag and drop: inside the tree a drag moves (Ctrl copies; Option on a Mac); a drop from the file manager copies (Shift moves; Command on a Mac); a drag out of the tree is always a copy. The folder a drop lands in is shaded, and a collapsed folder opens under a hovering drag. Delete (Cmd+Delete on a Mac) sends the selection to the trash, and F2 or Shift+F6 renames. Copies and moves run on a worker thread with their progress in the status bar, write each file under a temporary name and rename it into place, and copy symlinks as links. A move carries open tabs, breakpoints and run configurations along, as a rename does. The engine and clipboard code come from anyfileqt.
- **Right-click in the editor:** Run and Debug the file (Python files; the same as the tree's: its configuration, added if needed, becomes the selected one), Cut, Copy, Paste, Select All, Toggle Comment, Go to Definition and Find References, then Add or Remove Breakpoint on that line, Evaluate and Add to Watches. Evaluate and Add to Watches name what they will use, the selection or the dotted name you clicked (`conn.host`); Evaluate needs a paused run, and a watch can be added any time. A right-click outside the selection moves the caret there first, as in PyCharm and VS Code. Entries that do not apply are greyed, and a read-only library tab refuses the edits and the runs. Right-click in the breakpoint lane for that line's breakpoint alone.
- **Find and Replace:** Edit → Find (Cmd+F on a Mac, Ctrl+F elsewhere) and Replace (Cmd+R / Ctrl+R) open a bar under the editor, filled from the selected text. Every match is highlighted, with a count such as "3 of 17", and Match Case, Whole Word and regular expressions are toggles on the bar. Enter, the arrows, F3 and Shift+F3 (Cmd+G and Cmd+Shift+G on a Mac) step through them; Replace and All replace, each as one undo step, and on a very large file Replace All runs with a progress bar and Cancel. Esc closes the bar. The replacement is literal text: `$1` is not a capture group. The bar is anyeditqt's.
- **Find in Files:** Edit → Find in Files (Cmd+Shift+F on a Mac, Ctrl+Shift+F elsewhere) searches the project, or without one the folder of the file in front, and lists the matches in a Find tab in the bottom panel, grouped by file; a one-line selection fills the field and searches at once. Match Case, Whole Word and regular expressions mean what they do in the find bar, and a file mask (`*.py`, `*.py, *.txt`) narrows the files. What the Project tree excludes is skipped, along with any folder holding a `pyvenv.cfg` whatever its name, binary files (a NUL in the first 8 KB) and files over 10 MB; the status line counts what was skipped. Open tabs are searched as they stand, unsaved edits included. Activating a result opens the file with the match selected; Esc goes back to the editor. Stops at 10,000 matches and says so.
- **Files changed on disk:** after a `git pull`, a checkout, or an edit in another editor, an open tab with no unsaved changes reloads by itself and keeps its caret and breakpoints by line (a breakpoint past the new end of the file is dropped). A tab with unsaved changes is left as it is, under a yellow bar with **Reload** and **Keep Mine**; until one is chosen, Save asks before overwriting the newer file. A deleted file's tab is marked "(deleted)" and keeps its text, with **Close** and **Keep** on the bar; Save writes the file again, and if the file comes back (switching to a branch that has it), the tab reloads. Files are compared by content, so a save of your own or a checkout that rewrote the same bytes is not reported. Everything is checked again when the app comes back to the front.
- **Bottom panel:** tabs along the bottom of the window. **Messages** has what pybenchide itself has to say (settings, the language server, a file it could not open). Each **run tab** has one configuration's stdout and stderr (stderr in red) and, for a debug run, a REPL line that evaluates in the selected frame while paused; its icon says whether it is running, paused or done. **Problems** and **References** are the language server's. **Terminal** tabs are local shells on anytermqt: + in the panel's corner, View → New Terminal, or Ctrl+Shift+`. Each opens in the project root with the project's venv activated.
- **Light and dark:** View → Appearance → System, Light or Dark, saved between runs. System keeps the native style and follows the desktop as it changes; Light and Dark switch to Qt's Fusion style so the whole window honours the choice. The editor and the terminals follow too.
- **Settings:** File → Settings (Cmd+, on a Mac, where it is in the application menu; Ctrl+Alt+S elsewhere) has two tabs. **Global**: the tools interpreter, the interpreter used without a project, View → Appearance, the three fonts and the splash. **Project**: the project's interpreter and what the tree and Find in Files leave out. Each interpreter field has Browse (which keeps a venv's `bin/python` link rather than following it to the base Python) and a line under it saying what that interpreter is: its version, and whether debugpy and jedi-language-server import under it wherever it would have to run them. Apply and OK write `settings.json` and `project.json` and the window follows at once: fonts, the language server, the toolbar's Python box, the tree. Keys in `settings.json` that the dialog doesn't know are kept; a file that doesn't parse is reported and left alone.
- **Recent:** File → Open Recent lists the last ten projects and files. The last project is reopened at launch unless File → Reopen Last Project at Startup is off, or you closed it with File → Close Project.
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
- **Tools interpreter:** `tools.python` in the same file is the Python that has debugpy and jedi-language-server (see Requirements). Saving a new one restarts the language server under it; the debugger uses it from the next run.

  A file that doesn't parse is reported in Messages and left as it is; the fonts already in use stay.

## Requirements

- Qt 6.2 or later (Core, Gui, Widgets, Network) and CMake 3.21 or later
- debugpy and jedi-language-server, in a tools venv of their own

pybenchide sets that venv up. The first time it starts, and from Help → Set Up Python Tools, it lists the Pythons on the machine, and Install makes `~/.pybenchide/tools` from the one picked, installs both packages there and sets it as the tools interpreter once both import. Python 3.10 or later is needed; 3.11 to 3.13 are what it has been tested with, and the list says so beside any other. On Debian, Ubuntu and Raspberry Pi OS, `python3-venv` has to be installed first.

To do it by hand instead:

```bash
python3 -m venv ~/.pybenchide/tools
~/.pybenchide/tools/bin/pip install debugpy jedi-language-server
```

Then set it as the tools interpreter in File → Settings → Global (Browse to it; the line under the field should show debugpy ✓ and jedi-language-server ✓), or in `~/.pybenchide/settings.json` (View → Open Settings File):

```json
"tools": { "python": "~/.pybenchide/tools/bin/python" }
```

Set the project's interpreter in the **Python** box on the toolbar. It defaults to `python3` (`python` on Windows). In a project with a `.venv/` or `venv/` in its root, that venv's interpreter is the default instead, shown greyed in the box. A relative path in the box (`.venv/bin/python`) is taken from the project root.

The two are kept apart the way VS Code and PyCharm keep them: the script runs under the project's interpreter, and debugpy and the language server come from the tools venv, so a project's venv needs neither installed. debugpy's adapter runs under the tools interpreter and starts the script with its own copy of debugpy, by path; the language server reads the project's venv through Jedi. The project can be a different Python version from the tools, as long as debugpy supports it (3.8 and up for debugpy 1.8). debugpy's compiled speedups are built for the tools' Python version, so a project on another version runs under its pure-Python tracer, which can be slower in tight loops.

With `tools.python` empty, both run under the project's interpreter as before, and then debugpy and jedi-language-server have to be installed in each project's venv.

## Raspberry Pi

pybenchide is a candidate for a Pi: it is native Qt and Python, with no JVM and no browser engine.

**Tested on a Raspberry Pi 3 Model B (1 GB)**, under 32-bit Raspberry Pi OS (Debian 13 Trixie, an ARMv6 userland) with Qt 6.8.2 and GCC 14, on its Wayland desktop. Built from source in about 37 minutes, then New Project made a venv in the Setup tab, a breakpoint stopped, and Evaluate Expression answered.

![pybenchide on a Raspberry Pi 3's 7-inch touchscreen at 800x480, paused in main.py with the Variables, Watch and Output panes open](screenshots/pybenchide-pi3.png)

On the Pi's 7-inch touchscreen, at its native 800x480: paused in a small project, every pane still in reach.

- **Memory:** with a script paused at a breakpoint and the language server running, pybenchide and its helpers used about 225 MB: the app 101 MB, jedi-language-server 71 MB, debugpy and the script 54 MB. About 470 MB of the 1 GB was still available with the desktop running. (On a Mac the same session measured about 480 MB; PyCharm's was 3.4 GB idle.)
- **Earlier:** built and run in a `debian:bookworm` arm64 container (Raspberry Pi OS's base) on an Apple Silicon Mac, with Qt 6.4.2 and the test suite passing. `./scripts/test-bookworm-arm64.sh` repeats that with Docker, and `--package` makes the package too.

**Not yet tested:** a Pi 4 or 5 and 64-bit Raspberry Pi OS on real hardware, X11 sessions, and anything using GPIO.

**64-bit Raspberry Pi OS:** from the release after 0.6.1, each [release](https://github.com/scottpeterman/pybenchide/releases) has a `linux-aarch64` package for a Pi 3, 4 or 5, built and tested by CI on Debian 12 and started on clean Debian 12 and 13. Unpack it, install the system libraries it uses (most are already there on the desktop image), then run `bin/pybenchide`, or `./install.sh` for a menu entry. The 32-bit `linux-armv7l` package is built by hand on a Pi.

```bash
sudo apt install libproxy1v5 libgomp1 libxcb-cursor0 libxcb-icccm4 libxcb-keysyms1 libxcb-shape0 libxcb-xkb1 libxkbcommon-x11-0 libsm6 libice6
```

To build on a Pi:

```bash
sudo apt install build-essential cmake git qt6-base-dev qt6-wayland libxcb-cursor0 libgl-dev python3-venv
python3 -m venv ~/.venvs/pybenchide
~/.venvs/pybenchide/bin/pip install debugpy jedi-language-server
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j1 --target pybenchide
./build/pybenchide
```

Then set the tools interpreter to `~/.venvs/pybenchide/bin/python` in File → Settings (or `"tools": { "python": "~/.venvs/pybenchide/bin/python" }` in `~/.pybenchide/settings.json`). Projects need nothing installed: a project's own venv is found by itself, and New Project makes one.

- **Memory for the build:** a 1 GB board builds with `-j1` and needs more swap than Raspberry Pi OS's zram gives it. A temporary swap file on disk is enough: `sudo fallocate -l 768M /swapfile`, `sudo chmod 600 /swapfile`, `sudo mkswap /swapfile`, `sudo swapon /swapfile`; afterwards `sudo swapoff /swapfile` and `sudo rm /swapfile`. Boards with more memory can use `-j2`.
- **Disk:** the build needs about 2 GB free with that swap file, a few hundred MB for packages and about 350 MB for the source and build. On a small card, configure with `-DFETCHCONTENT_UPDATES_DISCONNECTED=ON` and then `rm -rf build/_deps/nlohmann_json-src/.git`: 175 MB of nlohmann/json's history the build never reads. Keep the rest of `build/_deps`: the editor reads its grammars from anyeditqt's folder there.
- **`--target pybenchide`** builds the app without the test binary. Drop it to build the tests as well.
- **No PCRE2 JIT on 32-bit Raspberry Pi OS:** its userland is ARMv6, where PCRE2's JIT crashed compiling the highlighter's patterns, so anyeditqt builds PCRE2 without it there and highlighting runs in PCRE2's interpreter. ARMv7 and 64-bit keep the JIT.
- **`libxcb-cursor0`:** without it Qt cannot start under X11 (or over SSH X forwarding) and aborts. On the Wayland desktop `qt6-wayland` is what is used. To start the app from an SSH session onto the Pi's own screen: `WAYLAND_DISPLAY=wayland-0 ./build/pybenchide`.
- **A venv is required for the tools:** Raspberry Pi OS's pip refuses system-wide installs (PEP 668).

## Project settings

The first time a folder is opened, `.pybenchide/` is created in it:

| File | Holds | Share it? |
|---|---|---|
| `project.json` | `interpreter` (the toolbar's Python box), `run` (the run configurations and the one selected), `args` (Current File's arguments), and `exclude`, the names and wildcards the tree hides | Yes |
| `workspace.json` | open tabs and their caret positions, the current tab, watches, expanded tree folders | No: `.pybenchide/.gitignore` lists it |

Paths inside the project are stored relative to its root. Breakpoints are not saved: they last as long as their tab. Edit `exclude` by hand and reopen the project to apply it; the default hides `.git`, `__pycache__`, `.venv`, `venv`, `node_modules`, `.pybenchide`, `*.pyc`, `.DS_Store`, `.idea`, `.vscode`, `.mypy_cache` and `.pytest_cache`. A settings file that does not parse is reported in the console and left untouched rather than overwritten.


## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/pybenchide path/to/script.py
./build/pybenchide path/to/project/
```

The configure step fetches anyeditqt and anytermqt at pinned commits, plus PCRE2, nlohmann/json and utf8proc, which their cores use. Both are used unmodified. To build against a local anyeditqt checkout instead:

```bash
cmake -S . -B build -DFETCHCONTENT_SOURCE_DIR_ANYEDITQT=/path/to/anyeditqt
```

`./build/pybenchide --check` prints which grammar corpus it found and the Qt version, then exits.

## Examples

`examples/` holds scripts for trying the debugger by hand (no-network stepping, a netmiko one-shot, a PySide6 app on three threading models) with a `setup.sh` that makes their venv, and the `settings.json` used on the development machines. See `examples/README.md`.

## Packaging (Linux)

On Ubuntu or Debian, install the build tools once:

```bash
sudo apt install build-essential cmake git qt6-base-dev qt6-wayland libgl-dev python3-venv
```

Then:

```bash
./scripts/bundle-linux.sh --install --tools
./scripts/bundle-linux.sh
./scripts/bundle-linux.sh --qt ~/Qt/6.10.3/gcc_64
```

The script builds into `build-linux/` and stages a relocatable tree in `dist/pybenchide/`: the binary behind a launcher that points it at the tree's own Qt (`lib/`, `plugins/`), the grammar corpus beside it, and the licence texts. A smoke test runs `--check` from the tree and fails unless Qt and the corpus both load from inside it. `bin/qt.conf` keeps Qt from scanning the build machine's plugin directory, and the Wayland plugin groups ship in the tree, so it starts on a Wayland desktop whose own Qt is a different version; the launcher falls back to X11 (`QT_QPA_PLATFORM=wayland;xcb`). Those settings are for pybenchide alone: the launcher records the desktop's own `LD_LIBRARY_PATH`, `QT_PLUGIN_PATH` and `QT_QPA_PLATFORM`, and pybenchide puts them back once Qt has loaded, so a script it runs or debugs, a terminal tab and the language server never see the bundled Qt. In 0.5.0 they did, and a PySide6 script failed to import with an undefined `Qt_6_PRIVATE_API` symbol from the tree's `libQt6DBus` (`src/launchenv.h`). The smoke test checks that `--check` reports the environment restored and the tree's `lib/` gone from it. Install `qt6-wayland` on the build machine so those groups are there to copy. It then writes `dist/pybenchide-<version>-linux-<arch>.tar.gz` with a `.sha256` beside it. `--install` runs the tree's `install.sh`: a link in `~/.local/bin` and a menu entry. `--tools` also makes `~/.pybenchide/tools` (a venv with debugpy and jedi-language-server) and sets `tools.python` in `settings.json`, keeping the rest of the file. The same `install.sh` is in the tarball, so a tree unpacked on another machine installs the same way.

## Packaging (macOS)

```bash
./scripts/bundle-mac.sh
./scripts/bundle-mac.sh --install
./scripts/bundle-mac.sh --qt ~/Qt/6.10.3/macos --zip
```

The script builds `build-mac/pybenchide.app` and deploys Qt into it with the `macdeployqt` from the same Qt the app linked against. It removes the build's absolute rpath to that Qt and ad-hoc signs the bundle. A smoke test then runs `--check` from inside the bundle, with dyld logging on, and fails unless both Qt and the grammar corpus load from inside the bundle. `--install` copies the bundle to /Applications and registers it, and Finder shows it as PyBenchIDE. `--zip` and `--dmg` write to `dist/`. Run `./scripts/bundle-mac.sh --help` for the options.

Python and debugpy are not in the bundle. Started from Finder or the Dock, the app does not inherit your shell's PATH. When PATH yields only Apple's `/usr/bin/python3`, it looks for `python3` in `/opt/homebrew/bin`, `/usr/local/bin`, `~/.pyenv/shims` and `~/.local/bin`. The same goes for `tools.python`. Each run prints the interpreter it used to its run tab (`[pybenchide] python: ...`), and the tools interpreter when it is a different one (`[pybenchide] debugpy from: ...`). To use a different one, put its full path in the Python box.

Licence texts for everything the binary carries go into `Contents/Resources`; see `THIRD_PARTY_NOTICES.md`.

## Packaging (Windows)

From an "x64 Native Tools Command Prompt for VS 2022" (it sets the variables that locate the MSVC runtime; a plain prompt with `cl.exe` on PATH builds, but the deployment then quietly leaves the runtime out):

```bat
scripts\bundle-windows.bat
scripts\bundle-windows.bat --qt C:\Qt\6.10.3\msvc2022_64 --zip
```

The script builds with the MSVC toolchain, deploys Qt into a self-contained folder with the `windeployqt` from that same Qt (not whichever is on PATH), adds the MSVC runtime, the grammar corpus and the licence texts, and smoke-tests the folder with `pybenchide --check`. `--zip` writes `dist\pybenchide-<version>-windows-x64.zip`. Without `--qt` it uses `CMAKE_PREFIX_PATH`, then `Qt6_DIR`, then the newest `C:\Qt\6.*\msvc*_64`. As on the other platforms, Python and its tools are not in the folder: put debugpy and jedi-language-server in the interpreter named by `tools.python` in `%USERPROFILE%\.pybenchide\settings.json`, or in the project's own.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

There are 202 cases in one binary:

- DAP framing tests, and client tests against a scripted fake adapter: out-of-order responses, events, reverse requests and dropped connections.
- Session and window tests against a real debugpy, including Evaluate Expression, the variable context menus and View Value.
- Project tests: `.pybenchide/` round trips, the tree (ported from anyfileqt's folder-tree cases, plus files and exclusions), recent lists, and the window restoring a project and debugging from the tree.
- File operations: the clipboard formats both ways (GNOME, KDE, Windows, anyfileqt), copy names and pointless drops, copy and move on disk (folders, renamed pastes, rename-by-move, a folder into itself, conflicts, symlinks kept relative), the tree's selection, copy and cut pastes through the system clipboard, a cut from a file manager, the project folder never moved, drop rules inside and from outside, drop events end to end, the drop target, the context menu and keys (and what they offer with several items selected), the paste dialog, an open tab following a move, unsaved edits surviving a rename or a move, the highlighting following a new extension, and Delete naming unsaved files.
- Breakpoints against a real debugpy: a condition, a hit count, a logpoint; in the window, Edit Breakpoint adding, cancelling and removing, a disabled breakpoint not stopping and enabled again mid-run, Mute, properties following an adapter move and a reload from disk, the editor menus, the exception filters and the Breakpoints window.
- New projects: the setup steps (venv and pip, uv, as it is), the files New Project writes and git init, the interpreter finder against a made-up home folder (a venv, pyenv, uv, a link on PATH, a broken entry), the picker, the dialog's checks, and the window making a real venv in the Setup tab, the venv bar on a folder with requirements.txt, a failing step, and a project that keeps its interpreter.
- The bottom panel: terminal tabs on real shells, venv activation, and Run in Terminal answering `input()`.
- `settings.json`: defaults, fonts applied live, a broken file left alone.
- File → Settings: `AppSettings::write()` keeping keys it does not edit, a `~/` path as written and a Windows path whole; the interpreter check against the test Python, a bare venv, a missing path and a relative path; the dialog's two tabs and its key, Apply writing `settings.json` and the window following (fonts, tools interpreter, appearance), Browse and the check naming what is missing, Cancel writing nothing, a broken file refused with OK staying open, the interpreter without a project reaching the Python box, and the project's interpreter and exclusions reaching `project.json`, the toolbar and the tree.
- Modules: `python -m` for Run and for Debug (a breakpoint inside the package binding), a relative import in `__main__.py` working, a package's `__main__.py` named as its dotted module (not at the root, not outside, not with a non-identifier folder), `module` round-tripping through `project.json`, Debug from the tree and Current File making a module configuration, the tree and editor menus saying `Run 'netpkg'`, and Edit Configurations switching a `__main__.py` script to its module and refusing a name that is not one.
- Library code: Step Into staying in user code by default, and with Step Into Library Code on, a site-packages module opened read-only under the library bar, greyed in the Call Stack, kept out of the workspace and recents, and unlocked by Edit Anyway.
- The tools interpreter: a project venv with neither debugpy nor jedi-language-server installed is debugged (in its run tab and in a terminal tab) and gets completion and definitions from its own packages, with both tools running from `tools.python`.
- Set Up Python Tools: which Pythons are too old, untested and tested and which is selected first, a folder that is not a venv never emptied, a real venv and pip install (offline, from two made-up wheels) setting `tools.python` with an open Settings dialog following, a package that installs but does not import counting as a failure, and Cancel and a refusal changing nothing.
- Environment variables: the `.env` reader (comments, `export`, both quotes and their escapes, a `#` inside a value, duplicates, a BOM, bad lines by number), typed values winning over the file, `env` and `envFile` round-tripping through `project.json`, the dialog's fields and its refusal of a line that is not `KEY=VALUE`, the variables reaching the script under Run, Debug and Run in Terminal with only names in the Output, and a missing env file stopping the start.
- Run configurations: `project.json` round trips, the Args box following the selection, Start running the selected configuration with another tab in front, a missing script, Debug from the tree, renames, and the Edit Configurations dialog.
- A second project file: breakpoints in an imported file, and Step Into from the keyboard, the action and the toolbar button.
- The toolbar: icons on every debug action, tooltips with the key, Debug turning into Continue while paused.
- Run and Debug side by side: a plain Run with no debugger loaded and stdin closed, a run and a paused debug run at once, the panes and the arrow following the selected run, Debug starting what the box or the tab in front shows while another run is paused (with and without a project), a breakpoint set while two debug runs go reaching both, rerunning a configuration that is running, closing a running tab, Run in a terminal tab, and the plain-run process on its own (exit codes, stderr, Stop).
- Find and Replace: anyeditqt's find bar cases (stepping and wrapping, the count, bad regexes, the toggles, seeding from the selection, Replace only on a real match, Replace All as one undo step, refreshing on edits, Esc), plus read-only tabs refused, the bar following the tab in front and a disk reload, its keys bound to the editor tabs and the bar only, and no two live actions sharing a key.
- The Edit menu: Toggle Comment (block indent, uncomment, selection kept, column-0 ends, blank lines, markers by mode), Duplicate Line or Selection, Go to Line parsing and Back, undo as one step, read-only tabs refused, the clipboard entries never taking keys from other widgets and editing a focused line edit, and the new keys bound to the editor tabs only.
- The splash: the image compiled in and sized to the screen, the version and status drawn in the dark half, OK off until the window is up and then the window's dialog centred on it, "Don't show this at startup" counted on OK and Esc, and the `splash` key in `settings.json`, read and written (only that value changes, a missing key is added, a broken file is left alone).
- Find in Files: tree order with folders first, exclusions, venvs found by `pyvenv.cfg`, binary and oversized files skipped and counted, the file mask, case, whole word and regex as in the find bar, a bad regex refused, unsaved tabs searched as they stand, byte columns on non-ASCII lines, the match limit, cancelling, long lines cut around the match; in the window, the menu and its key, a selection searching at once, a result opening with its match selected, searching a file's folder without a project, the tab closing and coming back, and a newer search replacing one still running.
- The editor's right-click menu: its entries for a Python file and for a text file, the caret following the click unless it lands in the selection, read-only tabs refusing the edits, Add to Watches and Evaluate taking the clicked dotted name (shortened in the label, whole in the watch), the breakpoint entry on the clicked row, the marker lane's own menu, and Run and Debug of the file with and without a project.
- Files changed on disk: the watcher ignoring its own saves and same-content rewrites, following replace-by-rename and delete-then-recreate, and a recheck finding what no event reported; the window reloading a clean tab with its caret and breakpoints, Reload and Keep Mine on a modified one, a deleted file's tab, and a tab renamed in the tree.
- The language server against a real jedi-language-server: go to definition (into the standard library too), find references, incremental sync, diagnostics, and completion, signature help and hover typed with real key events.

The tests run offscreen. They need `python3` with debugpy and jedi-language-server on PATH, or `PYBENCHIDE_PYTHON` set to an interpreter that has them. The tools-interpreter cases make their bare project venvs from the same one, or from `PYBENCHIDE_TARGET_PYTHON` to test a different Python version. With `PYBENCHIDE_SHOT=/tmp/shot`, the screenshot cases write the README's images; see `README-Claude-Sandbox.md`. `./build/pybenchide_tests <substring>` runs only the cases whose names contain that substring, and `PYBENCHIDE_TIMES=1` prints each case's time.

## How it is put together

```
src/dapclient.*      DAP wire: Content-Length framing, seq -> callback map
src/debugsession.*   one debug run: the debugpy process, the handshake, stops, stepping
src/runprocess.*     one plain run: the interpreter on the script, no debugger
src/runinstance.*    a run configuration's tab and whichever of the two runs it
src/mainwindow.*     editor tabs and the docks; turns the runs' signals into UI. One class,
                     its implementation split by area: mainwindow_{actions,breakpoints,debug,
                     editors,find,language,newproject,panel,project,runs,
                     settings}.cpp, with mainwindow_p.h shared
src/project.*        a folder as the project: .pybenchide/project.json and workspace.json
src/projecttree.*    the Project tree, adapted from anyfileqt's navigation pane
src/recents.*        File > Open Recent, in QSettings
src/fsutil.*         natural sort and Reveal in Finder (from anyfileqt), the exclusion matcher, the binary check
src/fileops.*        copy and move jobs, the queue and the file clipboard formats (from anyfileqt)
src/conflictdialog.* Replace / Skip / Keep both (from anyfileqt)
src/pastedialog.*    the tree's Paste dialog: new name and destination
src/findinfiles.*    Edit > Find in Files: the search on a worker thread, and the Find tab
src/appearance.*     View > Appearance: System, Light, Dark, taken from anyeditqt
src/terminaltab.*    a terminal tab: anytermqt's widget and pty session, unmodified
src/appsettings.*    ~/.pybenchide/settings.json: fonts and the tools interpreter, reloaded on save
src/settingsdialog.* File > Settings: the Global and Project tabs
src/interpreterprobe.* what an interpreter is: its version, and whether debugpy and jedi-language-server import
src/runconfigdialog.* Debug > Edit Run Configurations
src/projectsetup.*   New Project's files and git init, project.json, the venv and install steps
src/toolssetup.*     Set Up Python Tools: which Pythons will do, and the steps
src/toolssetupdialog.* its dialog, shown on the first run and from Help
src/newprojectdialog.* File > New Project and Create Virtual Environment
src/interpreterfinder.* the interpreters on this machine, and their versions
src/interpreterpicker.* the ▾ beside an interpreter field
src/breakpointdialog.* Edit Breakpoint: condition, hit count, log message
src/breakpointswindow.* Debug > View Breakpoints, with the exception breakpoints and Mute
src/toolicons.*      the toolbar's icons, drawn with QPainter in light and dark sets
src/splash.*         the launch splash; its image is resources/splash.png, compiled in
src/launchenv.*      gives the packaged launcher's LD_LIBRARY_PATH and Qt variables back, for child processes
src/evaluatedialog.* Debug > Evaluate Expression
src/valueviewer.*    View Value, and the Quick Documentation window
src/lspclient.*      LSP wire: jedi-language-server over stdio, JSON-RPC, initialize/shutdown
src/languageservice.* the editors' side of LSP: document sync, definition, references, diagnostics
src/codeassist.*     completion, signature help and hover
```

The session runs `python -m debugpy.adapter` (under the tools interpreter when one is set) and speaks DAP over its stdin and stdout, the way VS Code runs debugpy. The adapter then starts the script in answer to a `launch` request, under the interpreter named in it (the project's), with debugpy loaded by path from the adapter's own install. The app makes no TCP connection of its own. An earlier version connected to `debugpy --listen` over localhost TCP, and on a managed Mac that connection was accepted and closed by something that wasn't debugpy, while the same handshake from a terminal Python worked. The script's output comes back as DAP `output` events, and its exit code as an `exited` event. With Run in Terminal, debugpy instead sends a `runInTerminal` reverse request and the app starts debugpy's launcher in a terminal tab.

debugpy differs from a plain reading of the DAP spec in one way, written up in `src/debugsession.h`: it answers `launch` (or `attach`) only after `configurationDone`, so the breakpoints have to be sent without waiting for that answer.

Stop runs in a fixed order: answers to requests already sent (for up to half a second; a request debugpy still holds when the disconnect arrives is answered with a `NoMoreMessages` traceback), then one `disconnect` with `terminateDebuggee`, then nothing else to the adapter; its answer (or the adapter exiting) before stdin is closed; and only after three seconds without a clean exit, a kill of what is still running: the script first, by the pid from debugpy's `process` event, then the adapter. Killing the adapter alone would orphan the script, which runs under debugpy's launcher. A request sent after the disconnect reaches an adapter whose server is gone, and debugpy prints a `NoMoreMessages` traceback for it, so requests made while the run is ending are answered empty without being sent.

The language server is jedi-language-server, started with the tools interpreter, or the project's when none is set (`python -c "...cli()"`, since it has no `__main__`). Under the tools interpreter, `initialize` passes the project's interpreter as `workspace.environmentPath`, and Jedi reads that environment through a subprocess of it. It speaks LSP over stdin and stdout with the same Content-Length framing as DAP. UTF-8 positions are negotiated, so the editor's byte columns go over the wire unchanged, and every edit reaches it as an incremental change made straight from the editor's own change records.

The editor needed two additions to anyeditqt, both in its `EditorWidget`: the breakpoint, execution-arrow and line-band API (`addLineMarker`, `markerLaneClicked`, `lineMarkersChanged`, `addRowHighlight`), and `setReadOnly()` for library files. The language features use what it already offers: a `Document` listener, `positionForPoint()`, the caret rectangle, and its undo manager.

## Not yet

The plan, phase by phase with PyCharm's debugger as the reference, is in `ROADMAP.md`. The main gaps today:

- **Editing basics:** no Go to File, tab menu or Structure view yet, and no Replace in Files. Phase 10.
- **New projects:** no Packages view yet (`pip list`, install and uninstall); install from the Setup tab's own runs or a terminal. The interpreter picker probes each candidate's version but not whether it is broken in other ways.

- **Breakpoint looks:** a conditional breakpoint and a logpoint are drawn as plain dots; the tooltip says which. A mark of their own needs new marker kinds in anyeditqt. Breakpoints are not saved with the project, and logpoint lines can interleave with the script's own output mid-line, since debugpy sends them separately.
- **Remote attach:** you can't yet attach to a debugpy already listening on another host or in a container. `DapClient` keeps its TCP transport for this.
- **Subprocesses:** children are shown in a process box, not yet a process / thread / frame tree, and Pause pauses the main process only.
- **Run configurations:** no `~` expansion in arguments yet (Phase 7).
- **Squiggles:** a problem tints its whole row; underlining the exact range needs an API in anyeditqt.
- **More linting:** jedi reports syntax errors only. Undefined names and unused imports need a second server such as `ruff server`.
- **Platforms:** CI builds, tests and packages Linux (x86_64 and arm64), macOS and Windows, and it has been run by hand on all three, on a Raspberry Pi 3 under 32-bit Raspberry Pi OS, and on Debian Bookworm arm64 in a container (see Raspberry Pi above). Windows sees the least daily use; path comparison between the editor and debugpy's frames (drive-letter case) is the likeliest thing to need work there.

## License

GPLv3. See `LICENSE`.
