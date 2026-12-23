// tests/test_subprocess.cpp
//
// Child processes under the debugger: a multiprocessing pool whose worker
// function has the breakpoint. Against real debugpy, like test_session.cpp,
// because the startDebugging round trip and the tree's end are exactly the
// parts where debugpy's behaviour decides the design.
//
// mp_pool.py, by line:
//    6 def work(n):                     13     mp.set_start_method(argv[1])
//    7     print(f"worker {n}")        14     time.sleep(argv[2])
//    8     sq = n * n                   15     with mp.Pool(2) as pool:
//    9     return sq                    16         print("results", ...)
//                                       17     print("parent done", ...)
//
// argv[1] is the start method: fork is Linux's default, spawn the only one
// on macOS and Windows. Both are run here where they exist.
#include <QPointer>
#include <QSet>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <sys/types.h>
#endif

#include "debugsession.h"
#include "testutil.h"

namespace {

// Everything the tree does, from the root and every child.
struct TreeRecorder {
    struct Stop {
        QPointer<DebugSession> session;
        QVector<DebugSession::StackFrame> frames;
    };
    QVector<Stop> stops;
    QList<QPointer<DebugSession>> started;
    int ended = 0;
    QSet<qint64> pids;
    bool terminated = false;
    int exitCode = -1;
    bool killed = false;
    QString out;
    QStringList errors;

    explicit TreeRecorder(DebugSession &root) {
        watch(&root);
        QObject::connect(&root, &DebugSession::terminated, [this](int code, bool k) {
            terminated = true;
            exitCode = code;
            killed = k;
        });
        QObject::connect(&root, &DebugSession::output,
                         [this](const QString &t, bool) { out += t; });
        QObject::connect(&root, &DebugSession::errorOccurred,
                         [this](const QString &e) { errors << e; });
        QObject::connect(&root, &DebugSession::childStarted, [this](DebugSession *c) {
            started << c;
            watch(c);
        });
        QObject::connect(&root, &DebugSession::childEnded, [this](DebugSession *) { ++ended; });
    }
    void watch(DebugSession *s) {
        QPointer<DebugSession> p(s);
        QObject::connect(s, &DebugSession::stopped,
                         [this, p](const QString &, const QString &,
                                   const QVector<DebugSession::StackFrame> &f) {
                             stops.push_back({p, f});
                             if (p && p->debuggeePid() > 0) pids.insert(p->debuggeePid());
                         });
    }
    bool waitStops(int n, int ms = 40000) {
        return waitFor([&] { return stops.size() >= n; }, ms);
    }
};

QVector<DebugSession::Variable> localsOf(DebugSession *s, int frameId) {
    QVector<DebugSession::Variable> scopes, vars;
    bool done = false;
    s->scopes(frameId, [&](QVector<DebugSession::Variable> v) {
        scopes = v;
        done = true;
    });
    if (!waitFor([&] { return done; }, 10000) || scopes.isEmpty()) return {};
    done = false;
    s->variables(scopes.first().ref, [&](QVector<DebugSession::Variable> v) {
        vars = v;
        done = true;
    });
    waitFor([&] { return done; }, 10000);
    return vars;
}

QString valueOf(const QVector<DebugSession::Variable> &vars, const char *name) {
    for (const auto &v : vars)
        if (v.name == QLatin1String(name)) return v.value;
    return {};
}

bool alive(qint64 pid) {
#ifdef Q_OS_UNIX
    return pid > 0 && ::kill(static_cast<pid_t>(pid), 0) == 0;
#else
    Q_UNUSED(pid);
    return false;
#endif
}

// Breakpoint in the worker; every stop is in a child, at line 8, with n set;
// each is resumed until the run ends on its own with the parent's result.
void poolStopsInWorkers(const char *method) {
    DebugSession s;
    s.setPython(testPython());
    TreeRecorder rec(s);
    const QString script = fixture("mp_pool.py");
    s.setBreakpoints(script, {8});
    CHECK(s.start(script, {QString::fromLatin1(method)}));

    QSet<QString> seen;
    int handled = 0;
    // Three tasks, two workers: three stops, in whichever workers got them.
    while (handled < 3) {
        if (!rec.waitStops(handled + 1)) break;
        const auto st = rec.stops[handled++];
        CHECK(st.session != nullptr);
        if (!st.session) break;
        CHECK(st.session->isChild());
        CHECK(st.session != &s);
        CHECK(!st.frames.isEmpty());
        if (st.frames.isEmpty()) break;
        CHECK_EQ(st.frames[0].line, 8);
        CHECK_EQ(st.frames[0].name.toStdString(), std::string("work"));
        CHECK(st.session->state() == DebugSession::State::Stopped);
        CHECK_EQ(st.session->lastFrames().size(), st.frames.size());
        const QString n = valueOf(localsOf(st.session, st.frames[0].id), "n");
        CHECK(n == "1" || n == "2" || n == "3");
        seen.insert(n);
        // The root is not paused by a child's stop.
        CHECK(s.state() == DebugSession::State::Running);
        st.session->resume();
    }
    CHECK_EQ(handled, 3);
    CHECK_EQ(seen.size(), 3);
    CHECK(waitFor([&] { return rec.terminated; }, 40000));
    CHECK_EQ(rec.exitCode, 0);
    CHECK(!rec.killed);
    // The parent's output, and the workers', in the root's console.
    CHECK(rec.out.contains("results [1, 4, 9]"));
    CHECK(rec.out.contains("worker 1"));
    CHECK(rec.out.contains("worker 3"));
    // Once each: the inherited stdout, not that and debugpy's copy too.
    CHECK_EQ(int(rec.out.count("worker 2")), 1);
    CHECK(rec.started.size() >= 2);  // two workers (spawn adds the resource tracker)
    CHECK_EQ(rec.ended, int(rec.started.size()));
    CHECK(s.children().isEmpty());
    for (const QString &e : rec.errors) std::fprintf(stderr, "    error: %s\n", qPrintable(e));
    // debugpy's tracebacks are the noise this design is meant to avoid.
    CHECK(!rec.out.contains("Traceback"));
}

}  // namespace

#ifdef Q_OS_LINUX
TEST(subprocess_fork_pool_stops_in_each_worker) { poolStopsInWorkers("fork"); }
#endif

TEST(subprocess_spawn_pool_stops_in_each_worker) { poolStopsInWorkers("spawn"); }

TEST(subprocess_stop_while_a_worker_is_paused_ends_the_tree) {
    DebugSession s;
    s.setPython(testPython());
    TreeRecorder rec(s);
    const QString script = fixture("mp_pool.py");
    s.setBreakpoints(script, {8});
    CHECK(s.start(script, {QStringLiteral("spawn")}));
    CHECK(rec.waitStops(1));
    const qint64 rootPid = s.debuggeePid();
    QList<qint64> childPids;
    for (const auto &c : rec.started)
        if (c && c->debuggeePid() > 0) childPids << c->debuggeePid();
    CHECK(rootPid > 0);
    CHECK(!childPids.isEmpty());

    s.stop();
    CHECK(waitFor([&] { return rec.terminated; }, 15000));
    CHECK(rec.killed);
    CHECK(s.children().isEmpty());
    CHECK_EQ(rec.ended, int(rec.started.size()));
    // Nothing left running: the parent and every worker.
    CHECK(waitFor([&] {
        if (alive(rootPid)) return false;
        for (qint64 p : childPids)
            if (alive(p)) return false;
        return true;
    }, 5000));
    CHECK(!dumpOnFail(rec.out.contains("Traceback"), "session output", rec.out));
    CHECK(!rec.out.contains("NoMoreMessages"));
}

TEST(subprocess_breakpoint_added_while_paused_reaches_the_worker) {
    DebugSession s;
    s.setPython(testPython());
    TreeRecorder rec(s);
    const QString script = fixture("mp_pool.py");
    s.setBreakpoints(script, {8});
    CHECK(s.start(script, {QStringLiteral("spawn")}));
    CHECK(rec.waitStops(1));
    QPointer<DebugSession> first = rec.stops[0].session;
    CHECK(first != nullptr);
    if (!first) { s.stop(); return; }
    // Set on the root, as the window does: it goes to every child.
    s.setBreakpoints(script, {8, 9});
    CHECK(first->breakpoints().value(DebugSession::normalizePath(script)) == QVector<int>({8, 9}));
    pump(300);  // let the setBreakpoints answers come back
    first->resume();
    // The same worker next stops at 9 (other workers may stop at 8 first).
    CHECK(waitFor([&] {
        for (int i = 1; i < rec.stops.size(); ++i)
            if (rec.stops[i].session == first && !rec.stops[i].frames.isEmpty() &&
                rec.stops[i].frames[0].line == 9)
                return true;
        return false;
    }, 30000));
    s.stop();
    CHECK(waitFor([&] { return rec.terminated; }, 15000));
}

TEST(subprocess_breakpoints_set_before_workers_exist_reach_them) {
    DebugSession s;
    s.setPython(testPython());
    TreeRecorder rec(s);
    const QString script = fixture("mp_pool.py");
    // The parent sleeps 2 s before making its pool.
    CHECK(s.start(script, {QStringLiteral("spawn"), QStringLiteral("2")}));
    CHECK(waitFor([&] { return s.state() == DebugSession::State::Running; }, 20000));
    s.setBreakpoints(script, {8});
    CHECK(rec.waitStops(1));
    if (!rec.stops.isEmpty() && !rec.stops[0].frames.isEmpty()) {
        CHECK(rec.stops[0].session && rec.stops[0].session->isChild());
        CHECK_EQ(rec.stops[0].frames[0].line, 8);
    }
    s.stop();
    CHECK(waitFor([&] { return rec.terminated; }, 15000));
}

TEST(subprocess_off_leaves_children_alone) {
    DebugSession s;
    s.setPython(testPython());
    s.setSubProcess(false);
    TreeRecorder rec(s);
    const QString script = fixture("mp_pool.py");
    s.setBreakpoints(script, {8});
    CHECK(s.start(script, {QStringLiteral("spawn")}));
    CHECK(waitFor([&] { return rec.terminated; }, 40000));
    CHECK_EQ(rec.exitCode, 0);
    CHECK(rec.stops.isEmpty());
    CHECK(rec.started.isEmpty());
    CHECK(rec.out.contains("results [1, 4, 9]"));
}

// --- the window ---------------------------------------------------------------

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "mainwindow.h"
#include "venvutil.h"

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;

namespace {

struct PoolWindow {
    QTemporaryDir t;
    QString root, pool;
    SettingsFile settings;
    MainWindow *w = nullptr;
    bool ok = false;
    PoolWindow() {
        root = QDir(t.path()).canonicalPath();
        pool = root + "/pool.py";  // spawn: its default start method
        if (!QFile::copy(fixture("mp_pool.py"), pool)) return;
        settings.write(toolsJson(testPython()));
        w = new MainWindow();
        w->resize(1280, 820);
        w->show();
        if (!w->openProject(root)) return;
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        ok = true;
    }
    ~PoolWindow() {
        if (!w) return;
        w->stopAll();
        waitFor([&] { return !w->isRunning(); }, 15000);
        delete w;
    }
    QAction *action(const char *name) const { return w->findChild<QAction *>(name); }
    QString out() const {
        RunInstance *r = w->runFor("pool");
        return r && r->console ? r->console->toPlainText() : QString();
    }
    bool childPaused() const {
        DebugSession *d = w->pausedSession();
        return d && d->isChild();
    }
    bool arrowAt(int row) const {
        EditorWidget *ed = w->editorForPath(pool);
        if (!ed) return false;
        const auto rows = ed->lineMarkerRows(LM::ExecutionPoint);
        return std::find(rows.begin(), rows.end(), row) != rows.end();
    }
    bool localsHave(const char *name) const {
        QTreeWidget *v = w->variablesTree();
        if (v->topLevelItemCount() == 0) return false;
        QTreeWidgetItem *locals = v->topLevelItem(0);
        for (int i = 0; i < locals->childCount(); ++i)
            if (locals->child(i)->text(0) == QLatin1String(name)) return true;
        return false;
    }
};

}  // namespace

TEST(subprocess_window_a_paused_worker_takes_the_panes_and_resumes_through_to_the_end) {
    PoolWindow win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    CHECK(win.action("attachSubprocesses")->isChecked());  // on by default
    EditorWidget *ed = w->openPath(win.pool);
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(7, LM::Breakpoint);  // line 8, in work()
    if (qEnvironmentVariableIsSet("PYBENCHIDE_DIAG_TRAFFIC")) win.action("logTraffic")->setChecked(true);
    w->debugFile(win.pool);
    RunInstance *r = w->runFor("pool");
    CHECK(r != nullptr);
    if (!r) return;

    CHECK(waitFor([&] { return win.childPaused(); }, 40000));
    // The panes show the worker: arrow, frames, its locals.
    CHECK(win.arrowAt(7));
    CHECK(w->stackView()->count() > 0);
    if (w->stackView()->count() > 0)
        CHECK(w->stackView()->item(0)->text().startsWith("work"));
    CHECK(waitFor([&] { return win.localsHave("n"); }, 10000));
    // The run is "paused" though its main process is not.
    CHECK(r->state() == DebugSession::State::Stopped);
    CHECK(r->debugSession()->state() == DebugSession::State::Running);
    CHECK(win.action("resume")->isEnabled());
    CHECK(win.action("stepOver")->isEnabled());
    // The process box: the main process and at least the two workers.
    QComboBox *box = w->processBox();
    CHECK(box->isVisibleTo(w));
    CHECK(box->count() >= 3);
    CHECK(box->currentText().contains("paused"));
    CHECK(box->currentText().startsWith("Process "));
    CHECK(box->itemText(0).startsWith("pool.py"));
    // PYBENCHIDE_SHOT=/tmp/shot: the window paused in a worker, box open.
    if (const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT"); !shot.isEmpty()) {
        pump(300);
        w->grab().save(shot + "-subprocess.png");
    }

    // Step Over stays with the worker: line 9, same process.
    DebugSession *worker = w->pausedSession();
    win.action("stepOver")->trigger();
    const bool stepped = waitFor([&] {
        return w->pausedSession() == worker && win.arrowAt(8);
    }, 15000);
    if (!stepped) {
        QString state;
        state += QStringLiteral("paused session is the worker: %1\n")
                     .arg(w->pausedSession() == worker ? "yes" : "no");
        state += QStringLiteral("arrow at row 8: %1, at row 7: %2\n")
                     .arg(win.arrowAt(8) ? "yes" : "no", win.arrowAt(7) ? "yes" : "no");
        state += QStringLiteral("process box: %1\n").arg(w->processBox()->currentText());
        for (DebugSession *p : r->processes()) {
            static const char *names[] = {"Idle", "Starting", "Running", "Stopped"};
            state += QStringLiteral("  %1%2: %3%4, top frame %5\n")
                         .arg(p == worker ? "[stepped] " : "", p->label(),
                              names[static_cast<int>(p->state())],
                              p->isStepping() ? " (stepping)" : "",
                              p->lastFrames().isEmpty()
                                  ? QStringLiteral("-")
                                  : QStringLiteral("%1:%2").arg(p->lastFrames()[0].name)
                                        .arg(p->lastFrames()[0].line));
        }
        if (qEnvironmentVariableIsSet("PYBENCHIDE_DIAG_TRAFFIC"))
            state += QStringLiteral("---- traffic ----\n") + w->debugLogView()->toPlainText();
        if (w->stackView()->count() > 0)
            state += QStringLiteral("top frame: %1\n").arg(w->stackView()->item(0)->text());
        state += win.out();
        dumpOnFail(true, "after Step Over", state);
    }
    CHECK(stepped);

    // Resume every stop until the run ends on its own.
    int resumes = 0;
    CHECK(waitFor([&] {
        if (!r->isActive()) return true;
        if (w->pausedSession() && win.action("resume")->isEnabled()) {
            win.action("resume")->trigger();
            ++resumes;
        }
        return false;
    }, 60000));
    CHECK(resumes >= 3);  // the step's stop, then the other two tasks
    const QString out = win.out();
    CHECK(out.contains("worker 1"));
    CHECK(out.contains("worker 3"));
    CHECK_EQ(int(out.count("worker 2")), 1);
    CHECK(out.contains("results [1, 4, 9]"));
    CHECK(out.contains("exited with code 0"));
    CHECK(!dumpOnFail(out.contains("Traceback"), "run output", out));
    CHECK(!box->isVisibleTo(w));
    CHECK(ed->lineMarkerRows(LM::ExecutionPoint).empty());
}

TEST(subprocess_window_picking_a_process_in_the_box_shows_its_pause) {
    PoolWindow win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    EditorWidget *ed = w->openPath(win.pool);
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(7, LM::Breakpoint);
    w->debugFile(win.pool);
    RunInstance *r = w->runFor("pool");
    if (!r) { CHECK(false); return; }
    // Both workers paused at once: the first holds the panes, the second
    // waits in the box.
    auto pausedChildren = [&] {
        int n = 0;
        for (DebugSession *d : r->processes())
            if (d->isChild() && d->state() == DebugSession::State::Stopped) ++n;
        return n;
    };
    CHECK(waitFor([&] { return pausedChildren() >= 2; }, 40000));
    DebugSession *first = w->pausedSession();
    CHECK(first && first->isChild());
    QComboBox *box = w->processBox();
    int other = -1;
    for (int i = 0; i < box->count(); ++i) {
        auto *d = reinterpret_cast<DebugSession *>(box->itemData(i).value<quintptr>());
        if (d && d != first && d->state() == DebugSession::State::Stopped) other = i;
    }
    CHECK(other >= 0);
    if (other < 0) return;
    Q_EMIT box->activated(other);
    DebugSession *second = w->pausedSession();
    CHECK(second && second != first && second->isChild());
    CHECK_EQ(box->currentIndex(), other);
    CHECK(win.arrowAt(7));
    CHECK(waitFor([&] { return win.localsHave("n"); }, 10000));

    // Stop ends the whole tree from there.
    const qint64 rootPid = r->debugSession()->debuggeePid();
    win.action("stop")->trigger();
    CHECK(waitFor([&] { return !r->isActive(); }, 15000));
    CHECK(waitFor([&] { return !alive(rootPid); }, 5000));
    CHECK(!box->isVisibleTo(w));
    CHECK(w->stackView()->count() == 0);
    CHECK(win.out().contains("stopped"));
    CHECK(!win.out().contains("Traceback"));
}

TEST(subprocess_window_attach_to_subprocesses_off_runs_the_pool_without_stopping) {
    PoolWindow win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    win.action("attachSubprocesses")->setChecked(false);
    EditorWidget *ed = w->openPath(win.pool);
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(7, LM::Breakpoint);
    w->debugFile(win.pool);
    RunInstance *r = w->runFor("pool");
    if (!r) { CHECK(false); return; }
    CHECK(waitFor([&] { return !r->isActive(); }, 40000));
    CHECK(win.out().contains("results [1, 4, 9]"));
    CHECK(win.out().contains("exited with code 0"));
    CHECK(!win.out().contains("Paused"));
    CHECK(!w->processBox()->isVisibleTo(w));
    // Saved in QSettings, which on Windows and macOS is the user's own (setPath
    // does not move the native format there): left off, the next run fails.
    win.action("attachSubprocesses")->setChecked(true);
}
