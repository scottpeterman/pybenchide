// tests/test_panel.cpp
//
// The bottom panel: the Console tab, terminal tabs on anytermqt, and scripts
// run in a terminal through debugpy's runInTerminal. Terminals run /bin/sh,
// so what is typed and what comes back is the same on every machine.
#include <cstdio>

#include <QAction>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <ostream>

#include "mainwindow.h"
#include "terminaltab.h"
#include "testutil.h"

// For CHECK_EQ on QStrings: found by argument-dependent lookup.
inline std::ostream &operator<<(std::ostream &o, const QString &s) {
    return o << s.toStdString();
}

namespace {

MainWindow *makeWindow() {
    qputenv("SHELL", "/bin/sh");
    auto *w = new MainWindow();
    w->pythonField()->setText(testPython());
    w->resize(1280, 820);
    w->show();
    return w;
}

QAction *action(MainWindow *w, const char *name) {
    return w->findChild<QAction *>(QString::fromUtf8(name));
}

void finish(MainWindow *w) {
    w->stopDebugging();
    waitFor([&] { return !w->isRunning(); }, 10000);
    delete w;
}

bool shows(TerminalTab *t, const QString &text, int ms = 10000) {
    return waitFor([&] { return t->text().contains(text); }, ms);
}

// The shell is %ComSpec% (cmd.exe) on Windows and $SHELL (/bin/sh here)
// elsewhere, so what a test types depends on the platform. Each command's
// output is computed by the shell, so the echo of what was typed never
// matches it.
#ifdef Q_OS_WIN
const QByteArray kPrintDir = "echo at:%CD%\r";
const QByteArray kReady = "echo ready-%OS%\r";
const QString kReadyShown = QStringLiteral("ready-Windows_NT");
const QByteArray kPrintMark = "echo mark-%PYBENCHIDE_VENV_MARK%\r";
#else
const QByteArray kPrintDir = "echo at:$(pwd)\r";
const QByteArray kReady = "echo ready-$((1+1))\r";
const QString kReadyShown = QStringLiteral("ready-2");
const QByteArray kPrintMark = "echo mark-$PYBENCHIDE_VENV_MARK\r";
#endif

// "at:<dir>" from kPrintDir. On Windows by the folder's own name, matched
// without case: a runner's temporary folder is under an 8.3 short name
// (RUNNER~1), and %CD% and Qt need not agree on which form to show.
bool showsDir(TerminalTab *t, const QString &dir) {
#ifdef Q_OS_WIN
    const QRegularExpression re(
        QStringLiteral("at:[^\\r\\n]*\\\\") + QRegularExpression::escape(QDir(dir).dirName()),
        QRegularExpression::CaseInsensitiveOption);
    return waitFor([&] { return re.match(t->text()).hasMatch(); }, 10000);
#else
    return shows(t, "at:" + QDir(dir).canonicalPath());
#endif
}

QString writeFile(const QString &path, const QByteArray &data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(data);
    return path;
}

}  // namespace

TEST(messages_is_the_first_tab_and_cannot_be_closed) {
    auto *w = makeWindow();
    QTabWidget *p = w->bottomPanel();
    // Messages, then Problems; neither closes.
    CHECK_EQ(p->count(), 2);
    CHECK(p->widget(0) == static_cast<QWidget *>(w->consoleView()));
    CHECK_EQ(p->tabText(0), QStringLiteral("Messages"));
    CHECK(p->widget(1) == static_cast<QWidget *>(w->problemsView()));
    CHECK(p->tabBar()->tabButton(0, QTabBar::RightSide) == nullptr);
    CHECK(p->tabBar()->tabButton(1, QTabBar::RightSide) == nullptr);
    Q_EMIT p->tabCloseRequested(0);
    Q_EMIT p->tabCloseRequested(1);
    CHECK_EQ(p->count(), 2);
    finish(w);
}

TEST(a_new_terminal_starts_in_the_project_root) {
    QTemporaryDir root;
    auto *w = makeWindow();
    CHECK(w->openProject(root.path()));
    TerminalTab *t = w->newTerminal();
    if (!t) { CHECK(false); finish(w); return; }
    CHECK_EQ(w->bottomPanel()->currentWidget(), static_cast<QWidget *>(t));
    CHECK_EQ(w->bottomPanel()->tabText(w->bottomPanel()->currentIndex()),
             QStringLiteral("Terminal 1"));
    t->send(kPrintDir);
    CHECK(showsDir(t, root.path()));
    // The app's own working directory is put back.
    CHECK(QDir::currentPath() != QDir(root.path()).canonicalPath());
    TerminalTab *t2 = w->newTerminal();
    CHECK(t2 != nullptr);
    CHECK_EQ(w->terminals().size(), 2);
    CHECK_EQ(w->bottomPanel()->tabText(w->bottomPanel()->indexOf(t2)),
             QStringLiteral("Terminal 2"));
    finish(w);
}

TEST(a_terminal_without_a_project_starts_in_the_home_folder) {
    auto *w = makeWindow();
    TerminalTab *t = w->newTerminal();
    if (!t) { CHECK(false); finish(w); return; }
    t->send(kPrintDir);
    CHECK(showsDir(t, QDir::homePath()));
    finish(w);
}

TEST(a_terminal_activates_the_project_venv) {
    QTemporaryDir root;
    // Enough of a venv to be found and activated: pyvenv.cfg, a python, and
    // an activate script that leaves a mark.
    writeFile(root.filePath(".venv/pyvenv.cfg"), "home = /usr/bin\n");
#ifdef Q_OS_WIN
    // cmd runs Scripts\activate.bat. A copy, not QFile::link: on Windows that
    // makes a .lnk shortcut, which is not a python.exe.
    writeFile(root.filePath(".venv/Scripts/activate.bat"), "@set PYBENCHIDE_VENV_MARK=yes\r\n");
    CHECK(QFile::copy(QStandardPaths::findExecutable(testPython()), root.filePath(".venv/Scripts/python.exe")));
#else
    writeFile(root.filePath(".venv/bin/activate"), "PYBENCHIDE_VENV_MARK=yes; export PYBENCHIDE_VENV_MARK\n");
    CHECK(QFile::link(QStandardPaths::findExecutable(testPython()), root.filePath(".venv/bin/python")));
#endif
    auto *w = makeWindow();
    w->pythonField()->clear();  // the project's venv is the default
    CHECK(w->openProject(root.path()));
    TerminalTab *t = w->newTerminal();
    if (!t) { CHECK(false); finish(w); return; }
    t->send(kPrintMark);
    if (!shows(t, "mark-yes")) {
        CHECK(false);
        std::fprintf(stderr, "%s\n", qUtf8Printable(t->text()));
    }
    finish(w);
}

TEST(activation_commands_suit_the_shell) {
    CHECK_EQ(TerminalTab::activationCommand("/bin/zsh", "/p/.venv"),
             QStringLiteral(". '/p/.venv/bin/activate'"));
    CHECK_EQ(TerminalTab::activationCommand("/usr/local/bin/fish", "/p/.venv"),
             QStringLiteral("source '/p/.venv/bin/activate.fish'"));
    CHECK_EQ(TerminalTab::activationCommand("/bin/bash", "/it's/.venv"),
             QStringLiteral(". '/it'\\''s/.venv/bin/activate'"));
    CHECK(TerminalTab::activationCommand("/bin/bash", QString()).isEmpty());
    QTemporaryDir root;
    writeFile(root.filePath("v/pyvenv.cfg"), "");
    CHECK_EQ(TerminalTab::venvForPython(root.filePath("v/bin/python")),
             QDir(root.filePath("v")).absolutePath());
    CHECK(TerminalTab::venvForPython("/usr/bin/python3").isEmpty());
}

TEST(an_exited_shell_keeps_its_tab_with_the_exit_code) {
    auto *w = makeWindow();
    TerminalTab *t = w->newTerminal();
    if (!t) { CHECK(false); finish(w); return; }
    // The shell has to be reading before "exit 3" is typed: on a macOS runner
    // the login shell was still starting, and the tab saw exit code 0. The
    // marker is computed so that only the shell's output matches, not the
    // echo of what was typed.
    t->send(kReady);
    CHECK(shows(t, kReadyShown));
    t->send("exit 3\r");
    CHECK(waitFor([&] { return t->hasExited(); }, 10000));
    const int i = w->bottomPanel()->indexOf(t);
    CHECK(i > 0);
#ifdef Q_OS_MACOS
    // KNOWN anytermqt BUG, not checked here until it is fixed there: its
    // UnixPtySession::collectExit() reaps with waitpid(WNOHANG) the moment the
    // pty reads EOF, ignores a reap that finds no child yet, and reports the
    // untouched status 0. On macOS the EOF can come first, so the tab says
    // "exited 0" for an "exit 3" (seen on the macos-15 runner, intermittently).
    // The tab still has to report that the shell exited and keep its place.
    if (t->exitCode() != 3)
        std::fprintf(stderr, "    note: exit code %d, not 3 (anytermqt reap race on macOS)\n",
                     t->exitCode());
    CHECK(shows(t, "[process exited with code "));
    CHECK(w->bottomPanel()->tabText(i).contains("exited "));
#else
    CHECK_EQ(t->exitCode(), 3);
    CHECK(shows(t, "[process exited with code 3]"));
    CHECK(w->bottomPanel()->tabText(i).contains("exited 3"));
#endif
    finish(w);
}

TEST(closing_a_terminal_tab_removes_it) {
    auto *w = makeWindow();
    TerminalTab *t = w->newTerminal();
    if (!t) { CHECK(false); finish(w); return; }
    QPointer<TerminalTab> guard(t);
    Q_EMIT w->bottomPanel()->tabCloseRequested(w->bottomPanel()->indexOf(t));
    CHECK_EQ(w->bottomPanel()->count(), 2);  // Messages and Problems
    // deleteLater() is only honoured from an event loop; the tests have none.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(guard.isNull());
    finish(w);
}

TEST(run_in_terminal_gives_the_script_stdin) {
    QTemporaryDir dir;
    const QString script = dir.filePath("ask.py");
    QFile::copy(fixture("ask.py"), script);
    auto *w = makeWindow();
    action(w, "runInTerminal")->setChecked(true);
    if (!w->openPath(script)) { CHECK(false); finish(w); return; }
    for (int run = 0; run < 2; ++run) {
        const QString who = run ? QStringLiteral("again") : QStringLiteral("pybenchide");
        const QPointer<TerminalTab> previous = w->runTerminal();
        action(w, "start")->trigger();
        // A new tab each run, in the old one's place: the old one still shows
        // its own "name?".
        CHECK(waitFor([&] {
            TerminalTab *r = w->runTerminal();
            return r && r != previous && r->text().contains("name?");
        }, 30000));
        QPointer<TerminalTab> t = w->runTerminal();
        if (!t || t == previous) break;
        CHECK_EQ(w->bottomPanel()->tabText(w->bottomPanel()->indexOf(t)).left(6),
                 QStringLiteral("ask.py"));
        t->send(who.toUtf8() + "\r");
        CHECK(shows(t, "hello " + who));
        CHECK(previous.isNull() || w->bottomPanel()->indexOf(previous) < 0);
        CHECK(waitFor([&] { return !w->isRunning(); }, 20000));
        // Shown in the terminal, not echoed into the run's tab as well.
        CHECK(!w->runConsole()->toPlainText().contains("hello " + who));
        CHECK(w->runConsole()->toPlainText().contains("exited with code 0"));
        // The next run reuses the tab.
        CHECK_EQ(w->terminals().size(), 1);
    }
    action(w, "runInTerminal")->setChecked(false);  // not left on for later cases
    finish(w);
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-panel.png and -panel-dark.png: a
// project with a terminal tab in front, in both appearances.
TEST(panel_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    QTemporaryDir root;
    QFile::copy(fixture("sample.py"), root.filePath("sample.py"));
    auto *w = makeWindow();
    CHECK(w->openProject(root.path()));
    w->openPath(root.filePath("sample.py"));
    TerminalTab *t = w->newTerminal();
    if (!t) { CHECK(false); finish(w); return; }
    t->send("ls -la; printf '\\033[32mgreen\\033[0m \\033[33myellow\\033[0m \\033[1mbold\\033[0m\\n'\r");
    shows(t, "yellow ");
    pump(300);
    w->setAppearance(appearance::Mode::Light);
    pump(300);
    w->grab().save(shot + "-panel.png");
    w->setAppearance(appearance::Mode::Dark);
    pump(300);
    w->grab().save(shot + "-panel-dark.png");
    w->setAppearance(appearance::Mode::System);
    finish(w);
}

// Stop on a run in a terminal: the tab says so, rather than showing the exit
// status debugpy's SIGKILL leaves (247), which read like a crash.
TEST(stopping_a_terminal_run_labels_the_tab_stopped) {
    QTemporaryDir dir;
    const QString script = dir.filePath("ask.py");
    QFile::copy(fixture("ask.py"), script);
    auto *w = makeWindow();
    action(w, "runInTerminal")->setChecked(true);
    if (!w->openPath(script)) { CHECK(false); finish(w); return; }
    action(w, "start")->trigger();
    CHECK(waitFor([&] { TerminalTab *t = w->runTerminal(); return t && t->text().contains("name?"); },
                  30000));
    QPointer<TerminalTab> t = w->runTerminal();
    w->stopDebugging();
    CHECK(waitFor([&] { return !w->isRunning(); }, 10000));
    CHECK(waitFor([&] {
        return t && w->bottomPanel()->tabText(w->bottomPanel()->indexOf(t)).endsWith("(stopped)");
    }, 10000));
    CHECK(!dumpOnFail(w->runConsole()->toPlainText().contains("Traceback"), "run console",
                      w->runConsole()->toPlainText()));
    action(w, "runInTerminal")->setChecked(false);
    finish(w);
}
