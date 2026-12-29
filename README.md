# pybenchide

![PyBenchIDE, Python Development Workbench](resources/splash.png)

A Python debugger and small IDE in a native C++/Qt window. No JVM, no browser engine: the app takes about [50 MB](docs/BENCHMARKS.md) with a project open, 130 with its language server and linter. On a Raspberry Pi 3 with 1 GB of memory it debugs a 121-file project in under 175 MB ([Raspberry Pi](docs/RASPBERRY-PI.md)).

![pybenchide in dark mode, paused at a breakpoint inside summarise(), with a project open](screenshots/pybenchide-dark.png)

## What it does

- **Debug:** breakpoints with conditions, hit counts and log messages, stepping (into libraries if you want), variables, watches, Evaluate Expression, and exception breakpoints. Child processes are debugged too.
- **Run and Debug side by side:** any number of scripts at once, each in its own tab with clickable tracebacks. Run has no debugger in it, so it costs no more than a shell.
- **Run configurations:** scripts or modules (`python -m`), with arguments, working directory, interpreter, environment variables and a `.env` file.
- **Code intelligence:** completion, signature help, hover, Go to Definition, Find References, Structure, and squiggles under syntax errors, undefined names and unused imports, from your project's own venv.
- **Projects:** New Project with a venv, a project tree with full file management, Go to File, Find in Files, and an interpreter picker.
- **Several windows:** one for each project, each its own process.
- **Packages:** what is installed in the project's venv, with install, upgrade and uninstall, through pip or uv.
- **Terminals:** local shells in the bottom panel with the venv activated, and Run in Terminal for `input()`, `getpass` and curses.
- **Light and dark,** following the desktop or set by hand.

![poller running under Run while inventory is paused under Debug](screenshots/pybenchide-runs.png)

The [guide](docs/GUIDE.md) has a tour with screenshots and covers every feature.

## Install

Download the package for your machine from the [releases page](https://github.com/scottpeterman/pybenchide/releases):

| Platform | Package | To start it |
|---|---|---|
| Linux x86_64 | `linux-x86_64.tar.gz` | Unpack, then `bin/pybenchide`, or `./install.sh` for a menu entry |
| Raspberry Pi 3, 4 or 5, 64-bit OS | `linux-aarch64.tar.gz` | The same, after one `apt install` line: see [Raspberry Pi](docs/RASPBERRY-PI.md) |
| Raspberry Pi 3, 4 or 5, 32-bit OS | `linux-armv7l.tar.gz` | The same. Built by hand on a Pi 3, so not every release has one |
| macOS 13 or later, Apple silicon | `macos-arm64.zip` | Unzip and open PyBenchIDE. It is not notarized, so macOS may ask you to allow it in System Settings → Privacy & Security |
| Windows x64 | `windows-x64.zip` | Unzip and run `pybenchide.exe` |

Or [build it from source](docs/BUILDING.md).

## First run

1. **Set up the Python tools.** Python isn't in the package, so you need Python 3.10 or later on the machine. On first start pybenchide lists the ones it finds and installs debugpy, jedi-language-server and ruff into a venv of its own, `~/.pybenchide/tools`. Your projects need none of them. On Debian, Ubuntu and Raspberry Pi OS, run `sudo apt install python3-venv` first.
2. **Open a folder** with File → Open Folder, or start one with File → New Project. A `venv/` or `.venv/` in it is found by itself.
3. **Click left of a line number** to set a breakpoint, then press Debug.

| | Linux, Windows | macOS |
|---|---|---|
| Run | Ctrl+F5 | Ctrl+R |
| Debug | Shift+F9 | Ctrl+D |
| Resume, or debug if nothing is paused | F5 | F5 |
| Step Over / Into / Out | F10 / F11 / Shift+F11 | F8 / F7 / Shift+F8 |
| Run to Cursor | Alt+F9 | Option+F9 |
| Stop | Shift+F5 | Shift+F5 |
| Rerun | Ctrl+Shift+F5 | Cmd+Shift+F5 |
| Toggle breakpoint | F9 | F9 |

## Status

Early, and in daily use on real network automation scripts. CI builds, tests and packages every release on Linux (x86_64 and 64-bit Raspberry Pi) and Windows, and the macOS and 32-bit Raspberry Pi packages are built by hand; Windows sees the least daily use. [Known gaps](docs/GUIDE.md#known-gaps) and the [roadmap](ROADMAP.md) say what is missing and what comes next.

## Documentation

- [Guide](docs/GUIDE.md): every feature, interpreters, settings and project files
- [Raspberry Pi](docs/RASPBERRY-PI.md): installing, building and what it has run on
- [Building](docs/BUILDING.md): building, packaging and tests
- [Benchmarks](docs/BENCHMARKS.md): the memory that the app and each plugin use
- [Internals](docs/INTERNALS.md): how the code is put together
- [Plugins](docs/PLUGINS.md): SQL Bench, SSH, SFTP, Markdown, Images and Mermaid, how to add them, and how to write one
- [Changelog](CHANGELOG.md): what changed in each release
- [Examples](examples/README.md): scripts for trying the debugger

## Built on

[debugpy](https://github.com/microsoft/debugpy), the debugger VS Code uses, over the [Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/), and [jedi-language-server](https://github.com/pappasam/jedi-language-server) and [ruff](https://github.com/astral-sh/ruff) over the Language Server Protocol. The editor is [anyeditqt](https://github.com/scottpeterman/anyeditqt) and the terminals are [anytermqt](https://github.com/scottpeterman/anytermqt). PyCharm's debugger is the reference for how it should feel.

pybenchide was called anydebugqt before 0.5.0.

## License

GPLv3. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
