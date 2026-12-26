# Benchmarks

[README](../README.md) · [Building](BUILDING.md) · [Plugins](PLUGINS.md) · [Raspberry Pi](RASPBERRY-PI.md)

How much memory pybenchide and its plugins use, and how to measure it again. All in MB.

**In short:** the app takes about 50 MB with a real project open, and 130 MB with the language server and ruff beside it. A plugin costs nothing until its tab is open, and then 13 to 36 MB.

Measured on 2026-12-26 after 0.9.7, with [netlapse](https://github.com/scottpeterman/netlapse) (121 Python files) as the project, on x86_64 Linux with Qt 6.4.2 and Python 3.13. Three runs of each, and the median is shown; the app's own runs were within 0.5 MB of each other.

## The app

| | pybenchide | jedi-language-server | ruff | debugpy and script | All |
|---|---:|---:|---:|---:|---:|
| No project | 46 | | | | 46 |
| Project open | 48 | 49 | 20 | | 117 |
| One file open | 50 | 54 | 24 | | 128 |
| Its ten largest files open | 52 | 69 | 26 | | 147 |
| Paused at a breakpoint | 50 | 51 | 24 | 60 | 185 |

- The script being debugged is two lines long, so nearly all of the 60 is debugpy.
- Five terminal tabs add 6 MB, nearly all of it their shells.
- After Stop, the app is the size it was.
- The splash is not in these. While it shows, it adds about 11 MB.

## Plugins

What a plugin adds: its own process, and what the app needs to draw its tab.

| | One tab, idle | One tab, in use | Five tabs |
|---|---:|---:|---:|
| SQL Bench | 14 | 16, with a table of 20,000 rows | 59 |
| Markdown | 19 | 27, with netlapse's README | 88 |
| SSH | 36 | not measured by the tool | 141 |
| SFTP | 36 | not measured by the tool | 141 |

- In the five tabs of SQL Bench and Markdown, one is in use and the others are idle.
- An SSH plugin that was connected to a test server took 1.5 MB more than an idle one.
- Most of an idle SSH or SFTP tab is paramiko and cryptography being loaded.
- A result that has been read stays in the plugin's memory, so a large one costs more: see [Tables](PLUGINS.md#tables).
- **Closing gives it back.** The process ends with its tab. Opening and closing each plugin 20 times left the app within 0.5 MB of its size after the first time.

## Beside other editors

Each program and all it started, with a Python file open. These are resident memory, the way the published figures were counted, so pybenchide's is higher here than in the tables above.

| | MB | Measured by |
|---|---:|---|
| Thonny 5.0.1 | 84 | us, on Linux |
| Thonny 5.0.0 | 83 | AIDev, on Windows 10 |
| **pybenchide** | **139** | us, on Linux |
| VS Code 1.143 with the Python extension | 1,491 | AIDev, on Windows 10 |
| PyCharm 2026.2.3 | 1,858 | AIDev, on Windows 10 |

- **pybenchide's 139** is the app at 59, jedi-language-server at 60 and ruff at 20, with netlapse open. Thonny is smaller. It had the same file open, but it has no projects and doesn't run a language server or a linter beside it.
- **AIDev's figures** are from [a comparison published in October 2026](https://aidev.edu.vn/blog/phan-mem-lap-trinh-python) (in Vietnamese): the working set of all processes 120 seconds after the start, the median of three runs, with a project of three files, in a Windows virtual machine with 16 GB. VS Code had Pylance, and a Copilot process of about 50 MB.
- **This is not one test.** The systems and the projects differ, and pybenchide hasn't been measured on Windows. Thonny is the only one in both, and there the two agree. Read it as the size of the difference, not as exact ratios.
- **Left out:** older figures that are often quoted, from 40 to 895 MB, because they don't say how they were measured. Spyder didn't start on the machine that these were made on.

## What changed it

| | Before | After |
|---|---:|---:|
| No project | 135 | 46 |
| One file open | 137 | 50 |

Up to 0.9.7 the grammars of all 203 languages were parsed at the start and kept. Now a language is read when a file first needs it ([anyeditqt#11](https://github.com/scottpeterman/anyeditqt/pull/11)), which also takes 0.1 s off the start.

## Measuring it again

On Linux, in a checkout, with a display (or under `xvfb-run`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DPYBENCHIDE_BUILD_BENCH=ON
cmake --build build --parallel
python3 scripts/membench/membench.py build /path/to/a/project
```

It takes about 25 minutes. `--only files debug` measures those alone, and `--runs 1` is quicker. The project is copied first, and pybenchide starts with settings of its own, so yours are not touched. The first time, it installs the tools' and the plugins' packages under `build/membench`.

It opens pybenchide's real window through `scripts/membench/membench.cpp`, takes it from one state to the next, waits for each to settle, and adds up the process and all it started.

- **What is counted is PSS:** a process's own memory, and its share of what several use. The lines can be added up. What `top` calls RES counts shared libraries in full for every process, so it says more.
- **Close other Qt programs, and don't build or test meanwhile.** Sharing Qt's libraries with another process makes pybenchide look up to 15 MB smaller than it is.
- **Only compare like with like.** Another project, Qt version or platform gives other numbers, and macOS and Windows count memory differently. These are for seeing what a change did.
