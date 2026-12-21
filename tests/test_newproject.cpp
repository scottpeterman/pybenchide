// tests/test_newproject.cpp
//
// Phase 11: the setup steps and the files New Project writes, the interpreter
// finder against a made-up home folder, the picker, the dialog's checks, and
// the window end to end: New Project making a real venv in the Setup tab, the
// venv bar on a folder with requirements.txt, and a project that keeps its
// base interpreter as it is.
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QRegularExpression>
#include <QPushButton>
#include <QRadioButton>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "interpreterfinder.h"
#include "interpreterpicker.h"
#include "mainwindow.h"
#include "newprojectdialog.h"
#include "project.h"
#include "projectsetup.h"
#include "terminaltab.h"
#include "testutil.h"

using namespace projectsetup;

namespace {

QString readAll(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

void writeText(const QString &path, const QString &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text.toUtf8());
}

// An absolute interpreter the tests can make venvs from.
QString basePython() {
    const QString p = testPython();
    if (QFileInfo(p).isAbsolute()) return p;
    return QStandardPaths::findExecutable(p);
}

bool symlink(const QString &target, const QString &link) {
    QDir().mkpath(QFileInfo(link).absolutePath());
    return QFile::link(target, link);
}

QAction *action(MainWindow *w, const char *name) {
    return w->findChild<QAction *>(QString::fromUtf8(name));
}

MainWindow *makeWindow() {
    auto *w = new MainWindow();
    w->pythonField()->setText(testPython());
    w->resize(1280, 820);
    w->show();
    return w;
}

}  // namespace

// --- steps, names and files -------------------------------------------------

TEST(np_steps_make_a_venv_then_install_into_it) {
    Options o;
    o.folder = "/p/demo";
    o.baseInterpreter = "/usr/bin/python3.12";
    const QString vpy = venvPython("/p/demo", "venv");
    auto s = setupSteps(o, true, false);
    CHECK_EQ(s.size(), 2);
    CHECK(s.value(0) == QStringList({"/usr/bin/python3.12", "-m", "venv", "venv"}));
    CHECK(s.value(1) == QStringList({vpy, "-m", "pip", "install", "-r", "requirements.txt"}));
    // Nothing to install: just the venv.
    CHECK_EQ(setupSteps(o, false, false).size(), 1);
    // The project itself, when asked and there is a pyproject.toml.
    o.installProject = true;
    s = setupSteps(o, false, true);
    CHECK(s.value(1) == QStringList({vpy, "-m", "pip", "install", "-e", "."}));
    // Requirements unchecked: not installed even when the file is there.
    o.installRequirements = false;
    o.installProject = false;
    CHECK_EQ(setupSteps(o, true, true).size(), 1);
    // No interpreter given: the default one.
    o.baseInterpreter.clear();
    CHECK_EQ(setupSteps(o, false, false).value(0).value(0).toStdString(),
             defaultPython().toStdString());
}

TEST(np_steps_as_is_install_into_the_base_and_make_no_venv) {
    Options o;
    o.folder = "/p/demo";
    o.baseInterpreter = "/opt/py/bin/python3";
    o.createVenv = false;
    CHECK(setupSteps(o, false, false).isEmpty());
    const auto s = setupSteps(o, true, false);
    CHECK_EQ(s.size(), 1);
    CHECK(s.value(0) == QStringList({"/opt/py/bin/python3", "-m", "pip", "install", "-r",
                                     "requirements.txt"}));
}

TEST(np_steps_with_uv) {
    const QString uv = findOnPath("uv");
    if (uv.isEmpty()) return;  // uv is optional; nothing to check without it
    Options o;
    o.folder = "/p/demo";
    o.baseInterpreter = "/usr/bin/python3.12";
    o.useUv = true;
    const auto s = setupSteps(o, true, false);
    CHECK(s.value(0) == QStringList({uv, "venv", "--python", "/usr/bin/python3.12", "venv"}));
    CHECK(s.value(1) == QStringList({uv, "pip", "install", "--python", venvPython("/p/demo", "venv"),
                                     "-r", "requirements.txt"}));
}

TEST(np_names) {
    CHECK(isValidVenvName("venv"));
    CHECK(isValidVenvName(".venv"));
    CHECK(isValidVenvName("env-3.12_x"));
    CHECK(!isValidVenvName(""));
    CHECK(!isValidVenvName(".."));
    CHECK(!isValidVenvName("a/b"));
    CHECK(!isValidVenvName("my venv"));
    CHECK(isValidProjectName("demo"));
    CHECK(isValidProjectName("my project"));
    CHECK(!isValidProjectName("  "));
    CHECK(!isValidProjectName("a/b"));
    CHECK(!isValidProjectName("a\\b"));
}

TEST(np_skeleton_writes_main_gitignore_and_a_repository) {
    QTemporaryDir tmp;
    Options o;
    o.folder = tmp.filePath("demo");
    o.mainPy = true;
    o.gitInit = !findOnPath("git").isEmpty();
    QString err;
    CHECK(createSkeleton(o, &err));
    CHECK(err.isEmpty());
    const QString main = readAll(o.folder + "/main.py");
    CHECK(main.contains("Hello from demo"));
    CHECK(main.contains("if __name__ == \"__main__\":"));
    if (o.gitInit) {
        CHECK(QFileInfo::exists(o.folder + "/.git"));
        const QString gi = readAll(o.folder + "/.gitignore");
        CHECK(gi.contains("venv/\n"));
        CHECK(gi.contains("__pycache__/\n"));
        CHECK(gi.contains(".pybenchide/workspace.json\n"));
    }
    // Again: main.py is kept as it is, and .gitignore gains no duplicates.
    writeText(o.folder + "/main.py", "print('mine')\n");
    CHECK(createSkeleton(o, &err));
    CHECK_EQ(readAll(o.folder + "/main.py").toStdString(), std::string("print('mine')\n"));
    if (o.gitInit) CHECK_EQ(readAll(o.folder + "/.gitignore").count("venv/\n"), 2);  // .venv/ and venv/
}

TEST(np_gitignore_is_added_to_not_replaced) {
    if (findOnPath("git").isEmpty()) return;
    QTemporaryDir tmp;
    Options o;
    o.folder = tmp.filePath("old");
    o.gitInit = true;
    o.venvName = "env";
    writeText(o.folder + "/.gitignore", "secrets.txt\n__pycache__/");  // no final newline
    QString err;
    CHECK(createSkeleton(o, &err));
    const QString gi = readAll(o.folder + "/.gitignore");
    CHECK(gi.startsWith("secrets.txt\n__pycache__/\n"));
    CHECK_EQ(gi.count("__pycache__/"), 1);
    CHECK(gi.contains("\nenv/\n"));  // its own venv's name too
}

TEST(np_gitignore_keeps_crlf_line_endings) {
    if (findOnPath("git").isEmpty()) return;
    QTemporaryDir tmp;
    Options o;
    o.folder = tmp.filePath("win");
    o.gitInit = true;
    writeText(o.folder + "/.gitignore", "secrets.txt\r\n");
    QString err;
    CHECK(createSkeleton(o, &err));
    const QString gi = readAll(o.folder + "/.gitignore");
    CHECK(gi.startsWith("secrets.txt\r\n__pycache__/\r\n"));
    CHECK(!gi.contains(QRegularExpression("[^\\r]\\n")));  // every line CRLF
}

TEST(np_project_json_as_is_and_with_main) {
    QTemporaryDir tmp;
    Options o;
    o.folder = tmp.filePath("p");
    o.mainPy = true;
    o.createVenv = false;
    o.baseInterpreter = "/opt/py/bin/python3";
    QString err;
    CHECK(createSkeleton(o, &err));
    CHECK(writeProject(o, &err));
    Project p;
    CHECK(p.open(o.folder, &err));
    CHECK_EQ(p.interpreter.toStdString(), std::string("/opt/py/bin/python3"));
    CHECK_EQ(p.runConfigs.size(), 1);
    CHECK_EQ(p.currentRun.toStdString(), std::string("main"));
    // With a venv, no interpreter is written: the venv is found by name.
    o.createVenv = true;
    o.folder = tmp.filePath("q");
    CHECK(createSkeleton(o, &err));
    CHECK(writeProject(o, &err));
    Project q;
    CHECK(q.open(o.folder, &err));
    CHECK(q.interpreter.isEmpty());
}

// --- the finder and the picker ---------------------------------------------

namespace {
// A home folder with a pyenv version, a uv Python and a broken pyenv entry,
// a PATH folder with a python3 link, and a project with a venv in it.
struct FakeMachine {
    QTemporaryDir tmp;
    QString home, bin, project, venvPy, pyenvPy, brokenPy, uvPy, pathPy;
    QString target;  // the real interpreter the links point at
    bool ok = false;
    FakeMachine() {
        target = QFileInfo(basePython()).canonicalFilePath();
        if (target.isEmpty()) return;
        home = tmp.filePath("home");
        bin = tmp.filePath("bin");
        project = tmp.filePath("work/proj");
        pyenvPy = home + "/.pyenv/versions/3.99.0/bin/python3";
        uvPy = home + "/.local/share/uv/python/cpython-3.98-linux/bin/python3";
        pathPy = bin + "/python3";
        brokenPy = home + "/.pyenv/versions/0.0.1/bin/python3";
        ok = symlink(target, pyenvPy) && symlink(target, uvPy) && symlink(target, pathPy);
        writeText(brokenPy, "#!/bin/sh\nexit 3\n");
        QFile(brokenPy).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QDir().mkpath(project);
        QProcess p;
        p.setWorkingDirectory(project);
        p.start(target, {"-m", "venv", "--without-pip", "venv"});
        ok = ok && p.waitForFinished(60000) && p.exitCode() == 0;
        venvPy = venvPython(project, "venv");
    }
    InterpreterFinder::Roots roots() const {
        InterpreterFinder::Roots r;
        r.home = home;
        r.pathDirs = {bin};
        return r;
    }
};

const InterpreterFinder::Candidate *byPath(const QVector<InterpreterFinder::Candidate> &cs,
                                           const QString &path) {
    for (const auto &c : cs)
        if (c.path == QDir::cleanPath(path)) return &c;
    return nullptr;
}
}  // namespace

TEST(np_finder_lists_and_probes_what_is_there) {
#ifdef Q_OS_WIN
    return;  // the fake machine is laid out the Unix way
#endif
    FakeMachine m;
    CHECK(m.ok);
    if (!m.ok) return;
    const auto cs = InterpreterFinder::candidates(m.roots(), m.project);
    // The project's venv first.
    CHECK(!cs.isEmpty() && cs.first().path == QDir::cleanPath(m.venvPy));
    CHECK(!cs.isEmpty() && cs.first().kind == "venv");
    // The PATH link wins over its target, found later in /usr/bin: one file
    // is listed once.
    const auto *path = byPath(cs, m.pathPy);
    CHECK(path && path->kind == "PATH");
    int sameFile = 0;
    for (const auto &c : cs)
        if (c.kind != "venv" && QFileInfo(c.path).canonicalFilePath() == m.target) ++sameFile;
    CHECK_EQ(sameFile, 1);
    // So the pyenv and uv links to the same file are dropped too; the broken
    // one is its own file and stays.
    CHECK(byPath(cs, m.pyenvPy) == nullptr);
    const auto *broken = byPath(cs, m.brokenPy);
    CHECK(broken && broken->kind == "pyenv");

    InterpreterFinder f;
    bool done = false;
    QObject::connect(&f, &InterpreterFinder::finished, [&] { done = true; });
    f.scan(m.project, m.roots());
    CHECK(waitFor([&] { return done; }, 60000));
    const auto *venv = byPath(f.results(), m.venvPy);
    const auto *onPath = byPath(f.results(), m.pathPy);
    const auto *bad = byPath(f.results(), m.brokenPy);
    CHECK(venv && venv->ok && venv->version.startsWith("3."));
    CHECK(onPath && onPath->ok && onPath->version == (venv ? venv->version : QString()));
    CHECK(bad && bad->probed && !bad->ok);
    if (bad) CHECK(InterpreterFinder::label(*bad).startsWith("?"));
}

TEST(np_finder_keeps_a_pyenv_python_that_is_its_own_file) {
#ifdef Q_OS_WIN
    return;
#endif
    QTemporaryDir tmp;
    const QString py = tmp.filePath("home/.pyenv/versions/3.97.0/bin/python3");
    writeText(py, "#!/bin/sh\necho 3.97.0\necho /fake/python3\n");
    QFile(py).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    InterpreterFinder::Roots r;
    r.home = tmp.filePath("home");
    InterpreterFinder f;
    bool done = false;
    QObject::connect(&f, &InterpreterFinder::finished, [&] { done = true; });
    f.scan(QString(), r);
    CHECK(waitFor([&] { return done; }, 60000));
    const auto *c = byPath(f.results(), py);
    CHECK(c && c->kind == "pyenv" && c->ok);
    if (c) {
        CHECK_EQ(c->version.toStdString(), std::string("3.97.0"));
        CHECK_EQ(c->executable.toStdString(), std::string("/fake/python3"));
        CHECK(InterpreterFinder::label(*c).contains("(pyenv)"));
    }
}

TEST(np_picker_fills_its_menu_and_the_field) {
#ifdef Q_OS_WIN
    return;
#endif
    FakeMachine m;
    if (!m.ok) { CHECK(false); return; }
    InterpreterPicker::setRoots(m.roots());
    QWidget host;
    auto *field = new QLineEdit(&host);
    auto *pick = new InterpreterPicker(field, [&] { return m.project; }, &host);
    QString picked;
    QObject::connect(pick, &InterpreterPicker::picked, [&](const QString &p) { picked = p; });
    pick->refresh();
    CHECK(waitFor([] { return !InterpreterPicker::finder()->isScanning(); }, 60000));
    QAction *venv = nullptr;
    for (QAction *a : pick->pickerMenu()->actions())
        if (a->data().toString() == QDir::cleanPath(m.venvPy)) venv = a;
    CHECK(venv != nullptr);
    if (venv) {
        CHECK(venv->text().contains("(venv)"));
        venv->trigger();
        CHECK_EQ(field->text().toStdString(), QDir::cleanPath(m.venvPy).toStdString());
        CHECK_EQ(picked.toStdString(), QDir::cleanPath(m.venvPy).toStdString());
    }
    CHECK(pick->pickerMenu()->findChild<QAction *>("interpreterPickerRescan") ||
          !pick->pickerMenu()->actions().isEmpty());
    InterpreterPicker::setRoots({});
}

// --- the dialog -------------------------------------------------------------

TEST(np_dialog_checks_its_fields) {
    QTemporaryDir tmp;
    QDir(tmp.path()).mkpath("taken");
    writeText(tmp.filePath("taken/requirements.txt"), "# none\n");
    NewProjectDialog d(NewProjectDialog::Mode::NewProject, tmp.path());
    CHECK_EQ(d.nameEdit()->text().toStdString(), std::string("untitled"));
    CHECK(d.createButton()->isEnabled());
    CHECK(d.folderNote()->text().startsWith("Creates"));
    // Requirements is offered only for a folder that has the file.
    CHECK(!d.requirementsBox()->isVisibleTo(&d));
    d.nameEdit()->setText("a/b");
    CHECK(!d.createButton()->isEnabled());
    d.nameEdit()->setText("taken");
    CHECK(d.createButton()->isEnabled());
    CHECK(d.folderNote()->text().contains("exists"));
    CHECK(d.requirementsBox()->isVisibleTo(&d));
    d.venvNameEdit()->setText("bad name");
    CHECK(!d.createButton()->isEnabled());
    d.venvNameEdit()->setText(".venv");
    d.locationEdit()->setText(tmp.filePath("nowhere"));
    CHECK(!d.createButton()->isEnabled());
    d.locationEdit()->setText(tmp.path());
    CHECK(d.createButton()->isEnabled());
    d.asIsRadio()->setChecked(true);
    CHECK(!d.venvNameEdit()->isEnabled());
    const Options o = d.options();
    CHECK(!o.createVenv);
    CHECK_EQ(o.folder.toStdString(), QDir::cleanPath(tmp.filePath("taken")).toStdString());
    CHECK(o.installRequirements);
    CHECK(o.mainPy);

    NewProjectDialog v(NewProjectDialog::Mode::CreateVenv, tmp.filePath("taken"));
    CHECK(!v.asIsRadio()->isVisibleTo(&v));
    CHECK(!v.gitBox()->isVisibleTo(&v));
    CHECK(!v.mainBox()->isVisibleTo(&v));
    CHECK(v.requirementsBox()->isVisibleTo(&v));
    CHECK(v.options().createVenv);
    CHECK(!v.options().mainPy);
}

// --- the window -------------------------------------------------------------

TEST(np_window_new_project_opens_it_and_makes_its_venv) {
    const QString base = basePython();
    if (base.isEmpty()) { CHECK(false); return; }
    QTemporaryDir tmp;
    auto *w = makeWindow();
    w->setNewProjectDialogHandler([&](NewProjectDialog *d) {
        d->locationEdit()->setText(tmp.path());
        d->nameEdit()->setText("demo");
        d->interpreterEdit()->setText(base);
        d->uvBox()->setChecked(false);
        return d->createButton()->isEnabled();
    });
    int setupCode = -99;
    QObject::connect(w, &MainWindow::projectSetupFinished, [&](int c) { setupCode = c; });
    action(w, "newProject")->trigger();
    const QString root = DebugSession::normalizePath(tmp.filePath("demo"));
    CHECK(w->project() != nullptr);
    if (!w->project()) { delete w; return; }
    CHECK_EQ(w->project()->root().toStdString(), root.toStdString());
    CHECK(w->editorForPath(root + "/main.py") != nullptr);
    CHECK_EQ(w->runConfigBox()->currentText().toStdString(), std::string("main"));
    CHECK(w->setupTerminal() != nullptr);
    // A real venv, with pip: a few seconds.
    CHECK(waitFor([&] { return setupCode != -99; }, 180000));
    CHECK_EQ(setupCode, 0);
    CHECK(QFileInfo::exists(venvPython(root, "venv")));
    CHECK(!w->project()->detectedPython().isEmpty());
    CHECK(!w->projectNeedsVenv());
    if (w->setupTerminal()) CHECK(waitFor([&] {
        return w->setupTerminal()->text().contains("setup done");
    }, 5000));
    // It runs, under the venv.
    action(w, "run")->trigger();
    CHECK(waitFor([&] { return !w->isRunning() && w->runConsole() &&
                               w->runConsole()->toPlainText().contains("Hello from demo"); },
                  30000));
    delete w;
}

TEST(np_window_venv_bar_offers_a_venv_and_makes_it) {
    const QString base = basePython();
    if (base.isEmpty()) { CHECK(false); return; }
    QTemporaryDir tmp;
    const QString root = DebugSession::normalizePath(tmp.path());
    writeText(root + "/requirements.txt", "# nothing to install yet\n");
    writeText(root + "/app.py", "print('app')\n");
    auto *w = makeWindow();
    CHECK(w->openProject(root));
    CHECK(w->projectNeedsVenv());
    CHECK(w->venvBar() && !w->venvBar()->isHidden());
    // Dismiss hides it for this project, for the session.
    w->venvBar()->findChild<QPushButton *>("venvBarDismiss")->click();
    CHECK(w->venvBar()->isHidden());
    CHECK(action(w, "createVenv")->isEnabled());

    w->setNewProjectDialogHandler([&](NewProjectDialog *d) {
        CHECK(d->mode() == NewProjectDialog::Mode::CreateVenv);
        CHECK(d->requirementsBox()->isVisibleTo(d));
        d->interpreterEdit()->setText(base);
        d->venvNameEdit()->setText(".venv");
        d->uvBox()->setChecked(false);
        return true;
    });
    int setupCode = -99;
    QObject::connect(w, &MainWindow::projectSetupFinished, [&](int c) { setupCode = c; });
    action(w, "createVenv")->trigger();
    CHECK(waitFor([&] { return setupCode != -99; }, 180000));
    CHECK_EQ(setupCode, 0);
    CHECK(QFileInfo::exists(venvPython(root, ".venv")));
    CHECK(!w->projectNeedsVenv());
    CHECK(w->venvBar()->isHidden());
    if (w->setupTerminal()) {
        // Unwrapped: a long command line (a venv path on Windows) wraps in
        // the terminal, and text() gives the screen's rows.
        QString text = w->setupTerminal()->text();
        text.remove(QLatin1Char('\n')).remove(QLatin1Char('\r'));
        CHECK(text.contains("-m venv .venv"));
        CHECK(text.contains("pip install -r requirements.txt"));
        CHECK(text.contains("setup done"));
    }
    delete w;
}

TEST(np_window_a_failing_step_stops_the_setup) {
    QTemporaryDir tmp;
    const QString root = DebugSession::normalizePath(tmp.path());
    auto *w = makeWindow();
    CHECK(w->openProject(root));
    int setupCode = -99;
    QObject::connect(w, &MainWindow::projectSetupFinished, [&](int c) { setupCode = c; });
    Options o;
    o.folder = root;
    o.baseInterpreter = basePython();
    o.createVenv = false;
    // pip install -r of a file that is not there: pip fails, the runner
    // reports its exit code and stops.
    writeText(root + "/requirements.txt", "# x\n");
    o.installRequirements = true;
    CHECK(w->startProjectSetup(o));
    QFile::remove(root + "/requirements.txt");
    CHECK(waitFor([&] { return setupCode != -99; }, 120000));
    CHECK(setupCode != 0);
    if (w->setupTerminal())
        CHECK(waitFor([&] { return w->setupTerminal()->text().contains("setup stopped"); }, 5000));
    delete w;
}

TEST(np_window_as_is_project_keeps_its_interpreter) {
    const QString base = basePython();
    if (base.isEmpty()) { CHECK(false); return; }
    QTemporaryDir tmp;
    auto *w = makeWindow();
    w->setNewProjectDialogHandler([&](NewProjectDialog *d) {
        d->locationEdit()->setText(tmp.path());
        d->nameEdit()->setText("plain");
        d->interpreterEdit()->setText(base);
        d->asIsRadio()->setChecked(true);
        d->gitBox()->setChecked(false);
        return true;
    });
    action(w, "newProject")->trigger();
    CHECK(w->project() != nullptr);
    if (!w->project()) { delete w; return; }
    CHECK_EQ(w->project()->interpreter.toStdString(), base.toStdString());
    CHECK_EQ(w->pythonField()->text().toStdString(), base.toStdString());
    CHECK(w->setupTerminal() == nullptr);  // nothing to set up
    CHECK(!QFileInfo::exists(tmp.filePath("plain/.git")));
    CHECK(!QFileInfo::exists(tmp.filePath("plain/venv")));
    delete w;
}

// PYBENCHIDE_SHOT=/tmp/shot: -newproject.png (the dialog over an existing
// folder with requirements.txt), -venvbar.png (the window with the bar), and
// -picker.png (the picker's menu, under Xvfb). No-op without the variable.
TEST(np_screenshots) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    QTemporaryDir tmp;
    writeText(tmp.filePath("webtool/requirements.txt"), "# none\n");
    writeText(tmp.filePath("webtool/pyproject.toml"), "[project]\nname='webtool'\n");
    {
        NewProjectDialog d(NewProjectDialog::Mode::NewProject, tmp.path());
        d.nameEdit()->setText("webtool");
        d.interpreterEdit()->setText(basePython());
        d.show();
        pump(800);  // the interpreter check
        d.grab().save(shot + "-newproject.png");
        d.picker()->refresh();
        waitFor([] { return !InterpreterPicker::finder()->isScanning(); }, 60000);
        d.picker()->pickerMenu()->popup(d.picker()->mapToGlobal(QPoint(0, d.picker()->height())));
        pump(400);
        d.picker()->pickerMenu()->grab().save(shot + "-picker.png");
        d.picker()->pickerMenu()->hide();
    }
    auto *w = makeWindow();
    w->openProject(tmp.filePath("webtool"));
    pump(300);
    w->grab().save(shot + "-venvbar.png");
    delete w;
}

// A process that closes the terminal before it exits: the pty reaches its end
// while the process is still there. Its exit code must still be the one it
// exits with, not 0 (anytermqt reaped it once, without waiting).
TEST(np_terminal_reports_the_exit_code_of_a_process_that_closes_the_pty_first) {
#ifdef Q_OS_WIN
    return;
#endif
    TerminalTab t;
    int code = -1;
    bool done = false;
    QObject::connect(&t, &TerminalTab::finished, [&](int c) {
        code = c;
        done = true;
    });
    QString err;
    CHECK(t.start("/bin/sh", {"-c", "exec >&- 2>&- <&-; sleep 0.5; exit 3"}, {}, QDir::tempPath(),
                  &err));
    CHECK(waitFor([&] { return done; }, 10000));
    CHECK_EQ(code, 3);
}
