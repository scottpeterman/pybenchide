// tests/test_runconfigs.cpp
//
// Run configurations: project.json's "run" block, the toolbar box, the Args
// field following the selection, Start running the selected configuration
// whatever tab is in front, and the Edit Configurations dialog.
//
//   main.py                                helpers.py
//   1 import sys                           1 def work(n):
//   2 from helpers import work             2     doubled = n * 2
//   3 x = work(2)                          3     return doubled + 1
//   4 print("argv", sys.argv[1:], x)
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTemporaryDir>

#include <ostream>

#include "mainwindow.h"
#include "project.h"
#include "projecttree.h"
#include "runconfigdialog.h"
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

QByteArray slurp(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

struct Tree {
    QTemporaryDir t;
    QString root, main, helpers;
    Tree() {
        root = QDir(t.path()).canonicalPath();
        main = root + "/main.py";
        helpers = root + "/helpers.py";
        put(main, "import sys\nfrom helpers import work\nx = work(2)\nprint(\"argv\", sys.argv[1:], x)\n");
        put(helpers, "def work(n):\n    doubled = n * 2\n    return doubled + 1\n");
    }
};

struct Window {
    Tree tree;
    SettingsFile settings;
    MainWindow *w = nullptr;
    EditorWidget *main = nullptr, *help = nullptr;
    bool ok = false;
    Window() {
        settings.write(toolsJson(testPython()));
        qputenv("SHELL", "/bin/sh");
        w = new MainWindow();
        w->resize(1280, 820);
        w->show();
        if (!w->openProject(tree.root)) return;
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        main = w->openPath(tree.main);
        help = w->openPath(tree.helpers);
        ok = main && help;
    }
    ~Window() {
        if (!w) return;
        w->stopDebugging();
        waitFor([&] { return !w->isRunning(); }, 10000);
        delete w;
    }
    QAction *action(const char *name) const { return w->findChild<QAction *>(name); }
    bool paused() const { return (w->pausedSession() != nullptr); }
    bool idle() const { return !w->isRunning(); }
    bool stoppedAt(EditorWidget *ed, int row) const {
        if (!ed || !paused()) return false;
        const auto rows = ed->lineMarkerRows(LM::ExecutionPoint);
        return std::find(rows.begin(), rows.end(), row) != rows.end();
    }
    void stop() {
        w->stopDebugging();
        waitFor([&] { return idle(); }, 10000);
    }
    QString console() const {
        // The selected run's output, else the app's messages ("no such script").
        return (w->runConsole() ? w->runConsole()->toPlainText() + "\n" : QString()) +
               w->consoleView()->toPlainText();
    }
};

}  // namespace

// --- project.json -------------------------------------------------------------

TEST(run_configs_round_trip_through_project_json_relative_to_the_root) {
    Tree t;
    {
        Project p;
        CHECK(p.open(t.root));
        CHECK(p.runConfigs.isEmpty());
        CHECK(p.currentRun.isEmpty());
        p.runConfigs.append({"main", t.main, "--host 10.0.0.1 -v", QString(), QString()});
        p.runConfigs.append({"helpers in sub", t.helpers, "", t.root + "/sub", "venv/bin/python"});
        p.currentRun = "helpers in sub";
        CHECK(p.save());
    }
    const QJsonObject pj = QJsonDocument::fromJson(slurp(t.root + "/.pybenchide/project.json")).object();
    const QJsonObject run = pj.value("run").toObject();
    CHECK_EQ(run.value("current").toString(), QString("helpers in sub"));
    const QJsonArray configs = run.value("configs").toArray();
    CHECK_EQ(configs.size(), 2);
    CHECK_EQ(configs[0].toObject().value("script").toString(), QString("main.py"));
    CHECK(!configs[0].toObject().contains("cwd"));  // blank: the root, not written
    CHECK_EQ(configs[1].toObject().value("cwd").toString(), QString("sub"));

    Project q;
    CHECK(q.open(t.root));
    CHECK_EQ(q.runConfigs.size(), 2);
    if (q.runConfigs.size() != 2) return;
    CHECK_EQ(q.runConfigs[0].script, t.main);
    CHECK_EQ(q.runConfigs[0].args, QString("--host 10.0.0.1 -v"));
    CHECK_EQ(q.currentRun, QString("helpers in sub"));
    CHECK_EQ(q.effectiveCwd(q.runConfigs[0]), t.root);
    CHECK_EQ(q.effectiveCwd(q.runConfigs[1]), t.root + "/sub");
    CHECK_EQ(q.effectivePython(q.runConfigs[1]), t.root + "/venv/bin/python");
}

TEST(run_configs_dedupe_names_reuse_scripts_and_follow_renames) {
    Tree t;
    Project p;
    CHECK(p.open(t.root));
    const int a = p.ensureRunConfig(t.main, "-x");
    CHECK_EQ(a, 0);
    CHECK_EQ(p.runConfigs[0].name, QString("main"));
    CHECK_EQ(p.ensureRunConfig(t.main, "ignored"), 0);  // one per script
    CHECK_EQ(p.runConfigs[0].args, QString("-x"));
    put(t.root + "/pkg/main.py", "pass\n");
    const int b = p.ensureRunConfig(t.root + "/pkg/main.py", "");
    CHECK_EQ(p.runConfigs[b].name, QString("main (2)"));
    CHECK(p.renamePath(t.root + "/pkg", t.root + "/tools"));
    CHECK_EQ(p.runConfigs[b].script, t.root + "/tools/main.py");
    CHECK(!p.renamePath(t.root + "/nothing", t.root + "/else"));
}

TEST(a_broken_run_entry_is_skipped_not_fatal) {
    Tree t;
    put(t.root + "/.pybenchide/project.json",
        R"({"version":1,"run":{"current":"gone","configs":[{"name":"","script":"main.py"},)"
        R"({"name":"ok","script":"main.py"},{"name":"ok","script":"helpers.py"},{"name":"noscript"}]}})");
    Project p;
    CHECK(p.open(t.root));
    CHECK_EQ(p.runConfigs.size(), 1);
    CHECK(p.currentRun.isEmpty());  // names nothing that exists: Current File
}

// --- the window -----------------------------------------------------------------

TEST(start_runs_the_selected_config_whatever_tab_is_in_front) {
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    auto *box = run.w->runConfigBox();
    CHECK_EQ(box->currentText(), QString("Current File"));
    run.w->toggleBreakpoint(run.help, 1);

    // Current File with main.py in front: runs it, and makes it the selection.
    run.w->openPath(run.tree.main);
    run.action("start")->trigger();
    CHECK(waitFor([&] { return run.stoppedAt(run.help, 1); }, 30000));
    CHECK_EQ(run.w->project()->currentRun, QString("main"));
    CHECK_EQ(box->currentText(), QString("main"));
    run.stop();

    // helpers.py in front now. Start still runs main.py, so the breakpoint in
    // the imported file is hit again rather than helpers.py running and
    // exiting.
    run.w->openPath(run.tree.helpers);
    CHECK(run.w->currentEditor() == run.help);
    run.action("start")->trigger();
    CHECK(waitFor([&] { return run.stoppedAt(run.help, 1); }, 30000));
    CHECK(run.console().contains("--- debug main"));
}

TEST(the_args_field_edits_the_selected_config) {
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    Project *p = run.w->project();
    p->runConfigs.append({"a", run.tree.main, "--one", QString(), QString()});
    p->runConfigs.append({"b", run.tree.main, "--two", QString(), QString()});
    run.w->argsField()->setText("current-file-args");
    run.w->selectRunConfig("a");
    CHECK_EQ(run.w->argsField()->text(), QString("--one"));
    CHECK_EQ(p->args, QString("current-file-args"));  // Current File kept its own
    run.w->argsField()->setText("--one --edited");
    run.w->selectRunConfig("b");
    CHECK_EQ(run.w->argsField()->text(), QString("--two"));
    run.w->selectRunConfig("a");
    CHECK_EQ(run.w->argsField()->text(), QString("--one --edited"));
    run.w->selectRunConfig(QString());
    CHECK_EQ(run.w->argsField()->text(), QString("current-file-args"));
    CHECK_EQ(run.w->runConfigBox()->currentText(), QString("Current File"));

    const QJsonObject pj =
        QJsonDocument::fromJson(slurp(run.tree.root + "/.pybenchide/project.json")).object();
    const QJsonArray configs = pj.value("run").toObject().value("configs").toArray();
    CHECK_EQ(configs[0].toObject().value("args").toString(), QString("--one --edited"));
}

TEST(a_run_uses_the_config_args_and_the_box_lists_every_config) {
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    Project *p = run.w->project();
    p->runConfigs.append({"alpha", run.tree.main, "--alpha 1", QString(), QString()});
    run.w->selectRunConfig("alpha");
    QComboBox *box = run.w->runConfigBox();
    CHECK(box->findText("alpha") >= 0);
    CHECK(box->findText("Current File") >= 0);
    CHECK(box->findText("Edit Configurations...") >= 0);
    run.w->openPath(run.tree.helpers);  // not what runs
    run.action("start")->trigger();
    CHECK(waitFor([&] { return run.idle() && run.console().contains("argv"); }, 30000));
    CHECK(run.console().contains("argv ['--alpha', '1'] 5"));
}

TEST(a_config_whose_script_is_gone_says_so_and_does_not_start) {
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    run.w->project()->runConfigs.append({"gone", run.tree.root + "/gone.py", "", QString(), QString()});
    run.w->selectRunConfig("gone");
    run.action("start")->trigger();
    CHECK(run.idle());
    CHECK(run.console().contains("gone: no such script"));
}

TEST(debug_from_the_tree_selects_that_file_config) {
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    run.w->toggleBreakpoint(run.help, 1);
    run.w->debugFile(run.tree.main);
    CHECK(waitFor([&] { return run.stoppedAt(run.help, 1); }, 30000));
    CHECK_EQ(run.w->project()->currentRun, QString("main"));
}

TEST(renaming_a_script_in_the_tree_moves_its_config) {
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    run.w->project()->ensureRunConfig(run.tree.main, "");
    run.w->selectRunConfig("main");
    const QString to = run.tree.root + "/app.py";
    CHECK(QFile::rename(run.tree.main, to));
    Q_EMIT run.w->projectTree()->pathRenamed(run.tree.main, to);
    CHECK_EQ(run.w->project()->runConfigs[0].script, to);
    CHECK_EQ(run.w->runConfigBox()->currentText(), QString("main"));  // the name is the user's
}

// --- the dialog -------------------------------------------------------------------

TEST(the_dialog_adds_copies_removes_and_validates) {
    Tree t;
    Project p;
    CHECK(p.open(t.root));
    p.runConfigs.append({"main", t.main, "-v", QString(), QString()});
    p.currentRun = "main";
    RunConfigDialog dlg(p, t.helpers);
    CHECK_EQ(dlg.list()->count(), 1);
    CHECK_EQ(dlg.scriptField()->text(), QString("main.py"));  // shown relative
    CHECK_EQ(dlg.argsField()->text(), QString("-v"));

    dlg.argsField()->setText("-v --more");
    Q_EMIT dlg.argsField()->textEdited(dlg.argsField()->text());
    dlg.addConfig();  // from the current tab: helpers.py
    CHECK_EQ(dlg.list()->count(), 2);
    CHECK_EQ(dlg.nameField()->text(), QString("helpers"));
    CHECK_EQ(dlg.scriptField()->text(), QString("helpers.py"));
    dlg.cwdField()->setText("sub");
    Q_EMIT dlg.cwdField()->textEdited("sub");

    dlg.copyConfig();
    CHECK_EQ(dlg.nameField()->text(), QString("helpers (2)"));
    dlg.nameField()->setText("helpers");  // a duplicate name
    Q_EMIT dlg.nameField()->textEdited("helpers");
    CHECK(!dlg.validate());
    CHECK(dlg.errorLabel()->text().contains("Two configurations"));
    dlg.removeConfig();
    CHECK_EQ(dlg.list()->count(), 2);
    CHECK(dlg.validate());

    const auto c = dlg.configs();
    CHECK_EQ(c.size(), 2);
    if (c.size() != 2) return;
    CHECK_EQ(c[0].args, QString("-v --more"));
    CHECK_EQ(c[1].script, t.helpers);
    CHECK_EQ(c[1].cwd, t.root + "/sub");
    CHECK_EQ(dlg.selectedName(), QString("helpers"));
    CHECK_EQ(p.runConfigs[0].args, QString("-v"));  // nothing reached the project yet
}

TEST(a_config_without_a_script_does_not_pass) {
    Tree t;
    Project p;
    CHECK(p.open(t.root));
    RunConfigDialog dlg(p, QString());
    dlg.addConfig();
    CHECK_EQ(dlg.nameField()->text(), QString("Unnamed"));
    CHECK(!dlg.validate());
    CHECK(dlg.errorLabel()->text().contains("no script"));
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-runconfigs.png (the toolbar with
// the box) and /tmp/shot-runconfigs-dialog.png.
TEST(runconfigs_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    Project *p = run.w->project();
    p->runConfigs.append({"main", run.tree.main, "--host 10.0.0.1 -v", QString(), QString()});
    p->runConfigs.last().env = {"NETLAPSE_HOST=0.0.0.0", "NETLAPSE_PORT=8888"};
    p->runConfigs.last().envFile = run.tree.root + "/.env";
    p->runConfigs.append({"helpers", run.tree.helpers, "", run.tree.root, QString()});
    run.w->selectRunConfig("main");
    pump(300);
    run.w->grab().save(shot + "-runconfigs.png");
    RunConfigDialog dlg(*p, run.tree.helpers, run.w);
    dlg.select("main");
    dlg.show();
    pump(300);
    dlg.grab().save(shot + "-runconfigs-dialog.png");
}

// --- toolbar icons ------------------------------------------------------------------

#include <QToolBar>
#include <QToolButton>

TEST(the_toolbar_shows_icons_with_names_and_keys_in_tooltips) {
    Window run;
    CHECK(run.ok);
    if (!run.ok) return;
    auto *tb = run.w->findChild<QToolBar *>("debugToolbar");
    CHECK(tb->toolButtonStyle() == Qt::ToolButtonIconOnly);
    for (const char *name : {"run", "debug", "resume", "start", "pause", "stop", "stepOver", "stepInto", "stepOut",
                             "toggleBreakpoint", "runInTerminal"}) {
        QAction *a = run.action(name);
        CHECK(a && !a->icon().isNull());
        if (a) CHECK(!a->icon().pixmap(QSize(18, 18)).isNull());
    }
    CHECK(run.action("stepInto")->toolTip().startsWith("Step Into ("));
    CHECK(run.action("start")->toolTip().startsWith("Debug ("));
    CHECK(run.action("run")->toolTip().startsWith("Run '"));
    CHECK(run.action("debug")->toolTip().startsWith("Debug '"));
    // Run's triangle and Debug's bug are different pictures.
    CHECK(run.action("run")->icon().pixmap(QSize(18, 18)).toImage() !=
          run.action("start")->icon().pixmap(QSize(18, 18)).toImage());

    // Paused: Debug becomes Continue, icon and tooltip with it.
    const qint64 startKey = run.action("start")->icon().pixmap(QSize(18, 18)).toImage().cacheKey();
    run.w->toggleBreakpoint(run.help, 1);
    run.w->openPath(run.tree.main);
    run.action("start")->trigger();
    CHECK(waitFor([&] { return run.stoppedAt(run.help, 1); }, 30000));
    CHECK(run.action("start")->toolTip().startsWith("Continue ("));
    CHECK(run.action("start")->icon().pixmap(QSize(18, 18)).toImage().cacheKey() != startKey);

    // PYBENCHIDE_SHOT=/tmp/shot writes -toolbar-paused.png, -toolbar-idle.png
    // and -toolbar-dark.png.
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    pump(200);
    tb->grab().save(shot + "-toolbar-paused.png");
    run.stop();
    pump(200);
    tb->grab().save(shot + "-toolbar-idle.png");
    run.w->setAppearance(appearance::Mode::Dark);
    pump(300);
    tb->grab().save(shot + "-toolbar-dark.png");
    run.w->setAppearance(appearance::Mode::Light);
}
