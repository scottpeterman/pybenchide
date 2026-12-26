#!/usr/bin/env python3
"""How much memory pybenchide and its plugins use. Linux only: it reads
/proc/PID/smaps_rollup. See docs/BENCHMARKS.md.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DPYBENCHIDE_BUILD_BENCH=ON
    cmake --build build --parallel
    python3 scripts/membench/membench.py build ~/github/netlapse

PSS is what is counted: a process's own memory, and its share of what several
use, so that the lines can be added up. Needs a display, or xvfb-run.
"""
import argparse
import json
import os
import pathlib
import shutil
import sqlite3
import statistics
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
PLUGINS = ["sqlbench", "markdown", "ssh", "sftp"]
KINDS = [("jedi_language_server", "jedi-language-server"), ("jedi-language-server", "jedi-language-server"),
         ("pybenchide_plugin", "plugin"), ("debugpy", "debugpy and script"),
         ("membench_script", "debugpy and script"), ("ruff", "ruff")]


def venv(path, packages):
    """Made once and kept, as pybenchide's own are."""
    if not (path / "bin" / "python").exists():
        subprocess.run([sys.executable, "-m", "venv", str(path)], check=True)
        subprocess.run([str(path / "bin" / "python"), "-m", "pip", "-q", "install", *packages], check=True)
    return path / "bin" / "python"


def tree(pid):
    """The process and everything under it."""
    out = [pid]
    for task in pathlib.Path(f"/proc/{pid}/task").glob("*/children"):
        for child in task.read_text().split():
            out += tree(int(child))
    return out


def measure(app):
    """{kind: MB} of the app and all it started."""
    out = {}
    for pid in tree(app):
        try:
            line = pathlib.Path(f"/proc/{pid}/cmdline").read_text().replace("\0", " ")
            rollup = pathlib.Path(f"/proc/{pid}/smaps_rollup").read_text()
        except OSError:
            continue  # it has just ended
        kind = "pybenchide" if pid == app else next((k for part, k in KINDS if part in line), "shell")
        pss = next(int(r.split()[1]) for r in rollup.splitlines() if r.startswith("Pss:"))
        out[kind] = out.get(kind, 0) + pss * 1024 / 1e6
    return out


def run(args, scenario, cache, tools):
    """[(state, {kind: MB})] of one start of the app, with settings of its own."""
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        project = tmp / args.project.name
        shutil.copytree(args.project, project, symlinks=True, ignore=shutil.ignore_patterns(
            ".git", ".venv", "venv", ".pybenchide", "node_modules"))
        with sqlite3.connect(project / "membench.db") as db:
            db.execute("create table membench (id integer primary key, name text, note text)")
            db.executemany("insert into membench (name, note) values (?, ?)",
                           ((f"device{i}", "x" * 200) for i in range(20000)))
        if not (project / "README.md").exists():
            shutil.copy(ROOT / "README.md", project)
        # The longest ones: real work, and the same every time.
        files = sorted(project.rglob("*.py"), key=lambda p: (-p.stat().st_size, str(p)))[:10]
        if not files:
            sys.exit(f"no Python files in {args.project}")
        settings = tmp / ".pybenchide" / "settings.json"
        settings.parent.mkdir()
        settings.write_text(json.dumps({"tools": {"python": str(tools)}}))
        env = {k: v for k, v in os.environ.items() if not k.startswith("PYTHON")}
        env.update(HOME=str(tmp), XDG_CONFIG_HOME=str(tmp / "config"), XDG_DATA_HOME=str(tmp / "data"),
                   XDG_CACHE_HOME=str(tmp / "cache"), PYBENCHIDE_SETTINGS=str(settings))
        out = []
        app = subprocess.Popen([str(args.build / "pybenchide_membench"), scenario, str(project),
                                str(cache / "plugins"), *map(str, files)],
                               env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        for line in app.stdout:
            if line.startswith("READY "):
                out.append((line[6:].strip(), measure(app.pid)))
                app.stdin.write("\n")
                app.stdin.flush()
        if app.wait() != 0:
            sys.exit(f"{scenario}: the app ended with {app.returncode}")
        return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("build", type=pathlib.Path, help="the build folder")
    ap.add_argument("project", type=pathlib.Path, help="a Python project to open; it is copied first")
    ap.add_argument("--runs", type=int, default=3, help="of each scenario; the median is shown")
    ap.add_argument("--only", nargs="+", default=["files", "terminals", "debug", *PLUGINS])
    args = ap.parse_args()
    args.build, args.project = args.build.resolve(), args.project.resolve()

    cache = args.build / "membench"
    (cache / "plugins").mkdir(parents=True, exist_ok=True)
    tools = venv(cache / "tools", ["debugpy", "jedi-language-server", "ruff"])
    for name in PLUGINS:
        shutil.copytree(ROOT / "plugins" / name, cache / "plugins" / name, dirs_exist_ok=True)
        needs = json.loads((ROOT / "plugins" / name / "plugin.json").read_text()).get("requires")
        if needs:
            venv(cache / "plugins" / name / ".venv", needs)

    print(f"{'scenario':<11}{'state':<28}{'process':<22}{'MB':>7}{'spread':>8}")
    for scenario in args.only:
        runs = [run(args, scenario, cache, tools) for _ in range(args.runs)]
        for states in zip(*runs):
            for kind in sorted({k for _, m in states for k in m}, key=lambda k: (k != "pybenchide", k)):
                mb = [m.get(kind, 0) for _, m in states]
                print(f"{scenario:<11}{states[0][0]:<28}{kind:<22}{statistics.median(mb):>7.1f}"
                      f"{max(mb) - min(mb):>8.1f}")
        sys.stdout.flush()


if __name__ == "__main__":
    main()
