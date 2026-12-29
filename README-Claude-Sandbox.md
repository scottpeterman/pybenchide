# README-Claude-Sandbox.md

Standing pybenchide up in a Claude sandbox from cold, so changes get built and tested there rather than reasoned about. Verified on Ubuntu 24.04 with CMake 3.28, Qt 6.4.2, Python 3.13 and debugpy 1.8.22.

## 1. Toolchain

```bash
apt-get update
DEBIAN_FRONTEND=noninteractive apt-get install -y cmake qt6-base-dev
python3 -m pip install --break-system-packages debugpy jedi-language-server ruff
python3 -m pip install --break-system-packages "paramiko==4.0.0" "cryptography>=42,<52" "PyYAML>=6"
python3 -m pip install --break-system-packages "markdown-it-py[linkify]>=3,<5"
python3 -m pip install --break-system-packages "resvg_py>=0.6,<0.7" "pynaiad>=0.2.2,<0.3"
```

`qt6-base-dev` includes QtNetwork and the offscreen platform plugin. If `apt-get update` reports a 403 from a third-party repo (nodesource on this image), ignore it. The Ubuntu archives are the ones that matter.

## 2. Configure, build, test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
ctest --test-dir build --output-on-failure
```

Configure clones anyeditqt, anytermqt, PCRE2, nlohmann/json and utf8proc from github.com, which is on the egress allowlist. With two cores, configure takes about 20s, the build a few minutes and the test suite about five minutes.

Run the binary directly to see the case count that ctest hides on success:

```bash
./build/pybenchide_tests
```

Expected output: `499 cases, 0 failures`. Pass a substring to run a subset, for example `./build/pybenchide_tests session`. `PYBENCHIDE_TIMES=1` prints each case's time, to find a slow one.

## 3. Looking at the window

The tests can save screenshots of the window while it is paused:

```bash
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests screenshot
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests uncaught
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests project_screenshot
PYBENCHIDE_SHOT=/tmp/readme ./build/pybenchide_tests readme_screenshots
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests panel_screenshot
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests evaluate_screenshot
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests view_value_screenshot
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests language_screenshot
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests assist_screenshot
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests step_into_library
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests runconfigs_screenshot
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests toolbar_shows
PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests runs_screenshot
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests tools_setup_screenshot
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests bp_screenshots
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests np_screenshots
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests splash_draws
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1400x900x24" ./build/pybenchide_tests editor_menu_screenshot
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests findfiles_window_menu
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests settings_dialog_screenshot
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1400x900x24" ./build/pybenchide_tests fileops_screenshot
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests markdown_plugin_screenshot
PYBENCHIDE_SHOT=/tmp/shot QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests image_plugins_screenshot
```

The README's images come from three cases, run under Xvfb with the real xcb platform so fonts render as on a desktop and the shots can include tooltips, the completion list and separate dialogs (they grab the screen, not the window):

```bash
PYBENCHIDE_SHOT=/tmp/readme QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests window_readme_screenshots
PYBENCHIDE_SHOT=/tmp/readme QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests readme_feature_screenshots
ip addr add 192.0.2.11/32 dev lo
PYBENCHIDE_SHOT_DEVICE=192.0.2.11 PYBENCHIDE_SHOT=/tmp/readme QT_QPA_PLATFORM=xcb xvfb-run -a -s "-screen 0 1600x1000x24" ./build/pybenchide_tests readme_plugin_screenshots
ip addr del 192.0.2.11/32 dev lo
for f in light dark terminal completion hover hover-value references evaluate runs editor-menu runconfigs plugin-sqlbench plugin-ssh; do cp /tmp/readme-$f.png screenshots/pybenchide-$f.png; done
```

These write `/tmp/shot.png` (paused inside `add()`, with variables and watches filled in), `/tmp/shot-exception.png`, `/tmp/shot-project.png` (a project open, with the tree following the tab) and `/tmp/shot-project-dark.png` (the same in View → Appearance → Dark), and from `panel_screenshot` `/tmp/shot-panel.png` and `-panel-dark.png` (a terminal tab in front, in each appearance). The last one writes the README's `/tmp/readme-light.png` and `/tmp/readme-dark.png`: `tests/fixtures/netdemo/inventory.py` paused on the third pass through its loop. Under Xvfb with `QT_QPA_PLATFORM=xcb` the fonts render as on a desktop; copy the two files to `screenshots/pybenchide-light.png` and `-dark.png`.

## 4. Traps

- **New Project makes real venvs.** The `np_window_` cases run `python -m venv` with pip from the test interpreter, about three seconds each, offline: their requirements files hold only a comment. `MainWindow::setNewProjectDialogHandler()` answers the dialog. The finder cases build a made-up home folder of links to the test interpreter.
- **A flaky test prints what it saw.** `dumpOnFail()` in `tests/testutil.h` prints a run's output (or the panes' state) when a check fails, so a CI log shows the traceback rather than only that there was one. `PYBENCHIDE_DIAG_TRAFFIC=1` also adds the DAP traffic log to the subprocess step test's dump. To chase a Windows-only flake, a branch can have the Windows job run one test in a loop (`for /L %%i in (1,1,20) do build\pybenchide_tests.exe <name>`) and be started with workflow_dispatch; two Stop races were found that way.
- **Edit Breakpoint is modal.** Tests answer it through `MainWindow::setBreakpointDialogHandler()`, which gets the dialog with its fields filled in and returns true for OK.
- **Never `pkill -f debugpy`.** Its pattern matches the shell command that is running it, and the sandbox shell gets killed. Kill leftover debuggees by PID.
- **The tree's file tests use the real clipboard.** Under offscreen it is in-process, so nothing leaks to a desktop. `tests/test_fileops.cpp` answers conflicts through `ProjectTree::setConflictHandler()`, because a modal dialog would block a headless run.
- **Settings are redirected in tests.** `tests/main.cpp` points `XDG_CONFIG_HOME`, `XDG_DATA_HOME` and `PYBENCHIDE_STATE` (`src/appstate.h`) at a temporary directory, so test runs never touch the user's saved state or the real trash. Open saved state with `appState()`, never a `QSettings` of your own: on Windows and macOS that one is the user's. The trash cases are Linux-only for that reason: on a Mac they would fill the real Trash.
- **`MainWindow` does not reopen the last project by itself.** `main.cpp` calls `reopenLastProject()`, so a test window always starts empty. A new test that constructs `MainWindow` gets this automatically, but only from that main.
- **Mouse events go to `editor->viewport()`, not to the editor.** That is the same rule as in anyeditqt. An event sent to the scroll area itself is dropped without any error.
- **`repaint()` does not paint offscreen.** Use `grab()`.
- **`~/.pybenchide/settings.json` is redirected too.** `tests/main.cpp` sets `PYBENCHIDE_SETTINGS` to a file in the temporary directory, and `tests/test_settings.cpp` gives each of its cases a file of its own and puts the app font back afterwards.
- **Terminal tests run `/bin/sh`.** `tests/test_panel.cpp` sets `SHELL` so a developer's zsh or fish config never decides a result.
- **`deleteLater()` needs an event loop, and the tests have none.** A test that waits for a closed tab to be deleted calls `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` first.
- **jedi-language-server has no `__main__`.** `python -m jedi_language_server` fails; the app (and any probe) runs `python -c "import sys; from jedi_language_server.cli import cli; sys.exit(cli())"`. The language tests need it installed for the test interpreter, and `a_python_without_jedi_language_server_is_reported` makes a bare venv to check the failure path.
- **Tools-interpreter cases make bare venvs.** `tests/test_tools.cpp` builds `--without-pip` venvs, so nothing from the test interpreter leaks into them. `PYBENCHIDE_TARGET_PYTHON=/usr/bin/python3.11 ./build/pybenchide_tests tools` runs the project side on another version (this image has 3.11, 3.12 and 3.13).
- **Probing debugpy by hand:** a small Python script speaking DAP over a socket is the quickest way to find out what debugpy actually does. That is how both handshake quirks in `src/debugsession.h` were found. Pass a non-empty `arguments` object to `attach`.
- **The plugin module's Python tests** run inside the suite (`plugin_module_python_tests`). By themselves, in three seconds: `python3 -m unittest discover -s tests/python`. A new file in `resources/python/pybenchide_plugin` has to be added to `resources/resources.qrc`, or the app ships without it; a test compares the two.
- **The SSH plugin's tests** (`tests/python/test_ssh_plugin.py`) run against servers made with paramiko itself, and are skipped without paramiko and PyYAML. For a real server: `apt-get install openssh-server`, then `/usr/sbin/sshd -f /dev/null -p 2222 -h KEY` with a key from `ssh-keygen`.

- **`plugins/sftp` has copies of five of `plugins/ssh`'s files.** Edit the ones in `plugins/ssh`, copy them over, and raise both versions; `tests/python/test_sftp_plugin.py` has the command, and fails when they differ. Its picture needs a server: `PYBENCHIDE_SHOT_SFTP="user@127.0.0.1:2222 KEY HERE THERE" PYBENCHIDE_SHOT=/tmp/shot ./build/pybenchide_tests sftp_plugin_screenshot`.

## 5. What the sandbox cannot tell you

- Real mouse and keyboard routing. The tests send synthetic events.
- macOS and Windows: paths, interpreters, and how QProcess behaves there.
- Fonts other than the one monospace family installed here.
