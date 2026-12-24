// tests/test_project.cpp
//
// Projects: the .pybenchide/ folder and what it keeps, the project tree
// (ported from anyfileqt's navtree cases, plus files and exclusions), the
// recent lists, and the window opening, restoring and debugging in a project.
#include <QAction>
#include <QApplication>
#include <QStyleHints>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QKeyEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "appearance.h"
#include "fsutil.h"
#include "mainwindow.h"
#include "project.h"
#include "projecttree.h"
#include "recents.h"
#include "testutil.h"

#include <ostream>

// For CHECK_EQ's failure message. Found by ADL: QString is in the global
// namespace.
inline std::ostream &operator<<(std::ostream &os, const QString &s) {
    return os << '"' << s.toStdString() << '"';
}
inline std::ostream &operator<<(std::ostream &os, const QStringList &l) {
    os << '[';
    for (int i = 0; i < l.size(); ++i) os << (i ? ", " : "") << l.at(i);
    return os << ']';
}

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;

namespace {

void put(const QString &path, const QByteArray &data = "x = 1\n") {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(data);
}

QByteArray slurp(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// A canonical temp root, so it compares equal to the paths the window uses
// (on macOS /var is /private/var).
QString rootOf(const QTemporaryDir &t) { return QFileInfo(t.path()).canonicalFilePath(); }

QAction *action(QObject *w, const char *name) {
    return w->findChild<QAction *>(QString::fromUtf8(name));
}

}  // namespace

TEST(natural_compare_orders_numbers_by_value) {
    CHECK(fsutil::naturalCompare("file2", "file10") < 0);
    CHECK(fsutil::naturalCompare("File1", "file2") < 0);
    CHECK(fsutil::naturalCompare("a01", "a1") > 0);
    CHECK_EQ(fsutil::naturalCompare("same", "same"), 0);
}

// --- .pybenchide/ -------------------------------------------------------------

TEST(project_first_open_creates_its_settings_folder) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    Project p;
    QString err;
    CHECK(p.open(r, &err));
    CHECK_EQ(p.root(), r);
    CHECK(QFileInfo(r + "/.pybenchide/project.json").isFile());
    CHECK(QFileInfo(r + "/.pybenchide/workspace.json").isFile());
    CHECK(slurp(r + "/.pybenchide/.gitignore").contains("workspace.json"));
    const QJsonObject o = QJsonDocument::fromJson(slurp(r + "/.pybenchide/project.json")).object();
    CHECK(o.contains("interpreter"));
    CHECK(o.value("exclude").toArray().contains(QJsonValue(".git")));
    CHECK(p.warnings().isEmpty());
}

TEST(project_round_trips_its_settings_with_relative_paths) {
    QTemporaryDir t, outside;
    const QString r = rootOf(t);
    put(r + "/pkg/a.py");
    put(rootOf(outside) + "/b.py");
    {
        Project p;
        p.open(r);
        p.interpreter = ".venv/bin/python";
        p.args = "--host 10.0.0.1 -v";
        p.watches = {"len(items)", "data['n']"};
        p.openFiles = {{r + "/pkg/a.py", 4, 2}, {rootOf(outside) + "/b.py", 0, 0}};
        p.currentFile = r + "/pkg/a.py";
        p.expanded = {r + "/pkg"};
        CHECK(p.save());
    }
    const QByteArray ws = slurp(r + "/.pybenchide/workspace.json");
    CHECK(ws.contains("\"pkg/a.py\""));       // inside: relative
    CHECK(ws.contains(rootOf(outside).toUtf8()));  // outside: absolute
    CHECK(!ws.contains("breakpoint"));

    Project q;
    q.open(r);
    CHECK_EQ(q.interpreter, QString(".venv/bin/python"));
    CHECK_EQ(q.args, QString("--host 10.0.0.1 -v"));
    CHECK_EQ(q.watches, (QStringList{"len(items)", "data['n']"}));
    CHECK_EQ(q.openFiles.size(), 2);
    CHECK(q.openFiles.value(0) == (Project::OpenFile{r + "/pkg/a.py", 4, 2}));
    CHECK_EQ(q.openFiles.value(1).path, rootOf(outside) + "/b.py");
    CHECK_EQ(q.currentFile, r + "/pkg/a.py");
    CHECK_EQ(q.expanded, QStringList{r + "/pkg"});
    // A relative interpreter path is the project's to resolve.
    CHECK_EQ(q.effectivePython(), r + "/.venv/bin/python");
}

TEST(project_leaves_a_broken_settings_file_alone) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/.pybenchide/project.json", "{ \"interpreter\": \"python3\", }");
    Project p;
    CHECK(p.open(r));
    CHECK_EQ(p.warnings().size(), 1);
    p.args = "changed";
    p.save();
    CHECK_EQ(QString::fromUtf8(slurp(r + "/.pybenchide/project.json")),
             QString("{ \"interpreter\": \"python3\", }"));
    CHECK(QFileInfo(r + "/.pybenchide/workspace.json").isFile());  // the other still works
}

TEST(project_finds_a_venv_in_its_root) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    Project p;
    p.open(r);
    CHECK(p.detectedPython().isEmpty());
#ifdef Q_OS_WIN
    const QString py = r + "/venv/Scripts/python.exe";
#else
    const QString py = r + "/venv/bin/python";
#endif
    put(py, "#!/bin/sh\n");
    QFile(py).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    CHECK_EQ(p.detectedPython(), py);
    CHECK_EQ(p.effectivePython(), py);
    p.interpreter = "python3.12";  // a name on PATH wins, untouched
    CHECK_EQ(p.effectivePython(), QString("python3.12"));
}

// --- the tree -----------------------------------------------------------------

TEST(tree_lists_folders_first_naturally_and_skips_exclusions) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    QDir().mkpath(r + "/dir10");
    QDir().mkpath(r + "/dir2");
    QDir().mkpath(r + "/__pycache__");
    QDir().mkpath(r + "/.git");
    put(r + "/main.py");
    put(r + "/main.pyc");
    put(r + "/.env");
    put(r + "/file10.txt");
    put(r + "/file2.txt");
    ProjectTree tree;
    tree.setRoot(r, Project::defaultExcludes());
    QTreeWidgetItem *top = tree.itemForPath(r);
    CHECK(top != nullptr);
    CHECK(waitFor([&] { return tree.childNames(top).size() == 6; }));
    CHECK_EQ(tree.childNames(top),
             (QStringList{"dir2", "dir10", ".env", "file2.txt", "file10.txt", "main.py"}));
    CHECK(waitFor([&] { return tree.isIdle(); }));
    // Empty folders lose their arrow once the look-ahead is back.
    CHECK_EQ(tree.itemForPath(r + "/dir2")->childCount(), 0);
}

TEST(tree_a_folder_holding_only_excluded_entries_has_no_arrow) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/__pycache__/m.cpython-312.pyc");
    put(r + "/pkg2/m.py");
    ProjectTree tree;
    tree.setRoot(r, Project::defaultExcludes());
    CHECK(waitFor([&] { return tree.isIdle() && tree.itemForPath(r + "/pkg"); }));
    CHECK_EQ(tree.itemForPath(r + "/pkg")->childCount(), 0);
    CHECK(tree.itemForPath(r + "/pkg2")->childCount() > 0);
}

TEST(tree_reveal_expands_down_to_a_file) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a/b/c/deep.py");
    QDir().mkpath(r + "/z");
    ProjectTree tree;
    tree.setRoot(r, Project::defaultExcludes());
    tree.revealPath(r + "/a/b/c/deep.py");
    CHECK(waitFor([&] { return tree.currentPath() == r + "/a/b/c/deep.py"; }));
    CHECK(tree.itemForPath(r + "/a/b")->isExpanded());
    // z was never opened.
    CHECK(!tree.itemForPath(r + "/z")->isExpanded());
    // Outside the project: nothing selected.
    tree.revealPath(QDir::tempPath() + "/elsewhere.py");
    CHECK_EQ(tree.currentPath(), QString());
}

TEST(tree_follows_changes_without_collapsing) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    QDir().mkpath(r + "/keep/inner");
    put(r + "/gone.py");
    ProjectTree tree;
    tree.setRoot(r, Project::defaultExcludes());
    tree.revealPath(r + "/keep/inner");
    CHECK(waitFor([&] { return tree.currentPath() == r + "/keep/inner"; }));

    put(r + "/new.py");
    QFile::remove(r + "/gone.py");
    CHECK(waitFor([&] {
        return tree.childNames(tree.itemForPath(r)) == QStringList{"keep", "new.py"};
    }));
    CHECK(tree.itemForPath(r + "/keep")->isExpanded());
    CHECK_EQ(tree.currentPath(), r + "/keep/inner");
}

TEST(tree_a_stalled_look_ahead_does_not_hold_up_the_names) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    QDir().mkpath(r + "/Desktop/inner");
    QDir().mkpath(r + "/Documents");
    ProjectTree::setLookAheadDelayForTests(3000);
    ProjectTree tree;
    tree.setRoot(r, {});
    tree.revealPath(r + "/Documents");
    QElapsedTimer w;
    w.start();
    CHECK(waitFor([&] { return tree.currentPath() == r + "/Documents"; }, 1500));
    CHECK(w.elapsed() < 1500);
    CHECK(!tree.isIdle());
    ProjectTree::setLookAheadDelayForTests(0);
    CHECK(waitFor([&] { return tree.isIdle(); }, 6000));
    CHECK_EQ(tree.itemForPath(r + "/Documents")->childCount(), 0);
    CHECK(tree.itemForPath(r + "/Desktop")->childCount() > 0);
}

TEST(tree_unreadable_folder_shows_no_rows) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/locked/inside.py");
    QFile::setPermissions(r + "/locked", QFileDevice::Permissions());
    ProjectTree tree;
    tree.setRoot(r, {});
    CHECK(waitFor([&] { return tree.isIdle() && tree.itemForPath(r + "/locked"); }));
    tree.itemForPath(r + "/locked")->setExpanded(true);
    CHECK(waitFor([&] { return tree.isIdle(); }));
    QFile::setPermissions(r + "/locked",
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    // As root the folder is readable whatever its mode; elsewhere it is empty.
    CHECK(tree.childNames(tree.itemForPath(r + "/locked")).size() <= 1);
}

TEST(tree_restores_expanded_folders) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a/b/x.py");
    put(r + "/c/y.py");
    ProjectTree tree;
    tree.setRoot(r, {}, {r + "/a", r + "/a/b"});
    CHECK(waitFor([&] {
        QTreeWidgetItem *b = tree.itemForPath(r + "/a/b");
        return b && b->isExpanded() && tree.itemForPath(r + "/a/b/x.py");
    }));
    CHECK(!tree.itemForPath(r + "/c")->isExpanded());
    CHECK_EQ(tree.expandedPaths(), (QStringList{r + "/a", r + "/a/b"}));
}

TEST(tree_file_operations) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    QDir().mkpath(r + "/pkg");
    ProjectTree tree;
    tree.setRoot(r, {});
    CHECK(waitFor([&] { return tree.isIdle(); }));
    QString err;
    const QString f = tree.createFile(r + "/pkg", "new.py", &err);
    CHECK_EQ(f, r + "/pkg/new.py");
    CHECK(QFileInfo(f).isFile());
    CHECK(tree.createFile(r + "/pkg", "new.py", &err).isEmpty());  // already there
    CHECK(tree.createFile(r, "a/b.py", &err).isEmpty());           // not a name
    CHECK_EQ(tree.createFolder(r, "sub", &err), r + "/sub");

    QString from, to;
    QObject::connect(&tree, &ProjectTree::pathRenamed, [&](const QString &a, const QString &b) {
        from = a;
        to = b;
    });
    CHECK_EQ(tree.renamePath(f, "renamed.py", &err), r + "/pkg/renamed.py");
    CHECK_EQ(from, f);
    CHECK_EQ(to, r + "/pkg/renamed.py");
    CHECK(!tree.trashPath(r, &err));  // never the root
#ifdef Q_OS_LINUX
    // Linux only: the trash is under XDG_DATA_HOME, which the test main
    // redirects. On a Mac this would fill the real Trash.
    QString removed;
    QObject::connect(&tree, &ProjectTree::pathRemoved, [&](const QString &p) { removed = p; });
    CHECK(tree.trashPath(r + "/pkg/renamed.py", &err));
    CHECK(!QFileInfo::exists(r + "/pkg/renamed.py"));
    CHECK_EQ(removed, r + "/pkg/renamed.py");
#endif
}

TEST(tree_context_menu_offers_debug_for_python_only) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/run.py");
    put(r + "/notes.txt");
    ProjectTree tree;
    tree.setRoot(r, {});
    CHECK(waitFor([&] { return tree.itemForPath(r + "/notes.txt") != nullptr; }));
    QMenu *py = tree.buildContextMenu(tree.itemForPath(r + "/run.py"));
    QMenu *txt = tree.buildContextMenu(tree.itemForPath(r + "/notes.txt"));
    QMenu *root = tree.buildContextMenu(tree.itemForPath(r));
    CHECK(action(py, "treeDebug") != nullptr);
    CHECK(action(txt, "treeDebug") == nullptr);
    CHECK(action(root, "treeDelete") == nullptr);  // not the project itself
    QString asked;
    QObject::connect(&tree, &ProjectTree::debugRequested, [&](const QString &p) { asked = p; });
    action(py, "treeDebug")->trigger();
    CHECK_EQ(asked, r + "/run.py");
    delete py;
    delete txt;
    delete root;
}

// --- recents ------------------------------------------------------------------

TEST(recents_are_most_recent_first_capped_and_drop_missing_paths) {
    recents::clear();
    QTemporaryDir t;
    const QString r = rootOf(t);
    for (int i = 0; i < 12; ++i) {
        put(r + QString("/f%1.py").arg(i));
        recents::addFile(r + QString("/f%1.py").arg(i));
    }
    recents::addFile(r + "/f3.py");  // again: moves to the front
    QStringList l = recents::files();
    CHECK_EQ(l.size(), recents::kMax);
    CHECK_EQ(l.value(0), r + "/f3.py");
    CHECK_EQ(l.value(1), r + "/f11.py");
    QFile::remove(r + "/f11.py");
    l = recents::files();
    CHECK(!l.contains(r + "/f11.py"));
    CHECK_EQ(l.size(), recents::kMax - 1);
    recents::addProject(r);
    CHECK_EQ(recents::projects(), QStringList{r});
    recents::clear();
    CHECK(recents::files().isEmpty());
}

// --- the window ---------------------------------------------------------------

TEST(window_restores_tabs_carets_watches_and_settings_but_not_breakpoints) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    QFile::copy(fixture("sample.py"), r + "/sample.py");
    put(r + "/pkg/other.py", "a = 1\nb = 2\nc = 3\n");
    {
        MainWindow w;
        CHECK(w.openProject(r));
        CHECK(w.project() != nullptr);
        CHECK(w.windowTitle().contains(QFileInfo(r).fileName()));
        EditorWidget *s = w.openPath(r + "/sample.py");
        EditorWidget *o = w.openPath(r + "/pkg/other.py");
        CHECK(s && o);
        if (!s || !o) return;
        o->setCursor({2, 1});
        s->addLineMarker(10, LM::Breakpoint);
        w.addWatch("items");
        w.pythonField()->setText(testPython());
        w.argsField()->setText("--flag");
        emit w.pythonField()->editingFinished();
        w.openPath(r + "/pkg/other.py");  // current
        CHECK(waitFor([&] { return w.projectTree()->currentPath() == r + "/pkg/other.py"; }));
        CHECK(w.closeProject());
        CHECK(w.project() == nullptr);
        CHECK_EQ(w.findChild<QTabWidget *>()->count(), 0);
        CHECK(w.watchExpressions().isEmpty() || !w.watchExpressions().contains("items"));
    }
    const QJsonObject pj = QJsonDocument::fromJson(slurp(r + "/.pybenchide/project.json")).object();
    CHECK_EQ(pj.value("interpreter").toString(), testPython());
    CHECK_EQ(pj.value("args").toString(), QString("--flag"));

    MainWindow w;
    CHECK(w.openProject(r));
    auto *tabs = w.findChild<QTabWidget *>();
    CHECK_EQ(tabs->count(), 2);
    EditorWidget *o = w.editorForPath(r + "/pkg/other.py");
    EditorWidget *s = w.editorForPath(r + "/sample.py");
    CHECK(o && s);
    if (!o || !s) return;
    CHECK(w.currentEditor() == o);
    CHECK_EQ(o->cursor().row, 2);
    CHECK_EQ(o->cursor().column, 1);
    CHECK(MainWindow::breakpointLines(s).isEmpty());  // by design
    CHECK_EQ(w.watchExpressions(), QStringList{"items"});
    CHECK_EQ(w.pythonField()->text(), testPython());
    CHECK_EQ(w.argsField()->text(), QString("--flag"));
    // The tree came back open where it was.
    CHECK(waitFor([&] {
        QTreeWidgetItem *pkg = w.projectTree()->itemForPath(r + "/pkg");
        return pkg && pkg->isExpanded();
    }));
}

TEST(window_rename_and_delete_in_the_tree_follow_open_tabs) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py");
    MainWindow w;
    CHECK(w.openProject(r));
    EditorWidget *ed = w.openPath(r + "/pkg/mod.py");
    CHECK(ed != nullptr);
    QString err;
    CHECK(!w.projectTree()->renamePath(r + "/pkg", "lib", &err).isEmpty());
    CHECK(w.editorForPath(r + "/lib/mod.py") == ed);
    CHECK(w.editorForPath(r + "/pkg/mod.py") == nullptr);
    CHECK_EQ(w.pathOf(ed), r + "/lib/mod.py");
#ifdef Q_OS_LINUX
    CHECK(w.projectTree()->trashPath(r + "/lib", &err));
    CHECK(w.editorForPath(r + "/lib/mod.py") == nullptr);
    CHECK_EQ(w.findChild<QTabWidget *>()->count(), 0);
#endif
}

TEST(window_debug_from_the_tree_runs_in_the_project_root) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/tools/where.py", "import os\nprint('cwd=' + os.getcwd())\n");
    MainWindow w;
    CHECK(w.openProject(r));
    w.pythonField()->setText(testPython());
    w.debugFile(r + "/tools/where.py");
    CHECK(waitFor([&] { return w.isRunning(); }, 10000));
    CHECK(waitFor([&] { return !w.isRunning(); }, 30000));
    const QString out = w.runConsole()->toPlainText();
    CHECK(out.contains("cwd=" + QDir::toNativeSeparators(r)));
    CHECK(w.editorForPath(r + "/tools/where.py") != nullptr);
}

TEST(window_reopens_the_last_project) {
    recents::clear();
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/x.py");
    {
        MainWindow w;
        CHECK(w.openProject(r));
    }
    CHECK_EQ(recents::lastProject(), r);
    CHECK_EQ(recents::projects(), QStringList{r});
    {
        MainWindow w;
        CHECK(w.reopenLastProject());
        CHECK(w.project() && w.project()->root() == r);
        // Close Project forgets it, so the next launch starts empty.
        CHECK(w.closeProject());
    }
    MainWindow w;
    CHECK(!w.reopenLastProject());
    recents::setReopenLastProject(true);
}

TEST(window_project_screenshot_when_asked) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    QTemporaryDir t;
    const QString r = rootOf(t) + "/netprobe";
    QFile::copy(fixture("sample.py"), (QDir().mkpath(r + "/netprobe"), r + "/netprobe/sample.py"));
    put(r + "/netprobe/__init__.py", "");
    put(r + "/netprobe/collect.py");
    put(r + "/tests/test_collect.py");
    put(r + "/README.md", "# netprobe\n");
    put(r + "/pyproject.toml", "[project]\nname = \"netprobe\"\n");
    put(r + "/.gitignore", "__pycache__/\n");
    QDir().mkpath(r + "/.venv/bin");
    QDir().mkpath(r + "/netprobe/__pycache__");
    MainWindow w;
    w.resize(1280, 820);
    w.show();
    CHECK(w.openProject(r));
    w.openPath(r + "/netprobe/sample.py");
    CHECK(waitFor([&] { return w.projectTree()->currentPath() == r + "/netprobe/sample.py"; }));
    CHECK(waitFor([&] { return w.projectTree()->isIdle(); }));
    pump(200);
    w.grab().save(shot + "-project.png");
    w.setAppearance(appearance::Mode::Dark);
    pump(200);
    w.grab().save(shot + "-project-dark.png");
    w.setAppearance(appearance::Mode::System);
}

// --- appearance ---------------------------------------------------------------

TEST(appearance_light_dark_and_system_drive_chrome_and_editor) {
    const QPalette before = qApp->palette();
    MainWindow w;
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a.py");
    EditorWidget *ed = w.openPath(r + "/a.py");
    CHECK(ed != nullptr);

    w.setAppearance(appearance::Mode::Dark);
    CHECK(w.isDark());
    CHECK(qApp->palette().color(QPalette::Window).lightness() < 128);
    CHECK(w.editorPalette().background() == acedqt::Palette::tomorrowNight().background());
    CHECK(action(&w, "appearanceDark")->isChecked());
    CHECK(appearance::saved() == appearance::Mode::Dark);

    w.setAppearance(appearance::Mode::Light);
    CHECK(!w.isDark());
    CHECK(qApp->palette().color(QPalette::Window).lightness() >= 128);
    CHECK(w.editorPalette().background() == acedqt::Palette::dayfold().background());

    // System puts back what the platform gave, and the editor follows it.
    w.setAppearance(appearance::Mode::System);
    CHECK(qApp->palette().color(QPalette::Window) == before.color(QPalette::Window));
    CHECK_EQ(w.isDark(), appearance::systemIsDark());

    // A new window starts in the saved mode.
    w.setAppearance(appearance::Mode::Dark);
    {
        MainWindow w2;
        CHECK(w2.isDark());
        CHECK(action(&w2, "appearanceDark")->isChecked());
    }
    w.setAppearance(appearance::Mode::System);
}

TEST(appearance_system_follows_a_desktop_change) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // Where the platform reports a real scheme, that is what System follows,
    // and a palette change alone cannot fake a desktop switch. The offscreen
    // platform reports Unknown, which is the path this case exercises.
    if (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Unknown) return;
#endif
    const QPalette before = qApp->palette();
    MainWindow w;
    w.setAppearance(appearance::Mode::System);
    const bool was = w.isDark();
    // The desktop switching: what a platform theme change looks like to Qt.
    qApp->setPalette(was ? appearance::lightPalette() : appearance::darkPalette());
    pump(50);
    CHECK_EQ(w.isDark(), !was);
    qApp->setPalette(before);
    pump(50);
    CHECK_EQ(w.isDark(), was);
    // With an explicit choice, a desktop change is ignored.
    w.setAppearance(appearance::Mode::Light);
    qApp->setPalette(appearance::darkPalette());
    pump(50);
    CHECK(!w.isDark());
    w.setAppearance(appearance::Mode::System);
}

TEST(window_python_and_args_survive_a_paused_run) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    QFile::copy(fixture("sample.py"), r + "/sample.py");
    MainWindow w;
    w.show();
    CHECK(w.openProject(r));
    w.pythonField()->setText(testPython());
    EditorWidget *ed = w.openPath(r + "/sample.py");
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(10, LM::Breakpoint);
    // Typed with the field focused, then F5 with the cursor still in it.
    w.argsField()->setFocus(Qt::MouseFocusReason);
    for (QChar c : QString("--host 10.0.0.1")) {
        QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
        QCoreApplication::sendEvent(w.argsField(), &press);
    }
    action(&w, "start")->trigger();
    CHECK(waitFor([&] { return (w.pausedSession() != nullptr); }, 30000));
    // Paused: read-only, not disabled, and unchanged.
    CHECK(w.argsField()->isEnabled());
    CHECK(w.argsField()->isReadOnly());
    CHECK_EQ(w.argsField()->text(), QString("--host 10.0.0.1"));

    // Anything that does clear it during the run is undone when the run
    // ends, and reported.
    w.argsField()->setText(QString());
    w.stopDebugging();
    CHECK(waitFor([&] { return !w.isRunning(); }, 10000));
    CHECK_EQ(w.argsField()->text(), QString("--host 10.0.0.1"));
    CHECK(!w.argsField()->isReadOnly());
    CHECK(w.runConsole()->toPlainText().contains("Args changed during the run"));
    CHECK_EQ(w.project()->args, QString("--host 10.0.0.1"));
}

TEST(window_closes_cleanly_with_the_cursor_in_args) {
    // ~QWidget moves focus after MainWindow's members are gone; the field's
    // editingFinished must not reach saveSettings() then.
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a.py");
    auto *w = new MainWindow();
    w->show();
    CHECK(w->openProject(r));
    w->openPath(r + "/a.py");
    w->argsField()->setFocus(Qt::MouseFocusReason);
    w->argsField()->setText("-v");
    QApplication::setActiveWindow(w);
    delete w;  // crashed before the fix
    CHECK(true);
}

// PYBENCHIDE_SHOT=/path/prefix writes <prefix>-light.png and <prefix>-dark.png:
// a project paused at a breakpoint, for the README.
TEST(window_readme_screenshots_when_asked) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    QTemporaryDir t;
    const QString r = rootOf(t) + "/netdemo";
    QDir().mkpath(r + "/tests");
    QFile::copy(fixture("netdemo/inventory.py"), r + "/inventory.py");
    put(r + "/tests/test_inventory.py", "from inventory import summarise\n");
    put(r + "/README.md", "# netdemo\n");

    MainWindow w;
    w.resize(1400, 860);
    w.show();
    w.setAppearance(appearance::Mode::Light);
    CHECK(w.openProject(r));
    w.pythonField()->setText(testPython());
    EditorWidget *ed = w.openPath(r + "/inventory.py");
    if (!ed) { CHECK(false); return; }
    ed->addLineMarker(20, LM::Breakpoint);  // line 21: report[state].append(...)
    w.addWatch("intf[\"name\"]");
    w.addWatch("len(report[\"ok\"])");

    int stops = 0;
    const auto paused = [&] { return (w.pausedSession() != nullptr); };
    action(&w, "start")->trigger();
    // The run's session exists once it has started.
    QObject::connect(w.session(), &DebugSession::stopped, [&] { ++stops; });
    CHECK(waitFor([&] { return stops == 1 && paused(); }, 30000));
    // The third pass, so the report has something in it.
    for (int want = 2; want <= 3; ++want) {
        action(&w, "start")->trigger();
        CHECK(waitFor([&] { return stops == want && paused(); }, 15000));
    }
    QTreeWidget *vars = w.variablesTree();
    CHECK(waitFor([&] {
        return vars->topLevelItemCount() > 0 && vars->topLevelItem(0)->childCount() > 2;
    }, 10000));
    // Open the report dict, as you would.
    QTreeWidgetItem *locals = vars->topLevelItem(0);
    for (int i = 0; i < locals->childCount(); ++i)
        if (locals->child(i)->text(0) == "report") locals->child(i)->setExpanded(true);
    CHECK(waitFor([&] { return w.watchTree()->topLevelItem(1)->text(1) == "1"; }, 10000));
    // Wide enough to read the names, as you would drag them.
    vars->setColumnWidth(0, 150);
    w.watchTree()->setColumnWidth(0, 150);
    pump(600);
    w.grab().save(shot + "-light.png");

    w.setAppearance(appearance::Mode::Dark);
    pump(600);
    w.grab().save(shot + "-dark.png");

    w.stopDebugging();
    waitFor([&] { return !w.isRunning(); }, 10000);
    w.setAppearance(appearance::Mode::System);
}
