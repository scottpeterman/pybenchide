# pybenchide on a Raspberry Pi

[README](../README.md) · [Guide](GUIDE.md) · [Building](BUILDING.md)

pybenchide suits a Pi: it is native Qt and Python, with no JVM and no browser engine.

## Install

**64-bit Raspberry Pi OS:** from 0.7.0, each [release](https://github.com/scottpeterman/pybenchide/releases) has a `linux-aarch64` package for a Pi 3, 4 or 5, built and tested by CI on Debian 12 and started on clean Debian 12 and 13. Unpack it, install the system libraries it uses (most are already there on the desktop image), then run `bin/pybenchide`, or `./install.sh` for a menu entry. The 32-bit `linux-armv7l` package is built by hand on a Pi.

```bash
sudo apt install libproxy1v5 libgomp1 libxcb-cursor0 libxcb-icccm4 libxcb-keysyms1 libxcb-shape0 libxcb-xkb1 libxkbcommon-x11-0 libsm6 libice6
```

## What it has run on

**Tested on a Raspberry Pi 3 Model B (1 GB)**, under 32-bit Raspberry Pi OS (Debian 13 Trixie, an ARMv6 userland) with Qt 6.8.2 and GCC 14, on its Wayland desktop. Built from source in about 37 minutes, then New Project made a venv in the Setup tab, a breakpoint stopped, and Evaluate Expression answered. Retested at 0.15.0: Set Up Python Tools installed debugpy, jedi-language-server and ruff, the Images plugin installed, and Stop ended a run whose child process was paused at a breakpoint.

![pybenchide 0.15.0 on a Raspberry Pi 3's 7-inch touchscreen at 800x480, debugging netlapse paused at a breakpoint in __main__.py, with Variables, Call Stack and the program's output](../screenshots/pybenchide-pi3.png)

On the Pi's 7-inch touchscreen, at its native 800x480: netlapse paused at a breakpoint, every pane still in reach.

![Set Up Python Tools on the Pi, finished: debugpy, jedi-language-server and ruff installed into ~/.pybenchide/tools](../screenshots/pybenchide-pi3-setup-tools.png)

![Manage Plugins on the Pi, with the Images plugin installed](../screenshots/pybenchide-pi3-plugin.png)

- **Memory:** measured at 0.15.0 as PSS, the measure [Benchmarks](BENCHMARKS.md) uses. With a project open, pybenchide and its helpers used 79 MB: the app 35, jedi-language-server 32, ruff 13. Debugging a script that starts a child process, both under the debugger, brought it to 131 MB: debugpy, the script and its child added 56. With [netlapse](https://github.com/scottpeterman/netlapse) (121 Python files) as the project and its web server paused at a breakpoint, the total was 174 MB: the app 44, jedi-language-server 30, ruff 14, and netlapse with debugpy 86. About 470 MB of the 1 GB was still available in each, with the desktop running. At 0.6.0 a paused session had measured about 225 MB, counted as RSS, which counts shared libraries in full for every process. (On a Mac the same session measured about 480 MB; PyCharm's was 3.4 GB idle.)
- **Earlier:** built and run in a `debian:bookworm` arm64 container (Raspberry Pi OS's base) on an Apple Silicon Mac, with Qt 6.4.2 and the test suite passing. `./scripts/test-bookworm-arm64.sh` repeats that with Docker, and `--package` makes the package too.

**Not yet tested:** a Pi 4 or 5 and 64-bit Raspberry Pi OS on real hardware, X11 sessions, and anything using GPIO.

## Building on a Pi

```bash
sudo apt install build-essential cmake git qt6-base-dev qt6-wayland libxcb-cursor0 libgl-dev python3-venv
python3 -m venv ~/.venvs/pybenchide
~/.venvs/pybenchide/bin/pip install debugpy jedi-language-server ruff
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j1 --target pybenchide
./build/pybenchide
```

Then set the tools interpreter to `~/.venvs/pybenchide/bin/python` in File → Settings (or `"tools": { "python": "~/.venvs/pybenchide/bin/python" }` in `~/.pybenchide/settings.json`). Projects need nothing installed: a project's own venv is found by itself, and New Project makes one.

- **Memory for the build:** a 1 GB board builds with `-j1` and needs more swap than Raspberry Pi OS's zram gives it. A temporary swap file on disk is enough: `sudo fallocate -l 768M /swapfile`, `sudo chmod 600 /swapfile`, `sudo mkswap /swapfile`, `sudo swapon /swapfile`; afterwards `sudo swapoff /swapfile` and `sudo rm /swapfile`. Boards with more memory can use `-j2`.
- **Disk:** the build needs about 2 GB free with that swap file, a few hundred MB for packages and about 350 MB for the source and build. On a small card, configure with `-DFETCHCONTENT_UPDATES_DISCONNECTED=ON` and then `rm -rf build/_deps/nlohmann_json-src/.git`: 175 MB of nlohmann/json's history the build never reads. Keep the rest of `build/_deps`: the editor reads its grammars from anyeditqt's folder there. When a later pull moves a pin, CMake cannot update a dependency with updates disconnected: delete that dependency's `-src`, `-build` and `-subbuild` folders under `build/_deps` (and nlohmann/json's, whose history is gone) before building again.
- **`--target pybenchide`** builds the app without the test binary. Drop it to build the tests as well.
- **No PCRE2 JIT on 32-bit Raspberry Pi OS:** its userland is ARMv6, where PCRE2's JIT crashed compiling the highlighter's patterns, so anyeditqt builds PCRE2 without it there and highlighting runs in PCRE2's interpreter. ARMv7 and 64-bit keep the JIT.
- **`libxcb-cursor0`:** without it Qt cannot start under X11 (or over SSH X forwarding) and aborts. On the Wayland desktop `qt6-wayland` is what is used. To start the app from an SSH session onto the Pi's own screen: `WAYLAND_DISPLAY=wayland-0 ./build/pybenchide`.
- **A venv is required for the tools:** Raspberry Pi OS's pip refuses system-wide installs (PEP 668).
