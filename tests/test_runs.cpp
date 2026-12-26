// tests/test_runs.cpp
//
// Run and Debug, and several of them at once: one tab per run configuration,
// a plain Run with no debugger in it, runs side by side, the debug panes
// following the selected run, breakpoints reaching every debug run, and
// starting a configuration that is already running.
//
//   probe.py   reports whether a debugger is loaded and what stdin gave it
//   server.py  prints "serving", then runs until stopped
//   client.py  1 x = 1 / 2 y = x + 1 / 3 print("client", y)
//   loop.py    loops until done.flag appears, for breakpoints set while it runs
#include <QAction>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextBlock>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>

#include <ostream>

#include "mainwindow.h"
#include "project.h"
#include "runprocess.h"
#include "terminaltab.h"
#include "testutil.h"
#include "venvutil.h"

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;

inline std::ostream &operator<<(std::ostream &o, const QString &s) {
    return o << s.toStdString();
}

namespace {

void put(const QString &path, const QByteArray &data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(data);
}

struct Files {
    QTemporaryDir t;
    QString root;
    QString probe, server, client, loop;
    Files() {
        root = QDir(t.path()).canonicalPath();
        probe = root + "/probe.py";
        server = root + "/server.py";
        client = root + "/client.py";
        loop = root + "/loop.py";
        put(probe,
            "import sys\n"
            "print('debugger loaded:', any(m in sys.modules for m in ('debugpy', 'pydevd')))\n"
            "print('stdin:', repr(sys.stdin.read()))\n"
            "print('args:', sys.argv[1:])\n");
        put(server,
            "import time\n"
            "print('serving', flush=True)\n"
            "while True:\n"
            "    time.sleep(0.05)\n");
        put(client, "x = 1\ny = x + 1\nprint('client', y)\n");
        // Loops until done.flag appears beside it, so a test ends it at once.
        put(loop,
            "import os, time\n"
            "flag = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'done.flag')\n"
            "while not os.path.exists(flag):\n"
            "    time.sleep(0.02)\n"
            "print('loop done')\n");
    }
};

struct Window {
    Files proj;
    SettingsFile settings;
    MainWindow *w = nullptr;
    bool ok = false;
    Window() {
        settings.write(toolsJson(testPython()));
        w = new MainWindow();
        w->resize(1280, 820);
        w->show();
        if (!w->openProject(proj.root)) return;
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        ok = true;
    }
    ~Window() {
        if (!w) return;
        w->stopAll();
        waitFor([&] { return !w->isRunning(); }, 15000);
        delete w;
    }
    QAction *action(const char *name) const { return w->findChild<QAction *>(name); }
    RunInstance *run(const QString &key) const { return w->runFor(key); }
    QString out(const QString &key) const {
        RunInstance *r = run(key);
        return r && r->console ? r->console->toPlainText() : QString();
    }
    static bool paused(RunInstance *r) {
        return r && r->debugSession() &&
               r->debugSession()->state() == DebugSession::State::Stopped;
    }
    bool arrowAt(const QString &path, int row) const {
        EditorWidget *ed = w->editorForPath(path);
        if (!ed) return false;
        const auto rows = ed->lineMarkerRows(LM::ExecutionPoint);
        return std::find(rows.begin(), rows.end(), row) != rows.end();
    }
    // A second configuration for the same script, so two runs of it can go
    // at once.
    void addConfig(const QString &name, const QString &script, const QString &args) {
        Project::RunConfig c;
        c.name = name;
        c.script = script;
        c.args = args;
        w->project()->runConfigs.append(c);
    }
};

}  // namespace

TEST(run_runs_the_script_with_no_debugger_in_it) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    // A breakpoint Run must ignore.
    EditorWidget *ed = w->openPath(win.proj.probe);
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(1, LM::Breakpoint);
    w->runFile(win.proj.probe);
    RunInstance *r = win.run("probe");
    CHECK(r != nullptr);
    if (!r) return;
    CHECK(r->mode() == RunInstance::Mode::Run);
    CHECK(w->session() == nullptr);  // no debug panes to fill
    CHECK(waitFor([&] { return !w->isRunning(); }, 20000));
    const QString out = win.out("probe");
    CHECK(out.contains("debugger loaded: False"));
    CHECK(out.contains("stdin: ''"));  // closed, as under the debugger's console
    CHECK(out.contains("exited with code 0"));
    CHECK(!out.contains("debugpy"));
    // Its own tab, named after the configuration, with the output in it.
    const int i = w->bottomPanel()->indexOf(r->box);
    CHECK(i >= 0);
    CHECK_EQ(w->bottomPanel()->tabText(i), QStringLiteral("probe"));
    // Nothing was paused at any point.
    CHECK(ed->lineMarkerRows(LM::ExecutionPoint).empty());
    // Its font is the terminals'.
    CHECK(r->console->font().family() == w->terminalFont().family());
}

TEST(a_run_and_a_debug_run_go_side_by_side) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    w->runFile(win.proj.server);
    CHECK(waitFor([&] { return win.out("server").contains("serving"); }, 20000));

    EditorWidget *ed = w->openPath(win.proj.client);
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(1, LM::Breakpoint);
    w->debugFile(win.proj.client);
    RunInstance *server = win.run("server");
    RunInstance *client = win.run("client");
    CHECK(server && client && server != client);
    if (!server || !client) return;
    CHECK(waitFor([&] { return Window::paused(client); }, 30000));
    CHECK_EQ(w->activeRunCount(), 2);
    CHECK(w->currentRun() == client);
    CHECK(w->session() == client->debugSession());
    CHECK(win.arrowAt(win.proj.client, 1));
    CHECK(w->stackView()->count() > 0);
    // Both tabs are there, each with its own output.
    CHECK(w->bottomPanel()->indexOf(server->box) >= 0);
    CHECK(w->bottomPanel()->indexOf(client->box) >= 0);
    CHECK(!win.out("client").contains("serving"));

    // Stop offers both runs, by name.
    QMenu *menu = w->findChild<QMenu *>("stopMenu");
    CHECK(menu != nullptr);
    if (menu) {
        Q_EMIT menu->aboutToShow();
        QStringList texts;
        for (QAction *a : menu->actions()) texts << a->text();
        CHECK(texts.contains("Stop 'server'"));
        CHECK(texts.contains("Stop 'client'"));
    }

    // Stopping the server leaves the client paused where it was.
    server->stop();
    CHECK(waitFor([&] { return !server->isActive(); }, 15000));
    CHECK(win.out("server").contains("stopped"));
    CHECK(Window::paused(client));
    CHECK(win.arrowAt(win.proj.client, 1));
    CHECK_EQ(w->activeRunCount(), 1);

    win.action("start")->trigger();  // Continue, on the client
    CHECK(waitFor([&] { return !client->isActive(); }, 20000));
    CHECK(win.out("client").contains("client 2"));
}

TEST(the_debug_panes_follow_the_selected_run) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    // Two configurations of one script, so both stop on the same breakpoint.
    win.addConfig("first", win.proj.client, "1");
    win.addConfig("second", win.proj.client, "2");
    EditorWidget *ed = w->openPath(win.proj.client);
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(1, LM::Breakpoint);

    w->selectRunConfig("first");
    win.action("start")->trigger();
    RunInstance *first = win.run("first");
    CHECK(waitFor([&] { return Window::paused(first); }, 30000));
    w->selectRunConfig("second");
    win.action("start")->trigger();
    RunInstance *second = win.run("second");
    CHECK(first && second && first != second);
    if (!first || !second) return;
    CHECK(waitFor([&] { return Window::paused(second); }, 30000));
    // The first was paused and selected when the second stopped: it keeps
    // the panes, and the second only says so.
    CHECK(w->currentRun() == second || w->currentRun() == first);
    w->selectRun(first);
    CHECK(w->session() == first->debugSession());

    // Step the first; the second stays where it is.
    win.action("stepOver")->trigger();
    CHECK(waitFor([&] { return Window::paused(first) && win.arrowAt(win.proj.client, 2); }, 15000));
    CHECK_EQ(second->frames.value(0).line, 2);  // still line 2 (row 1)

    // Select the second: the arrow and the stack move to it.
    w->selectRun(second);
    CHECK(w->session() == second->debugSession());
    CHECK(win.arrowAt(win.proj.client, 1));
    CHECK(!win.arrowAt(win.proj.client, 2));
    CHECK(w->stackView()->count() > 0);
    // Its REPL answers from its own frame.
    w->replField()->setText("x * 10");
    Q_EMIT w->replField()->returnPressed();
    CHECK(waitFor([&] { return win.out("second").contains("\n10\n"); }, 10000));

    // Bringing the first's tab forward selects it again, at its own line.
    w->bottomPanel()->setCurrentWidget(first->box);
    CHECK(w->currentRun() == first);
    CHECK(win.arrowAt(win.proj.client, 2));
}

TEST(debug_starts_what_the_box_shows_while_another_run_is_paused) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    EditorWidget *ed = w->openPath(win.proj.client);
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(1, LM::Breakpoint);
    w->debugFile(win.proj.client);
    RunInstance *client = win.run("client");
    CHECK(waitFor([&] { return Window::paused(client); }, 30000));
    // The menu says what each item starts, and Resume is there for the
    // paused one.
    CHECK_EQ(win.action("debug")->text(), QStringLiteral("&Debug 'client'"));
    CHECK_EQ(win.action("run")->text(), QStringLiteral("&Run 'client'"));
    CHECK(win.action("resume")->isEnabled());

    // Another configuration in the box: Debug starts it, the paused one
    // stays paused.
    const int i = w->project()->ensureRunConfig(win.proj.server, QString());
    w->selectRunConfig(w->project()->runConfigs[i].name);
    CHECK_EQ(win.action("debug")->text(), QStringLiteral("&Debug 'server'"));
    win.action("debug")->trigger();
    RunInstance *server = win.run("server");
    CHECK(server != nullptr);
    CHECK(waitFor([&] { return win.out("server").contains("serving"); }, 30000));
    CHECK(Window::paused(client));
    CHECK_EQ(w->activeRunCount(), 2);

    // Back on the client's tab: Resume continues it.
    w->selectRun(client);
    CHECK(win.action("resume")->isEnabled());
    win.action("resume")->trigger();
    CHECK(waitFor([&] { return !client->isActive(); }, 20000));
    CHECK(win.out("client").contains("client 2"));
    CHECK(server->isActive());
}

TEST(without_a_project_debug_starts_the_file_in_front_while_another_is_paused) {
    QTemporaryDir dir;
    const QString a = QDir(dir.path()).canonicalPath() + "/a.py";
    const QString b = QDir(dir.path()).canonicalPath() + "/b.py";
    put(a, "x = 1\ny = 2\n");
    put(b, "import time\nprint('b up', flush=True)\ntime.sleep(30)\n");
    SettingsFile settings;
    settings.write(toolsJson(testPython()));
    auto *w = new MainWindow();
    w->show();
    w->pythonField()->setText(testPython());
    EditorWidget *ea = w->openPath(a);
    if (!ea) { CHECK(false); delete w; return; }
    ea->addLineMarker(1, LM::Breakpoint);
    w->findChild<QAction *>("debug")->trigger();
    CHECK(waitFor([&] { return w->pausedSession() != nullptr; }, 30000));
    RunInstance *ra = w->runFor(a);

    // b.py in front: Debug says b.py, and starts it.
    w->openPath(b);
    QAction *debug = w->findChild<QAction *>("debug");
    CHECK_EQ(debug->text(), QStringLiteral("&Debug 'b.py'"));
    debug->trigger();
    RunInstance *rb = w->runFor(b);
    CHECK(rb != nullptr && rb != ra);
    CHECK(waitFor([&] {
        return rb && rb->console && rb->console->toPlainText().contains("b up");
    }, 30000));
    CHECK(ra && ra->state() == DebugSession::State::Stopped);
    w->stopAll();
    waitFor([&] { return !w->isRunning(); }, 15000);
    delete w;
}

TEST(a_breakpoint_set_while_running_reaches_every_debug_run) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    win.addConfig("loop A", win.proj.loop, "");
    win.addConfig("loop B", win.proj.loop, "");
    EditorWidget *ed = w->openPath(win.proj.loop);
    if (!ed) { CHECK(false); return; }
    w->selectRunConfig("loop A");
    win.action("start")->trigger();
    w->selectRunConfig("loop B");
    win.action("start")->trigger();
    RunInstance *a = win.run("loop A");
    RunInstance *b = win.run("loop B");
    CHECK(a && b);
    if (!a || !b) return;
    CHECK(waitFor([&] {
        return a->state() == DebugSession::State::Running &&
               b->state() == DebugSession::State::Running;
    }, 30000));
    pump(300);  // past the handshake, into the loop
    w->toggleBreakpoint(ed, 3);  // time.sleep(0.02)
    CHECK(waitFor([&] { return Window::paused(a) && Window::paused(b); }, 20000));
    // Removed while both are paused: both run on to the end.
    w->toggleBreakpoint(ed, 3);
    pump(400);  // the coalesced setBreakpoints
    put(win.proj.root + "/done.flag", "");
    w->selectRun(a);
    win.action("start")->trigger();
    w->selectRun(b);
    win.action("start")->trigger();
    CHECK(waitFor([&] { return !w->isRunning(); }, 60000));
    CHECK(win.out("loop A").contains("loop done"));
    CHECK(win.out("loop B").contains("loop done"));
}

TEST(starting_a_configuration_that_is_running_asks_to_rerun_it) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    int asked = 0;
    bool answer = false;
    w->setRerunConfirmation([&](const QString &title) {
        ++asked;
        CHECK_EQ(title, QStringLiteral("server"));
        return answer;
    });
    w->runFile(win.proj.server);
    CHECK(waitFor([&] { return win.out("server").contains("serving"); }, 20000));
    RunInstance *r = win.run("server");

    // No: nothing changes.
    w->runFile(win.proj.server);
    CHECK_EQ(asked, 1);
    CHECK(r->isActive());
    CHECK_EQ(win.out("server").count("--- run"), 1);

    // Yes: the same tab, stopped and started again; as Debug this time.
    answer = true;
    w->debugFile(win.proj.server);
    CHECK_EQ(asked, 2);
    CHECK(waitFor([&] { return win.out("server").count("serving") == 2; }, 30000));
    CHECK(r->isActive());
    CHECK(r->mode() == RunInstance::Mode::Debug);
    CHECK_EQ(w->runs().size(), 1);
    CHECK(win.out("server").contains("--- debug server"));
}

TEST(closing_a_running_tab_stops_its_run) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    w->runFile(win.proj.server);
    CHECK(waitFor([&] { return win.out("server").contains("serving"); }, 20000));
    RunInstance *r = win.run("server");
    const qint64 pid = r->runProcess()->pid();
    CHECK(pid > 0);
    Q_EMIT w->bottomPanel()->tabCloseRequested(w->bottomPanel()->indexOf(r->box));
    // The tab is gone at once; the run follows.
    CHECK(win.run("server") == nullptr);
    CHECK(waitFor([&] { return !w->isRunning() && w->runs().isEmpty(); }, 15000));
    CHECK(w->currentRun() == nullptr);
}

TEST(run_in_terminal_runs_the_interpreter_in_a_tab) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    qputenv("SHELL", "/bin/sh");
    put(win.proj.root + "/ask.py", "name = input('name? ')\nprint('hello', name)\n");
    win.action("runInTerminal")->setChecked(true);
    w->runFile(win.proj.root + "/ask.py");
    RunInstance *r = win.run("ask");
    CHECK(r != nullptr);
    if (!r) return;
    CHECK(waitFor([&] { return r->terminal && r->terminal->text().contains("name?"); }, 20000));
    r->terminal->send("plain\r");
    CHECK(waitFor([&] { return r->terminal && r->terminal->text().contains("hello plain"); }, 10000));
    CHECK(waitFor([&] { return !r->isActive(); }, 10000));
    CHECK(win.out("ask").contains("exited with code 0"));
    CHECK(!win.out("ask").contains("debugpy"));
    win.action("runInTerminal")->setChecked(false);  // not left on for later cases
}

TEST(runprocess_stop_ends_a_script_that_would_run_forever) {
    QTemporaryDir dir;
    const QString script = dir.filePath("forever.py");
    put(script, "import time\nprint('up', flush=True)\nwhile True:\n    time.sleep(0.05)\n");
    RunProcess p;
    p.setPython(testPython());
    QString out;
    int code = -2;
    bool killed = false;
    QObject::connect(&p, &RunProcess::output, [&](const QString &t, bool) { out += t; });
    QObject::connect(&p, &RunProcess::terminated, [&](int c, bool k) {
        code = c;
        killed = k;
    });
    CHECK(p.start(script));
    CHECK(waitFor([&] { return out.contains("up"); }, 15000));
    CHECK(p.state() == DebugSession::State::Running);
    p.stop();
    CHECK(waitFor([&] { return !p.isActive(); }, 10000));
    CHECK(killed);
    CHECK(code != -2);
}

// The children each add to a file of their own: one that outlived the Stop
// makes it grow. One of them ignores SIGTERM, and has to go all the same.
TEST(runprocess_stop_ends_what_the_script_started) {
    QTemporaryDir dir;
    put(dir.filePath("beat.py"),
        "import signal, sys, time\n"
        "if sys.argv[2] == 'deaf':\n"
        "    signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
        "def beat(path):\n"
        "    for _ in range(600):\n"
        "        with open(path, 'a') as f: f.write('x')\n"
        "        time.sleep(0.05)\n"
        "beat(sys.argv[1])\n");
    put(dir.filePath("parent.py"),
        "import multiprocessing, subprocess, sys, time\n"
        "def beat(path):\n"
        "    for _ in range(600):\n"
        "        with open(path, 'a') as f: f.write('x')\n"
        "        time.sleep(0.05)\n"
        "if __name__ == '__main__':\n"
        "    subprocess.Popen([sys.executable, 'beat.py', 'a.beat', '-'])\n"
        "    subprocess.Popen([sys.executable, 'beat.py', 'b.beat', 'deaf'])\n"
        "    with multiprocessing.get_context('spawn').Pool(1) as pool:\n"
        "        pool.map(beat, ['c.beat'])\n");
    const auto size = [&](const char *n) { return QFileInfo(dir.filePath(n)).size(); };
    const char *const beats[] = {"a.beat", "b.beat", "c.beat"};
    RunProcess p;
    p.setPython(testPython());
    CHECK(p.start(dir.filePath("parent.py")));
    for (const char *b : beats) CHECK(waitFor([&] { return size(b) > 1; }, 20000));
    p.stop();
    CHECK(waitFor([&] { return !p.isActive(); }, 10000));
    pump(300);  // a write under way when it was killed
    qint64 at[3];
    for (int i = 0; i < 3; ++i) at[i] = size(beats[i]);
    pump(600);
    for (int i = 0; i < 3; ++i) CHECK_EQ(size(beats[i]), at[i]);
}

TEST(a_script_that_ends_by_itself_may_leave_a_child_running) {
    QTemporaryDir dir;
    put(dir.filePath("child.py"),
        "import time\ntime.sleep(1.5)\nopen('done.txt', 'w').close()\n");
    put(dir.filePath("parent.py"),
        "import subprocess, sys\n"
        "subprocess.Popen([sys.executable, 'child.py'], stdout=subprocess.DEVNULL,\n"
        "                 stderr=subprocess.DEVNULL)\n");
    RunProcess p;
    p.setPython(testPython());
    CHECK(p.start(dir.filePath("parent.py")));
    CHECK(waitFor([&] { return !p.isActive(); }, 15000));
    CHECK(!QFile::exists(dir.filePath("done.txt")));
    CHECK(waitFor([&] { return QFile::exists(dir.filePath("done.txt")); }, 15000));
}

TEST(logging_leaves_the_terminal_in_front_and_a_failure_does_not) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    const QString script = win.proj.root + "/logs.py";
    put(script,
        "import logging, os, sys, time\n"
        "logging.basicConfig(level=logging.INFO)\n"
        "print('up', flush=True)\n"
        "while not os.path.exists('go.flag'): time.sleep(0.02)\n"
        "logging.info('routine')\n"
        "while not os.path.exists('fail.flag'): time.sleep(0.02)\n"
        "sys.exit(3)\n");
    w->runFile(script);
    CHECK(waitFor([&] { return win.out("logs").contains("up"); }, 20000));
    TerminalTab *t = w->newTerminal();
    if (!t) { CHECK(false); return; }
    QTabWidget *panel = w->bottomPanel();
    CHECK_EQ(panel->currentWidget(), static_cast<QWidget *>(t));
    put(win.proj.root + "/go.flag", "");
    CHECK(waitFor([&] { return win.out("logs").contains("routine"); }, 10000));
    pump(100);
    CHECK_EQ(panel->currentWidget(), static_cast<QWidget *>(t));
    put(win.proj.root + "/fail.flag", "");
    CHECK(waitFor([&] { return win.out("logs").contains("exited with code 3"); }, 10000));
    CHECK_EQ(panel->currentWidget(), win.run("logs")->box);
}

TEST(output_follows_the_end_only_from_the_end) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    const QString script = win.proj.root + "/lines.py";
    // More lines than the Console keeps, so the oldest go while it is read.
    put(script,
        "import os, time\n"
        "for i in range(19900): print('line', i)\n"
        "print('first', flush=True)\n"
        "while not os.path.exists('more.flag'): time.sleep(0.02)\n"
        "for i in range(500): print('more', i)\n"
        "print('second', flush=True)\n"
        "while not os.path.exists('end.flag'): time.sleep(0.02)\n"
        "for i in range(50): print('end', i)\n"
        "print('third', flush=True)\n");
    w->runFile(script);
    CHECK(waitFor([&] { return win.out("lines").contains("first"); }, 30000));
    QPlainTextEdit *view = win.run("lines")->console;
    QScrollBar *bar = view->verticalScrollBar();
    CHECK_EQ(bar->value(), bar->maximum());
    const auto top = [&] { return view->cursorForPosition(QPoint(2, 2)).block().text(); };
    bar->setValue(10000);
    const QString reading = top();
    CHECK(reading.startsWith("line "));
    put(win.proj.root + "/more.flag", "");
    CHECK(waitFor([&] { return win.out("lines").contains("second"); }, 30000));
    CHECK_EQ(top(), reading);
    // Back at the end, it follows again.
    bar->setValue(bar->maximum());
    put(win.proj.root + "/end.flag", "");
    CHECK(waitFor([&] { return win.out("lines").contains("third"); }, 30000));
    CHECK_EQ(bar->value(), bar->maximum());
}

TEST(runprocess_reports_the_exit_code_and_stderr) {
    QTemporaryDir dir;
    const QString script = dir.filePath("fail.py");
    put(script, "import sys\nprint('to out')\nprint('to err', file=sys.stderr)\nsys.exit(3)\n");
    RunProcess p;
    p.setPython(testPython());
    QString out, err;
    int code = -2;
    bool killed = true;
    QObject::connect(&p, &RunProcess::output, [&](const QString &t, bool isErr) {
        (isErr ? err : out) += t;
    });
    QObject::connect(&p, &RunProcess::terminated, [&](int c, bool k) {
        code = c;
        killed = k;
    });
    CHECK(p.start(script, {"a b"}, dir.path()));
    CHECK(waitFor([&] { return !p.isActive(); }, 15000));
    CHECK_EQ(code, 3);
    CHECK(!killed);
    CHECK(out.contains("to out"));
    CHECK(err.contains("to err"));
    CHECK(!out.contains("to err"));
}

TEST(runprocess_refuses_a_missing_script) {
    RunProcess p;
    QString error;
    QObject::connect(&p, &RunProcess::errorOccurred, [&](const QString &m) { error = m; });
    CHECK(!p.start("/nonexistent/nothing.py"));
    CHECK(error.contains("no such script"));
    CHECK(!p.isActive());
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-runs.png and -runs-dark.png: a
// server running and a client paused beside it, the client's tab in front.
TEST(runs_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    Window win;
    if (!win.ok) return;
    MainWindow *w = win.w;
    w->setAppearance(appearance::Mode::Light);
    w->runFile(win.proj.server);
    waitFor([&] { return win.out("server").contains("serving"); }, 20000);
    EditorWidget *ed = w->openPath(win.proj.client);
    if (!ed) return;
    ed->addLineMarker(1, LM::Breakpoint);
    w->debugFile(win.proj.client);
    waitFor([&] { return Window::paused(win.run("client")); }, 30000);
    waitFor([&] { return w->variablesTree()->topLevelItemCount() > 0; }, 10000);
    pump(500);
    w->grab().save(shot + "-runs.png");
    w->setAppearance(appearance::Mode::Dark);
    pump(500);
    w->grab().save(shot + "-runs-dark.png");
    w->setAppearance(appearance::Mode::System);
}
