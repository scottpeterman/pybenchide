# Changelog

Downloads for each version are on the [releases page](https://github.com/scottpeterman/pybenchide/releases).

## 0.15.1 (2026-12-30)

- Fixed: when two threads stopped at nearly the same moment and the first stop was on an exception, the panes could show the older stop while Step went to the newer one's thread.
- Fixed: a thread that went on before its stop was shown could leave the panes showing a paused program that was running. A thread going on by itself no longer ends the stop shown for another.

## 0.15.0 (2026-12-29)

- **Remote attach.** Debug a program that is running already, in a container or on another machine, if it was started with `python -m debugpy --listen`. It is a third kind of run configuration, with an address and the folder the files are in there. Stop lets go of the program and leaves it running. See [the guide](docs/GUIDE.md#attaching-to-a-running-program).
- Fixed: a program that colours its output printed the colour codes into its run tab.
- Fixed: on Windows, stopping a plugin's update could leave the plugin without its packages.
- Fixed: the run box's tooltip said "(missing)" for a configuration that runs a module.
- The guide said there was no Replace in Files. There is, since 0.12.0: Edit → Replace in Files.

## 0.14.0 (2026-12-28)

- **Several windows.** File → New Window, and File → Open Folder in New Window. Each is a process of its own, so one that hangs or crashes leaves the others alone.
- **Opening a project while another is open asks which window** it should go in. While programs run, Open Folder and Open Recent now offer a new window rather than being disabled.
- **A project is open in one window at a time.** Opening it again brings that window forward, also from the command line.
- **Fixed: the macOS package ran only on the macOS it was built on and newer.** 0.13.1's needs macOS 26, though it says 11. `bundle-mac.sh` now builds for the oldest macOS that its Qt runs on, 13 for Qt 6.10, and the app says the same.
- The About box describes what pybenchide is by now.

## 0.13.1 (2026-12-28)

- **Fixed: Add from Zip and Add from Folder crashed on macOS,** for any plugin, in a build with Qt 6.11.0 or 6.11.1. Those crash on recent macOS when an app sets a wait cursor, which only these two did. They no longer do.
- `bundle-mac.sh` warns when it is about to put one of those Qt versions in the app.

## 0.13.0 (2026-12-28)

- **New plugin: Images 0.1.0.** PNG, JPEG, GIF and SVG pictures in a tab: fit, zoom, drag, and the others in the folder.
- **New plugin: Mermaid 0.1.0.** Diagrams from `.mmd` files and Markdown, drawn without a browser. It follows the file as it is saved, says which line is wrong, and exports SVG and PNG.
- View → Zoom is a picture's own when one is in front.
- **For plugin writers:** an `image` part, for a picture to be zoomed and dragged. An addition to protocol 1, which needs 0.13.0.

## 0.12.0 (2026-12-27)

- **Rename.** Edit → Rename (Shift+F6) changes a Python name everywhere the project uses it, and shows every place first. It checks each use of the word itself, because jedi's own search stops at 30 files without saying so.
- **Replace in Files.** Edit → Replace in Files (Cmd+Shift+R, or Ctrl+Shift+R) shows every line as it will be, with a tick beside each match, and changes all the ticked ones or none.
- **Reformat File.** Edit → Reformat File (Cmd+Option+L, or Ctrl+Alt+L) runs `ruff format` on the tab. Breakpoints and folds keep their lines.
- Fixed: in YAML, everything after a `run: |` was coloured as text, and in Markdown everything after a code block as code. Highlighting is closer to right in many other languages too.

## 0.11.0 (2026-12-27)

- **Folding.** View → Folding has Fold, Unfold, Fold All and Unfold All, and closed folds are remembered with the project. Python folds a multi-line `def` from its first line, and imports, calls and docstrings as well. YAML, TOML, INI and Markdown now fold.
- **Move and select by word** with Ctrl+arrow and Ctrl+Shift+arrow, or Option on a Mac. Cmd+arrow on a Mac goes to the start or end of the line.
- Fixed: pressing Enter at the end of a folded line could leave the code under it hidden with no way to open it. The file was not damaged.
- Fixed: Find could stop on a match inside a closed fold without showing it.

## 0.10.0 (2026-12-26)

- **Memory:** the app takes about 50 MB with a project open, down from 137. A language's grammar is read when a file first needs it, and not all 203 at the start. [Benchmarks](docs/BENCHMARKS.md) has the figures for the app and each plugin, and how to measure them.
- **Plugin protocol 1 is frozen.** A plugin written for it now goes on working in later versions. [Plugins](docs/PLUGINS.md) is a guide to writing one, with a small one to start from, and a reference.

## 0.9.7 (2026-12-26)

**Fixed**

- **Saving** a file replaces it only once the new one is written, so a full disk or a crash no longer loses it, and a save that failed says so. Settings and project files had the full-disk half of this.
- Files with CRLF line endings keep them. They were saved with LF.
- **Stop** on a Run ends what the script started too: subprocesses and `multiprocessing` workers. They were left running.
- `logging` output, or anything else on stderr, no longer takes you out of the terminal or tab you are in. A run comes to the front if it ends with an error.
- Scroll back in a run's output and it stays there while more arrives. At the end, it follows as before.

## 0.9.6 (2026-12-25)

- **Packages.** View → Packages lists what is installed for the project's interpreter, and installs, upgrades and uninstalls. Uninstall says which packages still need the one you picked. Check for Updates asks PyPI, only when you click it. Works with pip, and with uv in venvs that have no pip.

## 0.9.5 (2026-12-25)

**New plugin: Markdown 0.1.0**

- Read Markdown in a tab: contents down the side, tables, checklists, code with a Copy link, pictures, and callouts for `Validate:`, `Warning:` and GitHub's `> [!NOTE]` alerts. From MOPView.
- It follows the file. Save it in the editor and the tab shows the change at the place you were reading.
- Right-click a `.md` file in the project tree, or its tab, and choose **Open in Markdown**. To have a double click do that, set `*.md` to Markdown in Settings → File Types.
- Edit → Find and View → Zoom work in it, and its right-click menu saves a PDF.

**For plugin writers**

- A `document` part, for formatted text to read.
- `"opens": ["*.md"]` in `plugin.json`, and `@plugin.on_open`, for a plugin that opens files.
- `node(..., open=True)`, for a tree node that starts open.

All three are additions to protocol 1, and need 0.9.5.

## 0.9.4 (2026-12-25)

- **File associations.** Settings → File Types says what opens each kind of file from the project tree and Go to File (the editor, the system's app or a program of your choice) and which language the editor colours it as. The syntax half was in the status bar and `settings.json` before; now it can be seen and changed in one place.
- **Single quotes in run arguments.** `--filter 'a b'` is one argument now, as in a shell, and so is `--filter='a b'`. An apostrophe inside a word, as in `C:\Users\O'Brien`, stays one. Empty quotes give the script an empty argument, where they used to give it none.
- **For plugin writers:** `"pybenchide": ">=0.9.4"` in `plugin.json` says which version a plugin needs, and an older one refuses it with the reason. A button's handler now always knows of the line selected before it, and a click in a tree no longer waits for a slow folder.

**SFTP plugin 0.1.2:** needs pybenchide 0.9.4. It uses the fix above in place of its own, so the buttons don't wait for folders that are being read.

## 0.9.3 (2026-12-24)

- A plugin's table can let its values be edited: a double click, Enter or F2 opens a value in its cell, or in a window if it is more than a line. An addition to protocol 1, which older versions ignore.
- In plugin tabs, a form with one field has its button beside it, not on a line of its own.

**SQL Bench 0.2.0**

- Values can be typed over in the results, once **Allow Changes** is on. It works for a table's own rows and for a plain SELECT from one table, and a row that something else has changed since it was read is refused. **Undo Edit** takes edits back, and **Set to NULL** is on the right-click menu. Editing needs pybenchide 0.9.3; the rest works from 0.9.0.
- **Allow Changes** is a button now, and not only on the database's right-click menu.
- **Find** shows the rows of a table with some text in any column.
- **Export CSV** writes the whole result to a file.
- **Recent Queries** in the tree has the last 50, to run or to put in the editor.
- Indexes and triggers are listed under their table, and **Count Rows** is on its menu.
- An open transaction is shown, and is asked about before it is lost.

**SFTP plugin 0.1.1**

- A filter for each side: part of a name, or a pattern such as `*.zip`, then Enter.
- **Hide Dotfiles**, for both sides, which is remembered.
- **Go** reads a folder again, so the Refresh button is gone.
- With this version of pybenchide, all of a side's controls take two lines. In 0.9.0 to 0.9.2 it works too, but they take more room.

## 0.9.2 (2026-12-24)

**New plugin: SFTP 0.1.0**

- Your files on one side and the server's on the other. Files and folders are copied either way, one selected at a time, with progress, Stop the Copy, and a question before anything is replaced.
- It logs in as the SSH plugin does: keys, passwords, jump hosts, old ciphers and host keys. It uses the SSH plugin's session file and Defaults if that is installed.
- A copy is written beside the file it replaces and takes its place only when it is whole.

**SSH plugin 0.2.1:** no changes to how it works. Its connection code is now shared with SFTP.

The app itself is unchanged. The plugins are separate downloads on the releases page: `pybenchide-plugin-sftp-0.1.0.zip` and `pybenchide-plugin-ssh-0.2.1.zip`. Add them in View → Plugins → Manage Plugins; they work in 0.9.0 and 0.9.1 too.

## 0.9.1 (2026-12-24)

**SSH plugin 0.2.0**

- **Make and manage sessions.** New Session adds one, filled in from the connection you just made if it isn't saved yet. Right-click a session to edit, duplicate or delete it, or a folder to rename or delete it. The first one starts a session file by itself; New File and Open File use another.
- **The file stays good for other apps.** Fields the plugin doesn't use, such as `credsid` and `DeviceType`, are kept. A file that another program changes is read again, and never written over.
- **Edit as Text** opens the session file in the editor. Saving it there updates the sessions.
- A first connection starts at the top of the terminal instead of partway down.

**Updating the plugin:** download `pybenchide-plugin-ssh-0.2.0.zip` and add it in View → Plugins → Manage Plugins. It replaces the old one and keeps its settings. It works in 0.9.0 too.

## 0.9.0 (2026-12-23)

**New**

- **Plugins.** A plugin is a Python program with a tab of its own, in its own process. View → Plugins → Manage Plugins adds one from a zip or a folder, installs the packages it needs in an environment made for it, and updates or removes it. They are optional, and the plugin interface can still change before it is frozen. See [Plugins](docs/PLUGINS.md).
- **SQL Bench,** a plugin: browse and query SQLite databases, with results that scroll through a million rows. Read-only until you allow changes.
- **SSH,** a plugin: a terminal for network gear, with key, password and interactive logins, jump hosts and session files. When a device only has old ciphers, it shows them and asks before using them.

The plugins are separate downloads on the releases page: `pybenchide-plugin-sqlbench-0.1.0.zip` and `pybenchide-plugin-ssh-0.1.2.zip`.

**Fixed**

- Tab, Shift+Tab and Ctrl+letter keys that pybenchide was taking for itself now reach the terminals.

## 0.8.2 (2026-12-23)

**New**

- **Undefined names and unused imports** are underlined and listed in Problems, checked by [ruff](https://github.com/astral-sh/ruff). A typo like `prnt(x)` is red, an unused import amber. `# noqa` works, and so do a project's own ruff settings for builtins and ignored files. `"lint"` in `settings.json` chooses other rules or turns it off.
- **An app icon,** in the title bar, the task bar, the Dock and the applications menu.

**Changed**

- On Windows the editor, output and terminal tabs use Consolas instead of Courier New, unless you have set a font.

**Fixed**

- Error messages on hover and in dialogs were dark red on the dark theme, and hard to read.

**Updating from 0.8.1:** ruff is a new package in the tools environment. Run Help → Set Up Python Tools again, or install it there yourself and use Navigate → Restart Language Server:

```bash
~/.pybenchide/tools/bin/python -m pip install ruff
```

On Windows, in PowerShell:

```powershell
& "$HOME\.pybenchide\tools\Scripts\python.exe" -m pip install ruff
```

Until then everything else works as before, and Messages says ruff is missing.

## 0.8.1 (2026-12-23)

**New**

- **Squiggles:** a syntax error is underlined where it is, instead of its whole row being tinted. An unclosed bracket or string is marked itself, and a missing `:` is marked at the end of the line. Hover for the message, as before.

**Fixed**

- **Code intelligence after non-ASCII text:** on a line with an accent, an emoji or other non-ASCII text, Go to Definition, Find References, completion, hover and Structure used the wrong column for everything after it, and often found nothing.

Your settings and projects carry over from 0.8.0 unchanged.

## 0.8.0 (2026-12-23)

**New**

- **Structure** (View → Structure; Alt+7, Cmd+7 on a Mac): the current file's classes, functions and variables, nested as they are in it. Click one to go there. It selects the one the caret is in. Closed until you open it.
- **Clickable tracebacks:** `File "x.py", line 42` in a run's output opens that line, and so does the `x.py:42:` that pytest and warnings print. Library code opens read-only.
- **Line and column in the status bar,** with how much is selected. Click it for Go to Line.
- **Language:** the status bar shows what a file is coloured as. Click it to choose another, for the tab or for every file of that kind (`syntaxAssociations` in `settings.json`: `*.cfg` as Cisco IOS, say). `.j2` files are now coloured as Jinja.
- **Save As** (Ctrl+Shift+S, Cmd+Shift+S on a Mac) and **Save All** (Cmd+Option+S on a Mac).
- **Run to Cursor** (Alt+F9, Option+F9 on a Mac), also on the editor's and the marker lane's right-click menus.
- **Rerun** (Ctrl+Shift+F5, Cmd+Shift+F5 on a Mac) and a toolbar button: starts the selected run again without asking.
- **Return values:** after stepping out of a call, or over one, Variables shows what it returned.
- **Remove once hit,** in Edit Breakpoint.
- **`~` in arguments** is your home folder, as in a shell: `~/.ssh/id_rsa` no longer reaches the script as typed.

**Fixed**

- **Memory corruption in terminal tabs:** a program that filled a line to the last column and then inserted or deleted characters could make the terminal write outside the line, and crash later. Fixed in anytermqt.
- **Go to Line** counts characters, not bytes, so `42:7` is right on a line with accents or other non-ASCII text.

Your settings and projects carry over from 0.7.0 unchanged.

## 0.7.0 (2026-12-23)

**New**

- **Set Up Python Tools:** the first time pybenchide starts, and from the Help menu, it lists the Pythons on the machine, makes `~/.pybenchide/tools` from the one you pick, installs debugpy and jedi-language-server there and sets it as the tools interpreter once both import. No more making that venv by hand.
- **64-bit Raspberry Pi package:** every release now has a `linux-aarch64` package for a Pi 3, 4 or 5, built and tested by CI on Debian 12 and started on clean Debian 12 and 13. See [Raspberry Pi](docs/RASPBERRY-PI.md).
- **Go to File** (Cmd+P on a Mac, Ctrl+Shift+N or Ctrl+P elsewhere): type part of a name, and `name:42` for a line.
- **A menu on the tabs:** Close Others, Close to the Right, Close All, Copy Path and Reveal, and Reopen Closed Tab (Cmd/Ctrl+Shift+T).
- **Binary files no longer open as text:** pybenchide asks, and offers the system's app or the file manager. Text files over 10 MB ask first.
- **In the project tree:** Open with System App, and Duplicate.
- **View → Word Wrap and Zoom.**

**Fixed**

- **A crash in the Breakpoints window:** ticking or unticking a breakpoint could crash pybenchide, most often on Windows. The list was rebuilt while Qt was still using the item that was clicked. In the Breakpoints window since 0.6.0.
- **Empty Browse dialogs on Linux:** a package built on a KDE desktop carried KDE's file dialog without the plugins it needs, so every Browse showed an empty list. Packages now carry only Qt's own plugins.
- The test suite no longer writes to the user's own settings on Windows and macOS.
- New Project remembers its last folder with the rest of the saved state. The folder it had is forgotten once.

The README is now a short introduction. The details are in [docs/](docs/), and the release history is in this file.

Your settings and projects carry over from 0.6.1 unchanged.

## 0.6.1 (2026-12-22)

Fixes, no new features. pybenchide runs on 32-bit Raspberry Pi OS, where opening any file crashed it, and has been used on a Raspberry Pi 3 with 1 GB (see [Raspberry Pi](docs/RASPBERRY-PI.md)). Stop no longer sometimes ends a debug run with a `NoMoreMessages` traceback from debugpy. When a script and its child processes are debugged together, stepping one process keeps the panes on it when another stops at the same moment. Your settings and projects carry over from 0.6.0 unchanged.

## 0.6.0 (2026-12-21)

Breakpoints with a condition, a hit count or a log message (a logpoint prints and never stops), Enable and Disable, Debug → View Breakpoints (Ctrl+Shift+F8, Cmd+Shift+F8 on a Mac) with the exception breakpoints, and Mute Breakpoints. File → New Project, with a venv made in a Setup tab (or uv's), `requirements.txt` installed, `git init` and a `main.py`; a bar offering a venv for a project with `requirements.txt` or `pyproject.toml` and none; and an interpreter picker that lists the Pythons on the machine with their versions. A terminal tab's exit code is now right when its process closes the terminal before it exits (anytermqt 0.2.5 and a fix). Your settings and projects carry over from 0.5.9 unchanged.

## 0.5.9 (2026-12-20)

Debugging of child processes. A script's `subprocess` and `multiprocessing` children are debugged with it: breakpoints and exception filters reach every child, a process box over the Call Stack appears when a run has more than one process, and Stop ends the whole tree. Debug → Attach to Subprocesses turns it off. A run configuration's environment variables no longer travel in DAP messages, so Log Debugger Traffic never shows them; debugpy's own log files, which record the whole environment, are now a separate switch, Debug → Write debugpy Log Files, off by default and not remembered. Your settings and projects carry over from 0.5.7 unchanged.

0.5.8 was tagged but not released; its changes are in 0.5.9.

## 0.5.7 (2026-12-20)

Environment variables in run configurations. Each one has an Environment box (`KEY=VALUE` per line) and an Env file, a `.env` read every time it starts. Typed values win over the file's. They reach the script under Run, Debug and Run in Terminal, the Output names each variable and where it came from but never its value, and a missing env file stops the start instead of running without it. Keep secrets in the env file, out of git. Your settings and projects carry over from 0.5.6 unchanged.

## 0.5.6 (2026-12-20)

File management in the Project tree. Cut, Copy and Paste work with the focus in the tree, and through the system clipboard with Nautilus, Dolphin, Explorer and Finder both ways. Paste opens a Copy / Move dialog as PyCharm's does, with the new name and destination editable. Drag and drop moves inside the tree and copies in from the file manager. Shift and Ctrl/Cmd clicks select several items, and the menu offers only what applies to all of them. Renaming or moving an open file keeps its unsaved edits, breakpoints and run configuration, and Delete warns before closing a tab with unsaved changes. Your settings and projects carry over from 0.5.5 unchanged.

## 0.5.5 (2026-12-19)

File → Settings (Global and Project tabs, with Browse and a check of each interpreter), Find in Files, Run and Debug of modules (`python -m`, so a package's `__main__.py` works), a splash that waits for OK with "Don't show this at startup", and a fix for PySide6 and PyQt6 scripts run from the Linux package. Your settings and projects carry over from 0.5.0 unchanged.

## 0.5.0 (2026-12-18)

The first release as pybenchide, **renamed from anydebugqt**. Settings now live in `~/.pybenchide/` and project settings in `.pybenchide/`; nothing is carried over from `~/.anydebug/` or `.anydebugqt/`. The old repository URL redirects here. Adds the launch splash.

## 0.4.0 (2026-12-18)

The last release as anydebugqt. Run and Debug become separate actions, and any number of runs go side by side, each in its own tab. The editor gets a right-click menu, with Run and Debug of the file.

## 0.3.0 (2026-12-18)

Open files reload when they change on disk. The Edit menu, with Toggle Comment, Duplicate and Go to Line, and Find and Replace in the editor.

## 0.2.0 (2026-12-18)

The first release, with packages for Linux, macOS and Windows. Breakpoints, stepping, Step Into Library Code, variables, watches, Evaluate Expression and View Value; projects with a tree, recents and run configurations; completion, hover, definitions, references and diagnostics from jedi-language-server; terminals in the bottom panel; and a separate tools interpreter.
