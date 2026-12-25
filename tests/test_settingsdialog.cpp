// tests/test_settingsdialog.cpp
//
// File > Settings: AppSettings::write() keeping what it does not edit, the
// interpreter check against real interpreters (the test Python, a bare venv,
// a path that is not there), and the dialog in the window -- its two tabs,
// Apply and OK writing settings.json and project.json and the window
// following, Cancel writing nothing, a broken settings.json refused.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <ostream>

#include "appstate.h"
#include "appsettings.h"
#include "filetypespage.h"
#include "interpreterprobe.h"
#include "mainwindow.h"
#include "project.h"
#include "projecttree.h"
#include "settingsdialog.h"
#include "testutil.h"
#include "venvutil.h"

inline std::ostream &operator<<(std::ostream &o, const QString &s) {
    return o << s.toStdString();
}

namespace {

QJsonObject jsonOf(const QByteArray &b) { return QJsonDocument::fromJson(b).object(); }

QJsonObject projectJson(const QString &root) {
    QFile f(root + "/.pybenchide/project.json");
    return f.open(QIODevice::ReadOnly) ? jsonOf(f.readAll()) : QJsonObject();
}

QString rootOf(const QTemporaryDir &t) { return QFileInfo(t.path()).canonicalFilePath(); }

void put(const QString &path, const QByteArray &bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(bytes);
}

// The app-wide Python box value, put back after a case that changes it.
struct KeepPythonSetting {
    QVariant was = appState().value("python");
    ~KeepPythonSetting() { appState().setValue("python", was); }
};

QString tabText(SettingsDialog *d, int i) { return d->tabs()->tabText(i); }

}  // namespace

// --- AppSettings::write -------------------------------------------------------

TEST(settings_write_keeps_what_the_dialog_does_not_edit) {
    SettingsFile sf;
    sf.write(R"({"fonts": {"ui": {"family": "", "size": 0}}, "tools": {"python": "~/venvs/t/bin/python", "extra": 1}, "splash": 2.5, "mine": {"keep": true}})");
    AppSettings a;
    CHECK(a.load());
    CHECK_EQ(a.toolsPythonAsWritten(), QString("~/venvs/t/bin/python"));
    AppSettings::Values v = a.values();
    v.editor = {"DejaVu Sans Mono", 13};
    QString err;
    CHECK(a.write(v, &err));
    const QJsonObject o = jsonOf(sf.read());
    CHECK(o.value("mine").toObject().value("keep").toBool());
    CHECK_EQ(o.value("tools").toObject().value("extra").toInt(), 1);
    CHECK_EQ(o.value("tools").toObject().value("python").toString(), QString("~/venvs/t/bin/python"));
    CHECK(o.value("splash").toDouble() == 2.5);  // still on: the number stays
    CHECK_EQ(a.editorFontSpec().family, QString("DejaVu Sans Mono"));
    CHECK(a.editorFontSpec().size == 13);

    v.splash = false;
    CHECK(a.write(v, &err));
    CHECK(jsonOf(sf.read()).value("splash") == QJsonValue(false));
    CHECK(!a.splash());
}

TEST(settings_write_leaves_a_broken_file_alone_and_skips_a_no_op) {
    SettingsFile sf;
    sf.write(R"({"fonts": {}})");
    AppSettings a;
    CHECK(a.load());
    const QByteArray before = sf.read();
    CHECK(a.write(a.values()));  // nothing changed: nothing written
    CHECK(sf.read() == before);

    const QByteArray broken = "{\"fonts\": {,}";
    sf.write(broken);
    AppSettings::Values v = a.values();
    v.toolsPython = "python3";
    QString err;
    CHECK(!a.write(v, &err));
    CHECK(err.contains("does not parse"));
    CHECK(sf.read() == broken);
}

TEST(settings_write_a_windows_path_reads_back_whole) {
    SettingsFile sf;
    sf.write("{}");
    AppSettings a;
    CHECK(a.load());
    AppSettings::Values v = a.values();
    v.toolsPython = "C:\\tools\\new\\python.exe";  // \t and \n if written raw
    QString err;
    CHECK(a.write(v, &err));
    CHECK_EQ(a.toolsPython(), QString("C:\\tools\\new\\python.exe"));
}

// --- the interpreter check ------------------------------------------------------

TEST(probe_reports_version_and_both_tools_for_the_test_python) {
    InterpreterProbe p;
    p.probe(testPython());
    CHECK(waitFor([&] { return !p.isRunning() && !p.last().asked.isEmpty(); }, 20000));
    const auto &i = p.last();
    CHECK(i.ok);
    CHECK(i.version.startsWith("3."));
    CHECK(i.debugpy);
    CHECK(i.jediLanguageServer);
    CHECK(InterpreterProbe::describe(i, true).contains("debugpy \u2713"));
}

TEST(probe_a_bare_venv_has_neither_tool) {
    BareVenv venv;
    CHECK(venv.ok);
    if (!venv.ok) return;
    InterpreterProbe p;
    p.probe(venv.python);
    CHECK(waitFor([&] { return !p.isRunning() && !p.last().asked.isEmpty(); }, 20000));
    CHECK(p.last().ok);
    CHECK(!p.last().debugpy);
    CHECK(!p.last().jediLanguageServer);
    CHECK(InterpreterProbe::describe(p.last(), true).contains("debugpy \u2717"));
    CHECK(!InterpreterProbe::describe(p.last(), false).contains("debugpy"));
}

TEST(probe_a_missing_interpreter_says_not_found) {
    InterpreterProbe p;
    p.probe("/no/such/dir/python3");
    CHECK(waitFor([&] { return !p.isRunning() && !p.last().asked.isEmpty(); }, 20000));
    CHECK(!p.last().ok);
    CHECK_EQ(p.last().error, QString("not found"));
}

TEST(probe_a_relative_path_is_taken_against_the_base) {
    BareVenv venv;
    if (!venv.ok) { CHECK(false); return; }
    InterpreterProbe p;
    const QString rel = QDir(venv.dir.path()).relativeFilePath(venv.python);  // bin/python
    p.probe(rel, venv.dir.path());
    CHECK(waitFor([&] { return !p.isRunning() && !p.last().asked.isEmpty(); }, 20000));
    CHECK(p.last().ok);
}

// --- the dialog ----------------------------------------------------------------

TEST(settings_dialog_opens_from_file_menu_with_global_and_project_tabs) {
    SettingsFile sf;
    MainWindow w;
    QAction *act = w.findChild<QAction *>("settings");
    CHECK(act != nullptr);
    if (!act) return;
#ifdef Q_OS_MACOS
    CHECK(act->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_Comma));
#else
    CHECK(act->shortcut() == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S));
#endif
    act->trigger();
    SettingsDialog *d = w.settingsDialog();
    CHECK(d != nullptr);
    if (!d) return;
    CHECK_EQ(d->tabs()->count(), 3);
    CHECK_EQ(tabText(d, 0), QString("Global"));
    CHECK_EQ(tabText(d, 1), QString("Project"));
    // No project: the Project tab says how to get one, and has no fields.
    CHECK(d->findChild<QLabel *>("settingsNoProject") != nullptr);
    CHECK(d->projectField() == nullptr);
    CHECK(w.openSettingsDialog(SettingsDialog::ProjectTab) == d);  // brought forward, not a second
    CHECK_EQ(d->tabs()->currentIndex(), 1);
    d->reject();
}

TEST(settings_dialog_apply_writes_settings_json_and_the_window_follows) {
    SettingsFile sf;
    KeepPythonSetting keep;
    MainWindow w;
    SettingsDialog *d = w.openSettingsDialog();
    d->findChild<QDoubleSpinBox *>("settingsSize_editor")->setValue(17);
    d->findChild<QCheckBox *>("settingsSplash")->setChecked(false);
    d->toolsField()->setText(testPython());
    CHECK(d->apply());
    CHECK(!d->errorLabel()->isVisible());
    const QJsonObject o = jsonOf(sf.read());
    CHECK(o.value("fonts").toObject().value("editor").toObject().value("size").toDouble() == 17);
    CHECK(o.value("splash") == QJsonValue(false));
    CHECK_EQ(o.value("tools").toObject().value("python").toString(), testPython());
    CHECK(w.editorFont().pointSizeF() == 17);
    CHECK_EQ(w.appSettings()->toolsPython(), testPython());
    d->reject();
}

TEST(settings_dialog_tools_check_runs_and_tells_what_is_missing) {
    SettingsFile sf;
    BareVenv venv;
    if (!venv.ok) { CHECK(false); return; }
    MainWindow w;
    SettingsDialog *d = w.openSettingsDialog();
    CHECK_EQ(d->toolsStatus()->text(), QString("Not set"));
    // Browse, answered by the test instead of a file dialog.
    QString startedIn;
    d->setBrowseHandler([&](const QString &, const QString &start) {
        startedIn = start;
        return venv.python;
    });
    d->toolsBrowse()->click();
    CHECK_EQ(QDir::fromNativeSeparators(d->toolsField()->text()), venv.python);
    CHECK(waitFor([&] { return d->toolsStatus()->text().startsWith("Python"); }, 20000));
    CHECK(d->toolsStatus()->text().contains("debugpy \u2717"));
    CHECK(d->toolsStatus()->text().contains("jedi-language-server \u2717"));
    d->reject();
}

TEST(settings_dialog_cancel_writes_nothing) {
    SettingsFile sf;
    MainWindow w;
    const QByteArray before = sf.read();
    SettingsDialog *d = w.openSettingsDialog();
    d->findChild<QDoubleSpinBox *>("settingsSize_editor")->setValue(21);
    d->toolsField()->setText("/somewhere/python");
    d->reject();
    CHECK(sf.read() == before);
    CHECK(w.editorFont().pointSizeF() != 21);
}

TEST(settings_dialog_a_broken_settings_json_is_refused_and_ok_stays_open) {
    SettingsFile sf;
    MainWindow w;
    SettingsDialog *d = w.openSettingsDialog();
    QPointer<SettingsDialog> alive(d);
    const QByteArray broken = "{\"fonts\": {,}";
    sf.write(broken);
    d->findChild<QDoubleSpinBox *>("settingsSize_editor")->setValue(15);
    QPushButton *ok = nullptr;
    for (QPushButton *b : d->findChildren<QPushButton *>())
        if (b->text().remove('&') == "OK") ok = b;
    CHECK(ok != nullptr);
    if (!ok) return;
    ok->click();
    CHECK(!alive.isNull());
    CHECK(d->isVisible());
    CHECK(d->errorLabel()->text().contains("does not parse"));
    CHECK(sf.read() == broken);
    d->reject();
}

TEST(settings_dialog_without_a_project_sets_the_python_box) {
    SettingsFile sf;
    KeepPythonSetting keep;
    MainWindow w;
    SettingsDialog *d = w.openSettingsDialog();
    d->noProjectField()->setText(testPython());
    CHECK(d->apply());
    CHECK_EQ(w.pythonField()->text(), testPython());
    CHECK_EQ(appState().value("python").toString(), testPython());
    d->reject();
}

TEST(settings_dialog_project_interpreter_goes_to_project_json_and_the_toolbar) {
    SettingsFile sf;
    KeepPythonSetting keep;
    BareVenv venv;
    if (!venv.ok) { CHECK(false); return; }
    QTemporaryDir t;
    const QString root = rootOf(t);
    put(root + "/main.py", "print(1)\n");
    MainWindow w;
    CHECK(w.openProject(root));
    SettingsDialog *d = w.openSettingsDialog(SettingsDialog::ProjectTab);
    QPointer<SettingsDialog> alive(d);
    CHECK(d->projectField() != nullptr);
    if (!d->projectField()) return;
    d->setBrowseHandler([&](const QString &, const QString &) { return venv.python; });
    d->projectBrowse()->click();
    // No tools interpreter: this one runs debugpy too, so the line says it lacks it.
    CHECK(waitFor([&] { return d->projectStatus()->text().startsWith("Python"); }, 20000));
    CHECK(d->projectStatus()->text().contains("debugpy \u2717"));
    QPushButton *ok = nullptr;
    for (QPushButton *b : d->findChildren<QPushButton *>())
        if (b->text().remove('&') == "OK") ok = b;
    if (!ok) { CHECK(false); return; }
    ok->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(alive.isNull());  // OK closed it
    CHECK_EQ(QDir::fromNativeSeparators(w.pythonField()->text()), venv.python);
    CHECK_EQ(QDir::fromNativeSeparators(projectJson(root).value("interpreter").toString()),
             venv.python);
}

TEST(settings_dialog_exclusions_go_to_project_json_and_the_tree) {
    SettingsFile sf;
    QTemporaryDir t;
    const QString root = rootOf(t);
    put(root + "/main.py", "print(1)\n");
    put(root + "/docs/index.md", "# docs\n");
    MainWindow w;
    CHECK(w.openProject(root));
    ProjectTree *tree = w.projectTree();
    QTreeWidgetItem *top = tree->itemForPath(root);
    CHECK(waitFor([&] { return tree->childNames(tree->itemForPath(root)).contains("docs"); }));
    SettingsDialog *d = w.openSettingsDialog(SettingsDialog::ProjectTab);
    d->excludeEdit()->setPlainText(d->excludeEdit()->toPlainText() + "\ndocs\n\ndocs");
    CHECK(d->apply());
    const QJsonArray ex = projectJson(root).value("exclude").toArray();
    int docs = 0;
    for (const auto &v : ex) docs += v.toString() == "docs";
    CHECK_EQ(docs, 1);  // blank lines and repeats dropped
    CHECK(waitFor([&] {
        QTreeWidgetItem *r = tree->itemForPath(root);
        return r && !tree->childNames(r).contains("docs") && tree->childNames(r).contains("main.py");
    }));
    // Restore Defaults puts back the stock list.
    d->findChild<QPushButton *>("settingsExcludeDefaults")->click();
    CHECK(d->project().exclude == Project::defaultExcludes());
    (void)top;
    d->reject();
}

TEST(settings_dialog_appearance_and_open_file) {
    SettingsFile sf;
    MainWindow w;
    const appearance::Mode was = w.appearanceMode();
    SettingsDialog *d = w.openSettingsDialog();
    QPointer<SettingsDialog> alive(d);
    auto *look = d->findChild<QComboBox *>("settingsAppearance");
    look->setCurrentIndex(look->findData(static_cast<int>(appearance::Mode::Dark)));
    CHECK(d->apply());
    CHECK(w.appearanceMode() == appearance::Mode::Dark);
    CHECK(w.isDark());
    // Open settings.json: a tab for the file, and the dialog closes.
    d->findChild<QPushButton *>("settingsOpenFile")->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(alive.isNull());
    CHECK(w.currentEditor() != nullptr);
    CHECK_EQ(w.pathOf(w.currentEditor()), QFileInfo(sf.path).canonicalFilePath());
    w.setAppearance(was);
}

// PYBENCHIDE_SHOT=/tmp/shot: /tmp/shot-settings-global.png and -project.png,
// with a project open and the checks finished.
TEST(settings_dialog_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    SettingsFile sf;
    QTemporaryDir t;
    const QString root = rootOf(t);
    put(root + "/main.py", "print(1)\n");
    MainWindow w;
    CHECK(w.openProject(root));
    w.resize(1200, 800);
    w.show();
    SettingsDialog *d = w.openSettingsDialog();
    d->toolsField()->setText(testPython());
    emit d->toolsField()->editingFinished();
    CHECK(waitFor([&] { return !d->isChecking(); }, 20000));
    pump(300);
    d->grab().save(shot + "-settings-global.png");
    d->tabs()->setCurrentIndex(SettingsDialog::ProjectTab);
    pump(300);
    d->grab().save(shot + "-settings-project.png");
    FileTypesPage *types = d->fileTypesPage();
    types->addRow("*.cfg", {}, "cisco_ios");
    types->addRow("*.drawio", "drawio");
    types->addRow("*.png", "system");
    types->addRow("running-config", "editor", "cisco_ios");
    d->tabs()->setCurrentIndex(SettingsDialog::FileTypesTab);
    pump(300);
    d->grab().save(shot + "-settings-filetypes.png");
    d->reject();
}
