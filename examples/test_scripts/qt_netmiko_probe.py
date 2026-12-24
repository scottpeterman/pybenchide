#!/usr/bin/env python3
"""
qt_netmiko_probe.py - PySide6 + netmiko collector built to exercise a debugger
against Qt-threaded code.

Three concurrency models, selectable at runtime, all funnel into run_job():
  1. moveToThread   - QObject worker moved onto a plain QThread
  2. QThread.run    - QThread subclass overriding run()
  3. QThreadPool    - QRunnable on the global-style pool

Debugger test points:
  - Breakpoint in run_job(): hit from every model, different thread types.
  - Heartbeat in the status bar ticks from the main-thread event loop. Pause a
    worker; if the heartbeat stops, the debugger suspended all threads.
  - Thread column shows the QThread objectName and the Python threading name
    (Qt-native threads appear as Dummy-N to the threading module).
  - --dtt calls debugpy.debug_this_thread() at the top of each worker so you can
    compare the debugger's own Qt/thread handling against forced registration.
  - Dry run exercises all threading without any SSH.

Usage:
  python qt_netmiko_probe.py
  python qt_netmiko_probe.py --inventory hosts.txt
  python qt_netmiko_probe.py --dtt

Inventory format (one per line): host[,device_type[,port]]   # comments ok
"""

from __future__ import annotations

import argparse
import random
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path

from PySide6.QtCore import (
    QObject,
    QRunnable,
    QThread,
    QThreadPool,
    QTimer,
    Qt,
    Signal,
    Slot,
)
from PySide6.QtGui import QAction, QFontDatabase
from PySide6.QtWidgets import (
    QAbstractItemView,
    QApplication,
    QCheckBox,
    QComboBox,
    QFileDialog,
    QFormLayout,
    QGroupBox,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QSpinBox,
    QSplitter,
    QTableWidget,
    QTableWidgetItem,
    QVBoxLayout,
    QWidget,
)

APP_NAME = "Qt Netmiko Probe"
APP_VERSION = "0.1.0"

DEVICE_TYPES = ["juniper_junos", "arista_eos", "cisco_ios", "cisco_nxos", "cisco_xe", "linux"]
MODES = ["moveToThread", "QThread.run", "QThreadPool"]

DEBUG_THIS_THREAD = False

COL_HOST, COL_STATUS, COL_THREAD, COL_ELAPSED, COL_LAST = range(5)


# --------------------------------------------------------------------------- #
# Job model + the one function every concurrency model calls
# --------------------------------------------------------------------------- #

@dataclass
class Job:
    key: str
    host: str
    device_type: str
    port: int
    username: str
    password: str
    use_keys: bool
    key_file: str
    passphrase: str
    commands: list[str]
    timeout: int
    dry_run: bool


@dataclass
class JobResult:
    key: str
    host: str
    ok: bool
    output: str
    error: str
    elapsed: float
    thread_name: str


def _maybe_debug_this_thread() -> None:
    if not DEBUG_THIS_THREAD:
        return
    try:
        import debugpy
        debugpy.debug_this_thread()
    except ImportError:
        pass


def _thread_label() -> str:
    qt_name = QThread.currentThread().objectName() or "<unnamed QThread>"
    return f"{qt_name} / {threading.current_thread().name}"


def run_job(job: Job, progress, should_stop) -> JobResult:
    """Blocking collection for one device. Runs on a worker thread."""
    t0 = time.monotonic()
    tname = _thread_label()
    chunks: list[str] = []
    try:
        if should_stop():
            raise InterruptedError("cancelled before start")
        if job.dry_run:
            progress("dry run: pretending to connect")
            time.sleep(0.3 + random.random() * 0.5)
            for i, cmd in enumerate(job.commands):
                if should_stop():
                    raise InterruptedError("cancelled")
                progress(f"[dry] {cmd}")
                time.sleep(0.4 + random.random())
                fake = f"<dry-run output {i} for {job.host} ({job.device_type}) on {tname}>"
                chunks.append(f"### {cmd}\n{fake}\n\n")
        else:
            from netmiko import ConnectHandler

            params = {
                "device_type": job.device_type,
                "host": job.host,
                "port": job.port,
                "username": job.username,
                "use_keys": job.use_keys,
                "allow_agent": False,
                "conn_timeout": job.timeout,
                "auth_timeout": job.timeout,
                "banner_timeout": job.timeout,
                "fast_cli": False,
            }
            if job.password:
                params["password"] = job.password
            if job.use_keys and job.key_file:
                params["key_file"] = str(Path(job.key_file).expanduser())
            if job.passphrase:
                params["passphrase"] = job.passphrase

            progress("connecting")
            with ConnectHandler(**params) as conn:
                prompt = conn.find_prompt()
                progress(f"connected {prompt}")
                for cmd in job.commands:
                    if should_stop():
                        raise InterruptedError("cancelled")
                    progress(cmd)
                    out = conn.send_command(cmd, read_timeout=job.timeout * 4)
                    chunks.append(f"### {cmd}\n{out}\n\n")

        return JobResult(job.key, job.host, True, "".join(chunks), "", time.monotonic() - t0, tname)
    except Exception as exc:  # surface everything to the UI, including netmiko auth/timeouts
        return JobResult(
            job.key, job.host, False, "".join(chunks),
            f"{type(exc).__name__}: {exc}", time.monotonic() - t0, tname,
        )


# --------------------------------------------------------------------------- #
# Model 1: QObject worker + moveToThread
# --------------------------------------------------------------------------- #

class JobWorker(QObject):
    progress = Signal(str, str)
    done = Signal(object)

    def __init__(self, job: Job):
        super().__init__()
        self.job = job

    @Slot()
    def run(self) -> None:
        _maybe_debug_this_thread()
        th = QThread.currentThread()
        result = run_job(
            self.job,
            lambda msg: self.progress.emit(self.job.key, msg),
            th.isInterruptionRequested,
        )
        self.done.emit(result)


# --------------------------------------------------------------------------- #
# Model 2: QThread subclass overriding run()
# --------------------------------------------------------------------------- #

class JobThread(QThread):
    progress = Signal(str, str)
    done = Signal(object)

    def __init__(self, job: Job, parent: QObject | None = None):
        super().__init__(parent)
        self.job = job

    def run(self) -> None:
        _maybe_debug_this_thread()
        result = run_job(
            self.job,
            lambda msg: self.progress.emit(self.job.key, msg),
            self.isInterruptionRequested,
        )
        self.done.emit(result)


# --------------------------------------------------------------------------- #
# Model 3: QRunnable on QThreadPool
# --------------------------------------------------------------------------- #

class RunnableSignals(QObject):
    progress = Signal(str, str)
    done = Signal(object)


class JobRunnable(QRunnable):
    def __init__(self, job: Job, signals: RunnableSignals, cancel: threading.Event):
        super().__init__()
        self.job = job
        self.signals = signals
        self.cancel = cancel
        self.setAutoDelete(True)

    def run(self) -> None:
        _maybe_debug_this_thread()
        result = run_job(
            self.job,
            lambda msg: self.signals.progress.emit(self.job.key, msg),
            self.cancel.is_set,
        )
        self.signals.done.emit(result)


# --------------------------------------------------------------------------- #
# Main window
# --------------------------------------------------------------------------- #

class MainWindow(QMainWindow):
    def __init__(self, inventory_text: str = ""):
        super().__init__()
        self.setWindowTitle(APP_NAME)
        self.resize(1280, 800)

        self._pending: deque[Job] = deque()
        self._active_threads: dict[str, tuple[QThread, QObject | None]] = {}
        self._pool = QThreadPool(self)
        self._pool_signals: dict[str, RunnableSignals] = {}
        self._pool_cancel = threading.Event()
        self._outputs: dict[str, str] = {}
        self._logs: dict[str, list[str]] = {}
        self._rows: dict[str, int] = {}
        self._remaining = 0
        self._mode = MODES[0]
        self._run_started = 0.0
        self._beat = 0

        self._build_menu()
        self._build_ui(inventory_text)

        self._heartbeat = QTimer(self)
        self._heartbeat.timeout.connect(self._on_heartbeat)
        self._heartbeat.start(250)

    # ----- UI construction ------------------------------------------------- #

    def _build_menu(self) -> None:
        file_menu = self.menuBar().addMenu("&File")
        load_act = QAction("Load Inventory...", self)
        load_act.triggered.connect(self._load_inventory)
        file_menu.addAction(load_act)
        file_menu.addSeparator()
        quit_act = QAction("Quit", self)
        quit_act.setShortcut("Ctrl+Q")
        quit_act.triggered.connect(self.close)
        file_menu.addAction(quit_act)

        help_menu = self.menuBar().addMenu("&Help")
        about_act = QAction(f"About {APP_NAME}", self)
        about_act.triggered.connect(self._about)
        help_menu.addAction(about_act)
        about_qt_act = QAction("About Qt", self)
        about_qt_act.triggered.connect(QApplication.aboutQt)
        help_menu.addAction(about_qt_act)

    def _build_ui(self, inventory_text: str) -> None:
        mono = QFontDatabase.systemFont(QFontDatabase.FixedFont)

        # Left: inputs
        self.inventory = QPlainTextEdit()
        self.inventory.setFont(mono)
        self.inventory.setPlaceholderText("host[,device_type[,port]]\n10.0.0.1,juniper_junos\ndenver1,arista_eos,22")
        self.inventory.setPlainText(inventory_text)

        self.username = QLineEdit()
        self.password = QLineEdit()
        self.password.setEchoMode(QLineEdit.Password)
        self.password.setPlaceholderText("optional (password-only devices)")
        self.use_keys = QCheckBox("Use SSH keys")
        self.use_keys.setChecked(True)
        self.key_file = QLineEdit()
        self.key_file.setPlaceholderText("blank = default ~/.ssh keys")
        key_browse = QPushButton("...")
        key_browse.setFixedWidth(32)
        key_browse.clicked.connect(self._browse_key)
        key_row = QHBoxLayout()
        key_row.addWidget(self.key_file)
        key_row.addWidget(key_browse)
        self.passphrase = QLineEdit()
        self.passphrase.setEchoMode(QLineEdit.Password)
        self.passphrase.setPlaceholderText("key passphrase, if any")

        self.default_type = QComboBox()
        self.default_type.addItems(DEVICE_TYPES)

        self.commands = QPlainTextEdit()
        self.commands.setFont(mono)
        self.commands.setPlainText("show version")

        self.mode = QComboBox()
        self.mode.addItems(MODES)
        self.max_workers = QSpinBox()
        self.max_workers.setRange(1, 64)
        self.max_workers.setValue(4)
        self.timeout = QSpinBox()
        self.timeout.setRange(5, 600)
        self.timeout.setValue(20)
        self.timeout.setSuffix(" s")
        self.dry_run = QCheckBox("Dry run (no SSH)")

        self.run_btn = QPushButton("Run")
        self.run_btn.clicked.connect(self._start_run)
        self.cancel_btn = QPushButton("Cancel")
        self.cancel_btn.setEnabled(False)
        self.cancel_btn.clicked.connect(self._cancel_run)

        auth_box = QGroupBox("Auth")
        auth_form = QFormLayout(auth_box)
        auth_form.addRow("Username", self.username)
        auth_form.addRow("Password", self.password)
        auth_form.addRow("", self.use_keys)
        auth_form.addRow("Key file", key_row)
        auth_form.addRow("Passphrase", self.passphrase)

        run_box = QGroupBox("Run")
        run_form = QFormLayout(run_box)
        run_form.addRow("Default type", self.default_type)
        run_form.addRow("Thread model", self.mode)
        run_form.addRow("Max workers", self.max_workers)
        run_form.addRow("Timeout", self.timeout)
        run_form.addRow("", self.dry_run)

        btn_row = QHBoxLayout()
        btn_row.addWidget(self.run_btn)
        btn_row.addWidget(self.cancel_btn)

        left = QWidget()
        lv = QVBoxLayout(left)
        lv.addWidget(QLabel("Inventory"))
        lv.addWidget(self.inventory, 2)
        lv.addWidget(QLabel("Commands"))
        lv.addWidget(self.commands, 1)
        lv.addWidget(auth_box)
        lv.addWidget(run_box)
        lv.addLayout(btn_row)

        # Right: results
        self.table = QTableWidget(0, 5)
        self.table.setHorizontalHeaderLabels(["Host", "Status", "Thread", "Elapsed", "Last message"])
        self.table.setSelectionBehavior(QAbstractItemView.SelectRows)
        self.table.setSelectionMode(QAbstractItemView.SingleSelection)
        self.table.setEditTriggers(QAbstractItemView.NoEditTriggers)
        self.table.verticalHeader().setVisible(False)
        hdr = self.table.horizontalHeader()
        hdr.setSectionResizeMode(COL_HOST, QHeaderView.ResizeToContents)
        hdr.setSectionResizeMode(COL_STATUS, QHeaderView.ResizeToContents)
        hdr.setSectionResizeMode(COL_THREAD, QHeaderView.ResizeToContents)
        hdr.setSectionResizeMode(COL_ELAPSED, QHeaderView.ResizeToContents)
        hdr.setSectionResizeMode(COL_LAST, QHeaderView.Stretch)
        self.table.itemSelectionChanged.connect(self._show_selected)

        self.output = QPlainTextEdit()
        self.output.setReadOnly(True)
        self.output.setFont(mono)
        self.output.setLineWrapMode(QPlainTextEdit.NoWrap)

        right = QSplitter(Qt.Vertical)
        right.addWidget(self.table)
        right.addWidget(self.output)
        right.setSizes([320, 480])

        main = QSplitter(Qt.Horizontal)
        main.addWidget(left)
        main.addWidget(right)
        main.setSizes([400, 880])
        self.setCentralWidget(main)

        self.heartbeat_label = QLabel()
        self.active_label = QLabel()
        self.statusBar().addWidget(self.active_label, 1)
        self.statusBar().addPermanentWidget(self.heartbeat_label)
        self._update_active_label()

    # ----- menu actions ---------------------------------------------------- #

    def _about(self) -> None:
        QMessageBox.about(
            self, f"About {APP_NAME}",
            f"<b>{APP_NAME}</b> {APP_VERSION}<br>"
            "netmiko collector on three Qt threading models, "
            "built for debugger testing.<br><br>"
            f"debug_this_thread: {'on' if DEBUG_THIS_THREAD else 'off'}",
        )

    def _load_inventory(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "Load Inventory", str(Path.home()), "Text (*.txt *.csv);;All (*)")
        if path:
            self.inventory.setPlainText(Path(path).read_text())

    def _browse_key(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "SSH Key", str(Path.home() / ".ssh"))
        if path:
            self.key_file.setText(path)

    # ----- run control ----------------------------------------------------- #

    def _parse_jobs(self) -> list[Job]:
        commands = [c.strip() for c in self.commands.toPlainText().splitlines() if c.strip()]
        jobs: list[Job] = []
        for idx, raw in enumerate(self.inventory.toPlainText().splitlines()):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            parts = [p.strip() for p in line.split(",")]
            host = parts[0]
            dtype = parts[1] if len(parts) > 1 and parts[1] else self.default_type.currentText()
            port = int(parts[2]) if len(parts) > 2 and parts[2] else 22
            jobs.append(Job(
                key=f"{idx}:{host}",
                host=host,
                device_type=dtype,
                port=port,
                username=self.username.text().strip(),
                password=self.password.text(),
                use_keys=self.use_keys.isChecked(),
                key_file=self.key_file.text().strip(),
                passphrase=self.passphrase.text(),
                commands=commands,
                timeout=self.timeout.value(),
                dry_run=self.dry_run.isChecked(),
            ))
        return jobs

    def _start_run(self) -> None:
        try:
            jobs = self._parse_jobs()
        except ValueError as exc:
            QMessageBox.warning(self, APP_NAME, f"Inventory parse error: {exc}")
            return
        if not jobs:
            QMessageBox.information(self, APP_NAME, "Inventory is empty.")
            return
        if not jobs[0].commands:
            QMessageBox.information(self, APP_NAME, "No commands.")
            return
        if not jobs[0].dry_run and not jobs[0].username:
            QMessageBox.information(self, APP_NAME, "Username required.")
            return

        self.table.setRowCount(0)
        self._rows.clear()
        self._outputs.clear()
        self._logs.clear()
        self.output.clear()
        for job in jobs:
            row = self.table.rowCount()
            self.table.insertRow(row)
            self._rows[job.key] = row
            self._outputs[job.key] = ""
            self._logs[job.key] = []
            for col, text in ((COL_HOST, job.host), (COL_STATUS, "queued"), (COL_THREAD, ""),
                              (COL_ELAPSED, ""), (COL_LAST, "")):
                self.table.setItem(row, col, QTableWidgetItem(text))

        self._mode = self.mode.currentText()
        self._remaining = len(jobs)
        self._run_started = time.monotonic()
        self._set_running(True)

        if self._mode == "QThreadPool":
            self._pool_cancel.clear()
            self._pool.setMaxThreadCount(self.max_workers.value())
            for job in jobs:
                sig = RunnableSignals()
                sig.progress.connect(self._on_progress)
                sig.done.connect(self._on_done)
                self._pool_signals[job.key] = sig
                self._set_cell(job.key, COL_STATUS, "pooled")
                self._pool.start(JobRunnable(job, sig, self._pool_cancel))
        else:
            self._pending = deque(jobs)
            self._start_next()

    def _start_next(self) -> None:
        while self._pending and len(self._active_threads) < self.max_workers.value():
            job = self._pending.popleft()
            name = f"job-{job.key}"
            if self._mode == "moveToThread":
                thread = QThread()
                thread.setObjectName(name)
                worker = JobWorker(job)
                worker.moveToThread(thread)
                thread.started.connect(worker.run)
                worker.progress.connect(self._on_progress)
                worker.done.connect(self._on_done)
                worker.done.connect(thread.quit)
                thread.finished.connect(worker.deleteLater)
                thread.finished.connect(self._on_thread_finished)
                self._active_threads[name] = (thread, worker)
            else:
                thread = JobThread(job)
                thread.setObjectName(name)
                thread.progress.connect(self._on_progress)
                thread.done.connect(self._on_done)
                thread.finished.connect(self._on_thread_finished)
                self._active_threads[name] = (thread, None)
            self._set_cell(job.key, COL_STATUS, "running")
            thread.start()
        self._update_active_label()

    def _cancel_run(self) -> None:
        # Pool: runnables still queued start, see the event and return at once,
        # so every one emits done and the count stays exact.
        self._pool_cancel.set()
        for job in self._pending:
            self._set_cell(job.key, COL_STATUS, "cancelled")
            self._remaining -= 1
        self._pending.clear()
        for thread, _ in self._active_threads.values():
            thread.requestInterruption()
        self.cancel_btn.setEnabled(False)
        self.statusBar().showMessage("Cancel requested; in-flight commands finish first", 5000)
        self._check_complete()

    def _set_running(self, running: bool) -> None:
        self.run_btn.setEnabled(not running)
        self.cancel_btn.setEnabled(running)
        self.mode.setEnabled(not running)

    # ----- slots from workers (queued onto the main thread) ---------------- #

    @Slot(str, str)
    def _on_progress(self, key: str, msg: str) -> None:
        stamp = time.strftime("%H:%M:%S")
        self._logs.setdefault(key, []).append(f"{stamp} {msg}")
        self._set_cell(key, COL_LAST, msg)
        if self._selected_key() == key:
            self._show_selected()

    @Slot(object)
    def _on_done(self, result: JobResult) -> None:
        status = "ok" if result.ok else ("cancelled" if result.error.startswith("InterruptedError") else "failed")
        self._set_cell(result.key, COL_STATUS, status)
        self._set_cell(result.key, COL_THREAD, result.thread_name)
        self._set_cell(result.key, COL_ELAPSED, f"{result.elapsed:.1f}s")
        self._set_cell(result.key, COL_LAST, result.error or "done")
        text = result.output
        if result.error:
            text += f"\n!!! {result.error}\n"
        self._outputs[result.key] = text
        if self._selected_key() == result.key:
            self._show_selected()

        if self._mode == "QThreadPool":
            self._pool_signals.pop(result.key, None)
            self._remaining -= 1
            self._update_active_label()
            self._check_complete()

    @Slot()
    def _on_thread_finished(self) -> None:
        thread = self.sender()
        name = thread.objectName() if thread is not None else ""
        entry = self._active_threads.pop(name, None)
        if entry is not None:
            entry[0].deleteLater()
            self._remaining -= 1
        self._start_next()
        self._check_complete()

    def _check_complete(self) -> None:
        if self._remaining <= 0 and not self._active_threads:
            self._set_running(False)
            elapsed = time.monotonic() - self._run_started
            self.statusBar().showMessage(f"Run complete in {elapsed:.1f}s ({self._mode})", 10000)
        self._update_active_label()

    # ----- helpers --------------------------------------------------------- #

    def _set_cell(self, key: str, col: int, text: str) -> None:
        row = self._rows.get(key)
        if row is None:
            return
        item = self.table.item(row, col)
        if item is None:
            self.table.setItem(row, col, QTableWidgetItem(text))
        else:
            item.setText(text)

    def _selected_key(self) -> str | None:
        rows = self.table.selectionModel().selectedRows()
        if not rows:
            return None
        row = rows[0].row()
        for key, r in self._rows.items():
            if r == row:
                return key
        return None

    @Slot()
    def _show_selected(self) -> None:
        key = self._selected_key()
        if key is None:
            return
        log = "\n".join(self._logs.get(key, []))
        self.output.setPlainText(f"{log}\n\n{self._outputs.get(key, '')}")

    def _update_active_label(self) -> None:
        if self._mode == "QThreadPool":
            active = self._pool.activeThreadCount()
        else:
            active = len(self._active_threads)
        self.active_label.setText(
            f"mode={self._mode}  active={active}  remaining={max(self._remaining, 0)}  "
            f"dtt={'on' if DEBUG_THIS_THREAD else 'off'}"
        )

    @Slot()
    def _on_heartbeat(self) -> None:
        self._beat += 1
        spinner = "|/-\\"[self._beat % 4]
        self.heartbeat_label.setText(f"main loop {spinner} {self._beat}")
        if self._mode == "QThreadPool" and self._remaining > 0:
            self._update_active_label()

    # ----- shutdown -------------------------------------------------------- #

    def closeEvent(self, event) -> None:
        busy = self._active_threads or (self._mode == "QThreadPool" and self._remaining > 0)
        if busy:
            self._cancel_run()
            for thread, _ in list(self._active_threads.values()):
                if not thread.wait(5000):
                    thread.terminate()
                    thread.wait()
            self._pool.waitForDone(5000)
        event.accept()


def main() -> int:
    global DEBUG_THIS_THREAD
    ap = argparse.ArgumentParser(description=APP_NAME)
    ap.add_argument("--inventory", help="host[,device_type[,port]] per line")
    ap.add_argument("--dtt", action="store_true", help="call debugpy.debug_this_thread() in each worker")
    args, qt_args = ap.parse_known_args()
    DEBUG_THIS_THREAD = args.dtt

    inv_text = Path(args.inventory).expanduser().read_text() if args.inventory else ""

    QThread.currentThread().setObjectName("main")
    app = QApplication([sys.argv[0], *qt_args])
    app.setApplicationName(APP_NAME)
    app.setApplicationVersion(APP_VERSION)
    win = MainWindow(inv_text)
    win.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())