// tests/test_attach.cpp
//
// Attaching to a program that runs already, under a real debugpy --listen. Its
// files are a copy in another folder, as a container's are, so a path that is
// not mapped finds no breakpoint and opens no tab.
//
// app.py, by line:
//    1 import subprocess, sys, time     7 if len(sys.argv) > 1:
//    2                                  8     subprocess.Popen([sys.executable, sys.argv[1]])
//    3 def tick(n):                     9 n = 0
//    4     x = n * 2                   10 while n < 3000: ...
//    5     return x
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTcpServer>
#include <QTemporaryDir>

#include "debugsession.h"
#include "mainwindow.h"
#include "outputlinks.h"
#include "project.h"
#include "runconfigdialog.h"
#include "testutil.h"
#include "venvutil.h"

using End = DebugSession::RemoteEnd;
using State = DebugSession::State;

namespace {

const char *const kApp =
    "import subprocess, sys, time\n\ndef tick(n):\n    x = n * 2\n    return x\n\n"
    "if len(sys.argv) > 1:\n    subprocess.Popen([sys.executable, sys.argv[1]])\nn = 0\n"
    "while n < 3000:\n    n += 1\n    tick(n)\n    print('tick', n, flush=True)\n    time.sleep(0.05)\n";
const char *const kChild = "import time\nfor i in range(3000):\n    print('child', i, flush=True)\n    time.sleep(0.05)\n";

void put(const QString &path, const char *text) {
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

struct Remote {
    QTemporaryDir here, there;
    QString local, remote, out;
    QProcess p;
    int port = 0;

    explicit Remote(const QStringList &args = {}, const char *app = kApp) {
        local = QFileInfo(here.path()).canonicalFilePath();
        remote = QFileInfo(there.path()).canonicalFilePath();
        for (const QString &d : {local, remote}) {
            put(d + "/app.py", app);
            put(d + "/child.py", kChild);
        }
        QTcpServer free;
        if (free.listen(QHostAddress::LocalHost)) port = free.serverPort();
        free.close();
        QObject::connect(&p, &QProcess::readyRead, [this] { out += QString::fromUtf8(p.readAll()); });
        p.setProcessChannelMode(QProcess::MergedChannels);
        p.setWorkingDirectory(remote);
        p.start(testPython(), QStringList{"-Xfrozen_modules=off", "-m", "debugpy", "--listen",
                                          QString("127.0.0.1:%1").arg(port), "app.py"} + args);
        waitFor([this] { return out.contains("tick"); }, 20000);
    }
    ~Remote() {
        p.kill();
        p.waitForFinished(3000);
    }
    // It is running, rather than only being there.
    bool goesOn() {
        const auto before = out.size();
        return p.state() == QProcess::Running && waitFor([&] { return out.size() > before; }, 5000);
    }
};

struct Seen {
    QStringList errors;
    QString out;
    int stops = 0, ends = 0;
    bool killed = false;
    QVector<DebugSession::StackFrame> frames;
    explicit Seen(DebugSession &s) {
        QObject::connect(&s, &DebugSession::errorOccurred, [this](const QString &m) { errors << m; });
        QObject::connect(&s, &DebugSession::output, [this](const QString &t, bool) { out += t; });
        QObject::connect(&s, &DebugSession::stopped,
                         [this](const QString &, const QString &, const auto &f) {
                             ++stops;
                             frames = f;
                         });
        QObject::connect(&s, &DebugSession::terminated, [this](int, bool k) {
            ++ends;
            killed = k;
        });
    }
};

QAction *runAction(const MainWindow &w) {
    for (QAction *a : w.findChildren<QAction *>())
        if (a->text().startsWith("&Run '")) return a;
    return w.findChild<QAction *>("start");
}

}  // namespace

TEST(attach_stops_in_local_files_and_lets_go) {
    Remote r;
    DebugSession s;
    Seen seen(s);
    s.setPython(testPython());
    // Twice: a program can be attached to again.
    for (int i = 1; i <= 2; ++i) {
        s.setBreakpoints(r.local + "/app.py", {4});
        CHECK(s.attachTo("127.0.0.1", r.port, r.local, r.remote));
        CHECK(waitFor([&] { return seen.stops == i; }));
        CHECK(!seen.frames.isEmpty() && seen.frames.first().path == r.local + "/app.py");
        CHECK(!seen.frames.isEmpty() && seen.frames.first().line == 4);
        // Let go of while it is paused.
        s.stop();
        CHECK(waitFor([&] { return seen.ends == i; }));
        CHECK(s.remoteEnd() == End::Detached);
        CHECK(!seen.killed);
        CHECK(r.goesOn());
    }
    // What it prints comes here too.
    s.setBreakpoints(r.local + "/app.py", QVector<int>{});
    seen.out.clear();
    CHECK(s.attachTo("127.0.0.1", r.port, r.local, r.remote));
    CHECK(waitFor([&] { return seen.out.contains("tick"); }));
    // It goes away without a word.
    r.p.kill();
    CHECK(waitFor([&] { return seen.ends == 3; }));
    CHECK(s.remoteEnd() == End::Lost || s.remoteEnd() == End::ProgramEnded);
    CHECK(!seen.killed);
    CHECK(seen.errors.isEmpty());
    for (const QString &e : seen.errors) std::fprintf(stderr, "%s\n", qPrintable(e));
}

TEST(attach_outlives_a_window_that_goes_while_paused) {
    Remote r;
    {
        DebugSession s;
        Seen seen(s);
        s.setPython(testPython());
        s.setBreakpoints(r.local + "/app.py", {4});
        CHECK(s.attachTo("127.0.0.1", r.port, r.local, r.remote));
        CHECK(waitFor([&] { return seen.stops == 1; }));
    }
    CHECK(r.goesOn());
}

TEST(attach_sees_the_program_end) {
    Remote r({}, "import time\nprint('tick', flush=True)\ntime.sleep(4)\n");
    DebugSession s;
    Seen seen(s);
    s.setPython(testPython());
    CHECK(s.attachTo("127.0.0.1", r.port, r.local, r.remote));
    CHECK(waitFor([&] { return seen.ends == 1; }));
    CHECK(s.remoteEnd() == End::ProgramEnded);
    CHECK(seen.errors.isEmpty());
}

TEST(attach_reaches_child_processes) {
    // Started once attached, or debugpy has nobody to tell.
    Remote r({"child.py"}, "import subprocess, sys, time\nprint('tick', flush=True)\ntime.sleep(3)\n"
                           "c = subprocess.Popen([sys.executable, sys.argv[1]])\nn = 0\n"
                           "while n < 400:\n    n += 1\n    print('tick', n, flush=True)\n"
                           "    time.sleep(0.05)\nc.kill()\n");
    DebugSession s;
    Seen seen(s);
    QPointer<DebugSession> child;
    QVector<DebugSession::StackFrame> at;
    QObject::connect(&s, &DebugSession::childStarted, [&](DebugSession *c) {
        child = c;
        QObject::connect(c, &DebugSession::stopped,
                         [&](const QString &, const QString &, const auto &f) { at = f; });
    });
    s.setPython(testPython());
    s.setBreakpoints(r.local + "/child.py", {3});
    CHECK(s.attachTo("127.0.0.1", r.port, r.local, r.remote));
    CHECK(waitFor([&] { return !at.isEmpty(); }));
    CHECK(!at.isEmpty() && at.first().path == r.local + "/child.py");
    s.setBreakpoints(r.local + "/child.py", QVector<int>{});
    if (child) child->resume();
    // Nobody here reads its stdout, so what it prints comes through debugpy.
    CHECK(waitFor([&] { return seen.out.contains("child 1"); }));
    s.stop();
    CHECK(waitFor([&] { return seen.ends == 1; }));
    CHECK(!seen.killed);
    CHECK(r.goesOn());
}

TEST(attach_says_why_not) {
    DebugSession s;
    Seen seen(s);
    s.setPython(testPython());
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost));
    const int port = server.serverPort();
    // Something else, which hangs up.
    QObject::connect(&server, &QTcpServer::newConnection, [&] { server.nextPendingConnection()->close(); });
    CHECK(s.attachTo("127.0.0.1", port, {}, {}));
    CHECK(waitFor([&] { return seen.ends == 1; }));
    CHECK(seen.errors.size() == 1 && seen.errors.first().contains("Is debugpy listening there?"));
    // Nothing at all.
    server.close();
    seen.errors.clear();
    CHECK(s.attachTo("127.0.0.1", port, {}, {}));
    CHECK(waitFor([&] { return seen.ends == 2; }));
    CHECK(seen.errors.size() == 1 && seen.errors.first().startsWith("could not attach to 127.0.0.1:"));
    for (const QString &e : seen.errors) std::fprintf(stderr, "    %s\n", qPrintable(e));
    CHECK(!seen.out.contains("Traceback"));
    CHECK(s.remoteEnd() == End::None);
    CHECK(!s.attachTo("", 0, {}, {}));
}

TEST(attach_addresses) {
    const auto split = [](const char *a) {
        QString h;
        int p = 0;
        return Project::splitAddress(a, &h, &p) ? QString("%1 %2").arg(h).arg(p) : QString();
    };
    CHECK(split("jump:5678") == "jump 5678");
    CHECK(split(" 10.0.0.5:5678 ") == "10.0.0.5 5678");
    CHECK(split("5678") == "127.0.0.1 5678" && split(":5678") == "127.0.0.1 5678");
    CHECK(split("[::1]:5678") == "::1 5678");
    for (const char *bad : {"", "jump", "jump:", "jump:0", "jump:99999", "::1:5678", "a b:5678", "http://jump:5678"})
        CHECK(split(bad).isEmpty());
}

TEST(attach_configuration_in_the_window) {
    Remote r;
    SettingsFile settings;
    settings.write(toolsJson(testPython()));
    {
        Project p;
        CHECK(p.open(r.local));
        Project::RunConfig c;
        c.name = "container";
        c.script = r.local + "/app.py";
        p.runConfigs = {c};
        p.currentRun = "container";
        RunConfigDialog d(p, QString());
        d.kindBox()->setCurrentIndex(2);
        CHECK(!d.addressField()->isHidden() && !d.remoteField()->isHidden());
        CHECK(d.argsField()->isHidden() && d.interpreterField()->parentWidget()->isHidden() && d.envField()->isHidden());
        CHECK(!d.validate());  // no address
        d.addressField()->setText("jump");
        emit d.addressField()->textEdited("jump");
        CHECK(!d.validate() && d.errorLabel()->text().contains("host:port"));
        d.addressField()->setText(QString("localhost:%1").arg(r.port));
        d.remoteField()->setText(r.remote);
        CHECK(d.validate());
        if (const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT"); !shot.isEmpty()) {
            d.show();
            pump(200);
            d.grab().save(shot + "-attach.png");
        }
        p.runConfigs = d.configs();
        CHECK(p.runConfigs.first().script.isEmpty());
        CHECK(p.save());
        Project again;
        CHECK(again.open(r.local));
        CHECK(again.runConfigs == p.runConfigs);
    }
    MainWindow w;
    w.show();
    CHECK(w.openProject(r.local));
    // There is nothing to Run: it runs.
    CHECK(!runAction(w)->isEnabled());
    acedqt::EditorWidget *ed = w.openPath(r.local + "/app.py");
    CHECK(ed != nullptr);
    if (!ed) return;
    w.toggleBreakpoint(ed, 3);
    w.startOrContinue();
    CHECK(waitFor([&] { return w.pausedSession() != nullptr; }));
    CHECK(ed->lineMarkerRows(acedqt::EditorWidget::LineMarker::ExecutionPoint) == std::vector<int>{3});
    const QString said = "disconnected; the program goes on";
    w.stopDebugging();
    CHECK(waitFor([&] { return !w.isRunning(); }));
    CHECK(w.runConsole()->toPlainText().contains(said));
    CHECK(r.goesOn());
    auto *args = w.findChild<QLineEdit *>("args");
    CHECK(args && args->isReadOnly());
}

TEST(attached_output_is_plain_and_its_paths_are_ours) {
    // As Python colours a traceback when it has a terminal.
    Remote r({}, "import os, time\nprint('tick', flush=True)\nwhile True:\n    time.sleep(0.2)\n"
                 "    print('  File \\x1b[35m\"' + os.path.abspath('app.py') + '\"\\x1b[0m, line '\n"
                 "          '\\x1b[35m2\\x1b[0m, in f', flush=True)\n");
    SettingsFile settings;
    settings.write(toolsJson(testPython()));
    Project p;
    CHECK(p.open(r.local));
    Project::RunConfig c;
    c.name = "there";
    c.attach = QString("127.0.0.1:%1").arg(r.port);
    c.remoteRoot = r.remote;
    p.runConfigs = {c};
    p.currentRun = c.name;
    CHECK(p.save());
    MainWindow w;
    w.show();
    CHECK(w.openProject(r.local));
    w.startOrContinue();
    const QString line = "  File \"" + QDir::toNativeSeparators(r.remote + "/app.py") + "\", line 2, in f";
    CHECK(waitFor([&] { return w.runConsole() && w.runConsole()->toPlainText().contains(line); }));
    auto *links = w.runConsole() ? w.runConsole()->document()->findChild<OutputLinks *>() : nullptr;
    CHECK(links != nullptr);
    if (links) {
        QTextCursor at = w.runConsole()->document()->find("line 2, in f");
        at.setPosition(at.selectionStart());
        w.runConsole()->setTextCursor(at);
        QString path;
        int row = -1;
        CHECK(links->linkAt(w.runConsole()->cursorRect(at).center(), &path, &row));
        CHECK(path == r.local + "/app.py" && row == 1);
    }
    w.stopDebugging();
    CHECK(waitFor([&] { return !w.isRunning(); }));
}
