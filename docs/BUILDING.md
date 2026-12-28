# Building, packaging and testing pybenchide

[README](../README.md) · [Raspberry Pi](RASPBERRY-PI.md) · [Internals](INTERNALS.md)

You need Qt 6.2 or later (Core, Gui, Widgets, Network) and CMake 3.21 or later. To debug anything you also need debugpy, jedi-language-server and ruff, which Help → Set Up Python Tools installs (see [Interpreters](GUIDE.md#interpreters)).

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
./build/pybenchide path/to/script.py
./build/pybenchide path/to/project/
```

The configure step fetches anyeditqt and anytermqt at pinned commits, plus PCRE2, nlohmann/json and utf8proc, which their cores use. Both are used unmodified. To build against a local anyeditqt checkout instead:

```bash
cmake -S . -B build -DFETCHCONTENT_SOURCE_DIR_ANYEDITQT=/path/to/anyeditqt
```

`./build/pybenchide --check` prints which grammar corpus it found and the Qt version, then exits.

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

**The oldest macOS it runs on** is that of the Qt it is built with, which the script reads out of Qt and prints: 13 for the installer's Qt 6.10. Homebrew's Qt is built for the macOS it is installed on, so an app made with it runs on that one and newer only. For a build that others will get, use the installer's.

Avoid Qt 6.11.0 and 6.11.1 on a Mac: they crash on recent macOS when a cursor is made from a picture ([QTBUG-147602](https://bugreports.qt.io/browse/QTBUG-147602)), and 6.11.2 has the fix. pybenchide itself sets no such cursor since 0.13.1, but Qt's own code can. The script warns about them.

The script builds `build-mac/pybenchide.app` and deploys Qt into it with the `macdeployqt` from the same Qt the app linked against. It removes the build's absolute rpath to that Qt and ad-hoc signs the bundle. A smoke test then runs `--check` from inside the bundle, with dyld logging on, and fails unless both Qt and the grammar corpus load from inside the bundle. `--install` copies the bundle to /Applications and registers it, and Finder shows it as PyBenchIDE. `--zip` and `--dmg` write to `dist/`. Run `./scripts/bundle-mac.sh --help` for the options.

Python and debugpy are not in the bundle. Started from Finder or the Dock, the app does not inherit your shell's PATH. When PATH yields only Apple's `/usr/bin/python3`, it looks for `python3` in `/opt/homebrew/bin`, `/usr/local/bin`, `~/.pyenv/shims` and `~/.local/bin`. The same goes for `tools.python`. Each run prints the interpreter it used to its run tab (`[pybenchide] python: ...`), and the tools interpreter when it is a different one (`[pybenchide] debugpy from: ...`). To use a different one, put its full path in the Python box.

Licence texts for everything the binary carries go into `Contents/Resources`; see `THIRD_PARTY_NOTICES.md`.

CI does not build macOS, so for a release the zip is made on a Mac and added by hand. The bundle script does not run the tests; the first three lines do. The last one needs the release to exist, so wait for the tag's run to publish it (or drag both files onto the release page):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=~/Qt/6.10.3/macos
cmake --build build --parallel "$(sysctl -n hw.ncpu)"
ctest --test-dir build --output-on-failure
./scripts/bundle-mac.sh --qt ~/Qt/6.10.3/macos --zip
gh release upload v0.8.0 dist/pybenchide-0.8.0-macos-arm64.zip dist/pybenchide-0.8.0-macos-arm64.zip.sha256
```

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

One binary holds every case, and prints how many ran:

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
- Set Up Python Tools: which Pythons are too old, untested and tested and which is selected first, a folder that is not a venv never emptied, a real venv and pip install (offline, from made-up wheels) setting `tools.python` with an open Settings dialog following, a package that installs but does not import counting as a failure, and Cancel and a refusal changing nothing.
- Adding plugins: a copy from a folder and from a zip (GitHub's one-folder kind too), zips with paths that lead out, links or too much in them refused whole, a real venv and pip install (offline, from made-up wheels), an update keeping `data/`, a failed or stopped install leaving the old plugin and its packages working, a linked plugin whose `requires` changed between starts, a venv whose Python has gone, and removing.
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

The tests run offscreen. They need `python3` with debugpy, jedi-language-server and ruff on PATH, or `PYBENCHIDE_PYTHON` set to an interpreter that has them. The tools-interpreter cases make their bare project venvs from the same one, or from `PYBENCHIDE_TARGET_PYTHON` to test a different Python version. With `PYBENCHIDE_SHOT=/tmp/shot`, the screenshot cases write the README's images; see [README-Claude-Sandbox.md](../README-Claude-Sandbox.md). `./build/pybenchide_tests <substring>` runs only the cases whose names contain that substring, and `PYBENCHIDE_TIMES=1` prints each case's time.

When the tests crash on Windows, they print the case that was running and a stack trace (`tests/crashtrace.h`), since ctest reports only "SegFault".
