// tests/test_status.cpp
//
// The caret's place and the language in the status bar, file types in
// settings.json, Save As and Save All.
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QMenu>
#include <QPushButton>
#include <QTableWidget>
#include <QWheelEvent>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>

#include <ostream>

#include "aced/document.h"
#include "acedqt/editorwidget.h"
#include "appsettings.h"
#include "filetypes.h"
#include "filetypespage.h"
#include "fsutil.h"
#include "languagedialog.h"
#include "mainwindow.h"
#include "projecttree.h"
#include "settingsdialog.h"
#include "testutil.h"

using acedqt::EditorWidget;

namespace {

void put(const QString &path, const QByteArray &text = "a = 1\n") {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

QByteArray get(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("unreadable");
}

// PYBENCHIDE_SETTINGS on a file of the test's own, put back after.
struct OwnSettings {
    QTemporaryDir tmp;
    QByteArray before = qgetenv("PYBENCHIDE_SETTINGS");
    QString path = tmp.filePath("settings.json");
    explicit OwnSettings(const QByteArray &text = QByteArray()) {
        if (!text.isEmpty()) put(path, text);
        qputenv("PYBENCHIDE_SETTINGS", path.toUtf8());
    }
    ~OwnSettings() { qputenv("PYBENCHIDE_SETTINGS", before); }
};

std::string shown(MainWindow &w, const char *name) {
    pump(80);
    auto *b = w.findChild<QToolButton *>(QString::fromLatin1(name));
    return b ? b->text().toStdString() : "missing";
}

}  // namespace

TEST(status_shows_the_carets_line_and_column_in_characters) {
    QTemporaryDir tmp;
    put(tmp.filePath("a.py"), "x = 1\nn = \"caf\xc3\xa9\" + 1\nz = 3\n");
    MainWindow w;
    CHECK(!w.findChild<QToolButton *>("caretPosition")->isVisibleTo(&w));
    EditorWidget *ed = w.openPath(tmp.filePath("a.py"));
    CHECK(w.findChild<QToolButton *>("caretPosition")->isVisibleTo(&w));
    CHECK_EQ(shown(w, "caretPosition"), std::string("Ln 1, Col 1"));
    ed->setCursor({1, 11});  // after the closing quote: 10 characters, 11 bytes
    CHECK_EQ(shown(w, "caretPosition"), std::string("Ln 2, Col 11"));
    // Go to Line takes what the status bar shows.
    CHECK(w.goToLine(ed, "2:11"));
    CHECK_EQ(ed->cursor().column, 11);
    CHECK(w.goToLine(ed, "2:500"));
    CHECK_EQ(shown(w, "caretPosition"), std::string("Ln 2, Col 15"));
    ed->setSelection({{1, 4}, {1, 11}});
    CHECK_EQ(shown(w, "caretPosition"), std::string("Ln 2, Col 11 (6 selected)"));
    ed->setSelection({{0, 0}, {2, 0}});
    CHECK_EQ(shown(w, "caretPosition"), std::string("Ln 3, Col 1 (2 lines selected)"));
    CHECK_EQ(shown(w, "languageButton"), std::string("Python"));
}

TEST(filetypes_exact_names_win_then_the_longest_pattern_then_the_builtin) {
    using filetypes::modeFor;
    const filetypes::Map m{{"*.cfg", "cisco_ios"}, {"*.xr.cfg", "cisco_ios_xr"},
                           {"setup.cfg", "ini"},   {"running-config", "cisco_ios"}};
    CHECK(modeFor("/x/denver1.cfg", m) == "cisco_ios");
    CHECK(modeFor("/x/denver1.XR.cfg", m) == "cisco_ios_xr");
    CHECK(modeFor("/x/setup.cfg", m) == "ini");
    CHECK(modeFor("/x/running-config", m) == "cisco_ios");
    CHECK(modeFor("/x.cfg/a.py", m) == "python");  // the name, not the folder
    CHECK(modeFor("bgp.j2", {}) == "nunjucks");
    CHECK(modeFor("stubs.pyi", {}) == "python");
    CHECK(modeFor("bgp.j2", {{"*.j2", "cisco_ios"}}) == "cisco_ios");
    CHECK(filetypes::patternFor("/x/bgp.conf.J2") == "*.j2");
    CHECK(filetypes::patternFor("/x/running-config") == "running-config");
    CHECK(filetypes::patternFor("/x/.netrc") == ".netrc");
}

TEST(filetypes_in_settings_colour_open_and_new_tabs) {
    OwnSettings s("{\"syntaxAssociations\": {\"*.cfg\": \"cisco_ios\", \"*.zzz\": \"klingon\"}}");
    QTemporaryDir tmp;
    for (const char *n : {"a.cfg", "b.cfg", "t.j2", "n.txt"}) put(tmp.filePath(n), "hostname x\n");
    MainWindow w;
    CHECK(w.consoleView()->toPlainText().contains("klingon"));
    EditorWidget *a = w.openPath(tmp.filePath("a.cfg"));
    CHECK(a->mode() == "cisco_ios");
    CHECK_EQ(shown(w, "languageButton"), std::string("Cisco IOS"));
    w.openPath(tmp.filePath("n.txt"));
    CHECK_EQ(shown(w, "languageButton"), std::string("Plain Text"));
    EditorWidget *t = w.openPath(tmp.filePath("t.j2"));
    CHECK(t->mode() == "nunjucks");
    // One tab by hand; the setting then changes under the other.
    EditorWidget *b = w.openPath(tmp.filePath("b.cfg"));
    w.setLanguage(b, "yaml", false);
    CHECK(b->mode() == "yaml");
    CHECK(a->mode() == "cisco_ios");
    put(s.path, "{\"syntaxAssociations\": {\"*.cfg\": \"ini\"}}");
    CHECK(waitFor([&] { return a->mode() == "ini"; }, 8000));
    CHECK(b->mode() == "yaml");
}

TEST(language_dialog_narrows_and_can_set_every_file_of_the_kind) {
    OwnSettings s("{\"mine\": 7, \"splash\": false, \"fonts\": {\"editor\": {\"size\": 15}}}");
    QTemporaryDir tmp;
    for (const char *n : {"a.cfg", "b.cfg"}) put(tmp.filePath(n), "hostname x\n");
    MainWindow w;
    EditorWidget *a = w.openPath(tmp.filePath("a.cfg"));
    EditorWidget *b = w.openPath(tmp.filePath("b.cfg"));
    w.setLanguageDialogHandler([](LanguageDialog *d) {
        CHECK(d->mode() == "ini");
        d->field()->setText("no such language");
        CHECK(d->mode().isEmpty());
        d->field()->setText("cisco ios x");
        CHECK(d->mode() == "cisco_ios_xr");
        d->field()->setText("ios");
        CHECK(d->mode() == "cisco_ios");
        CHECK(d->forAllBox()->text().contains("*.cfg"));
        d->forAllBox()->setChecked(true);
        return true;
    });
    w.findChild<QAction *>("language")->trigger();
    CHECK(a->mode() == "cisco_ios");
    CHECK(b->mode() == "cisco_ios");
    const QJsonObject o = QJsonDocument::fromJson(get(s.path)).object();
    CHECK(o.value("syntaxAssociations").toObject().value("*.cfg").toString() == "cisco_ios");
    CHECK_EQ(o.value("mine").toInt(), 7);
    CHECK(o.value("splash") == QJsonValue(false));
    CHECK_EQ(o.value("fonts").toObject().value("editor").toObject().value("size").toInt(), 15);
}

TEST(filetypes_a_bad_value_is_reported_and_the_settings_dialog_keeps_them) {
    OwnSettings s("{\"syntaxAssociations\": {\"*.cfg\": 3}}");
    AppSettings a;
    QString err;
    CHECK(!a.load(&err));
    CHECK(err.contains("*.cfg"));
    put(s.path, "{\"syntaxAssociations\": {\"*.cfg\": \"cisco_ios\"}}");
    CHECK(a.load(&err));
    AppSettings::Values v = a.values();
    v.editor.size = 14;
    CHECK(a.write(v, &err));
    CHECK(a.fileTypes().value("*.cfg") == "cisco_ios");
    CHECK(get(s.path).contains("cisco_ios"));
}

TEST(save_as_moves_the_tab_and_leaves_the_old_file) {
    QTemporaryDir tmp;
    const QString r = QFileInfo(tmp.path()).canonicalFilePath();
    put(r + "/a.txt", "one\n");
    put(r + "/b.py", "two\n");
    MainWindow w;
    EditorWidget *ed = w.openPath(r + "/a.txt");
    ed->document()->insert({0, 0}, "x = ");
    CHECK(w.saveEditorAs(ed, r + "/new.py"));
    CHECK(get(r + "/a.txt") == "one\n");
    CHECK(get(r + "/new.py") == "x = one\n");
    CHECK(!ed->isModified());
    CHECK(w.pathOf(ed) == r + "/new.py");
    CHECK(w.editorForPath(r + "/a.txt") == nullptr);
    CHECK(ed->mode() == "python");
    CHECK(w.windowTitle().startsWith("new.py"));
    // The old file is no longer this tab's: a change to it is not news, and
    // it opens beside it.
    EditorWidget *again = w.openPath(r + "/a.txt");
    CHECK(again && again != ed);
    CHECK(again->text() == "one\n");
    // A change to the new one is.
    put(r + "/new.py", "x = three\n");
    w.fileWatch()->recheckAll();
    CHECK(waitFor([&] { return ed->text() == "x = three\n"; }, 5000));
    // Another tab's file is not written over, and neither tab changes.
    w.openPath(r + "/b.py");
    ed->document()->insert({0, 0}, "# ");
    CHECK(!w.saveEditorAs(ed, r + "/b.py"));
    CHECK(get(r + "/b.py") == "two\n");
    CHECK(w.pathOf(ed) == r + "/new.py");
    CHECK(!w.saveEditorAs(ed, r + "/no/such/folder/c.py"));
    CHECK(w.pathOf(ed) == r + "/new.py");
    CHECK(ed->isModified());
    // Its own name is a plain save.
    CHECK(w.saveEditorAs(ed, r + "/new.py"));
    CHECK(get(r + "/new.py") == "# x = three\n");
}

TEST(save_all_saves_what_changed_and_nothing_else) {
    QTemporaryDir tmp;
    const QString r = QFileInfo(tmp.path()).canonicalFilePath();
    for (const char *n : {"a.py", "b.py", "c.py"}) put(r + "/" + n);
    MainWindow w;
    auto *act = w.findChild<QAction *>("saveAll");
    for (const char *n : {"a.py", "b.py", "c.py"}) w.openPath(r + "/" + n);
    CHECK(!act->isEnabled());
    const QDateTime untouched = QFileInfo(r + "/b.py").lastModified();
    for (const char *n : {"a.py", "c.py"})
        w.editorForPath(r + "/" + n)->document()->insert({0, 0}, "# ");
    CHECK(act->isEnabled());
    act->trigger();
    CHECK(get(r + "/a.py") == "# a = 1\n");
    CHECK(get(r + "/c.py") == "# a = 1\n");
    CHECK(QFileInfo(r + "/b.py").lastModified() == untouched);
    CHECK(!act->isEnabled());
}

// --- what opens a kind of file ------------------------------------------------

namespace {
QJsonObject json(const QString &path) { return QJsonDocument::fromJson(get(path)).object(); }
}  // namespace

TEST(associations_decide_what_the_tree_opens_and_the_editor_colours) {
    OwnSettings s(R"({"fileAssociations": {"*.png": "system", "*.dat": "editor", "*.bat": "system",
                      "*.drw": "pybenchide-no-such-program --view"},
                      "syntaxAssociations": {"*.dat": "cisco_ios"}})");
    QTemporaryDir tmp;
    const QString r = QFileInfo(tmp.path()).canonicalFilePath();
    put(r + "/a.png", QByteArray("\x89PNG\0", 5));
    put(r + "/a.dat", QByteArray("hostname x\n\0", 12));
    put(r + "/a.bat", "echo hi\n");
    put(r + "/a.drw", "x\n");
    put(r + "/a.cfg", "x\n");
    MainWindow w;
    CHECK(w.openProject(r));
    QStringList system;
    w.setSystemOpener([&](const QString &p) { system << QFileInfo(p).fileName(); return true; });
    int asked = 0;
    w.setOpenQuestion([&](const QString &, bool) { ++asked; return MainWindow::OpenChoice::Cancel; });
    const auto tree = [&](const char *n) { emit w.projectTree()->fileOpenRequested(r + "/" + n); };

    tree("a.png");
    CHECK(system == QStringList{"a.png"});
    CHECK(!w.editorForPath(r + "/a.png"));
    // Not text, but it is to open here: no question, and coloured.
    tree("a.dat");
    CHECK_EQ(asked, 0);
    CHECK(w.editorForPath(r + "/a.dat") && w.editorForPath(r + "/a.dat")->mode() == "cisco_ios");
    // Opening a program with the system runs it: it comes up as text.
    tree("a.bat");
    CHECK_EQ(system.size(), 1);
    CHECK(w.editorForPath(r + "/a.bat") != nullptr);
    tree("a.drw");
    CHECK(!w.editorForPath(r + "/a.drw"));
    CHECK(w.consoleView()->toPlainText().contains("pybenchide-no-such-program could not be started"));
    // A stack frame or a search result needs the editor, whatever is set.
    CHECK(w.openPath(r + "/a.drw") != nullptr);
    // Once it is open here, the tree goes to that tab.
    w.openPath(r + "/a.cfg");
    tree("a.drw");
    CHECK(w.currentEditor() == w.editorForPath(r + "/a.drw"));

    ProjectTree *t = w.projectTree();
    t->revealPath(r + "/a.png");
    CHECK(waitFor([&] { return t->itemForPath(r + "/a.png") != nullptr; }));
    const std::unique_ptr<QMenu> png(t->buildContextMenu(t->itemForPath(r + "/a.png")));
    CHECK(png->findChild<QAction *>("treeOpenEditor") != nullptr);
    const std::unique_ptr<QMenu> cfg(t->buildContextMenu(t->itemForPath(r + "/a.cfg")));
    CHECK(cfg->findChild<QAction *>("treeOpenEditor") == nullptr);
}

#ifndef Q_OS_WIN
TEST(associations_command_gets_the_file_whole) {
    QTemporaryDir tmp;
    const QString script = tmp.filePath("viewer"), out = tmp.filePath("out"),
                  file = tmp.filePath("a $(b) 'c.txt");
    put(script, "#!/bin/sh\nout=\"$1\"; shift\nfor a in \"$@\"; do echo \"$a\"; done > \"$out.tmp\"\n"
                "mv \"$out.tmp\" \"$out\"\n");
    QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    put(file);
    const QString cmd = "\"" + script + "\" \"" + out + "\"";
    CHECK(fsutil::openWithCommand(cmd, file));
    CHECK(waitFor([&] { return QFileInfo::exists(out); }));
    CHECK(get(out) == file.toUtf8() + "\n");
    QFile::remove(out);
    CHECK(fsutil::openWithCommand(cmd + " --in={file} -x", file));
    CHECK(waitFor([&] { return QFileInfo::exists(out); }));
    CHECK(get(out) == "--in=" + file.toUtf8() + "\n-x\n");
    QString why;
    CHECK(!fsutil::openWithCommand("  ", file, &why));
    CHECK(!why.isEmpty());
}
#endif

TEST(associations_by_platform_keep_the_other_platforms) {
    const QString here = filetypes::platformKey();
    const QByteArray other = here == "mac" ? "linux" : "mac";
    OwnSettings s("{\"fileAssociations\": {\"*.a\": {\"" + here.toUtf8() + "\": \"mine\", \"" + other +
                  "\": \"theirs\"}, \"*.b\": {\"" + other + "\": \"theirs\"}, \"*.c\": \"system\"}}");
    AppSettings a;
    CHECK(a.load());
    CHECK(a.fileOpeners() == (filetypes::Map{{"*.a", "mine"}, {"*.c", "system"}}));
    AppSettings::Values v = a.values();
    v.fileOpeners = {{"*.b", "editor"}};
    CHECK(a.write(v));
    const QJsonObject o = json(s.path).value("fileAssociations").toObject();
    CHECK(o.value("*.a").toObject() == (QJsonObject{{QString(other), "theirs"}}));
    CHECK(o.value("*.b").toObject() == (QJsonObject{{QString(other), "theirs"}, {here, "editor"}}));
    CHECK(!o.contains("*.c"));
    CHECK(a.fileOpeners() == v.fileOpeners);
}

TEST(associations_that_make_no_sense_are_reported) {
    for (const char *bad : {"{\"fileAssociations\": []}", "{\"fileAssociations\": {\"*.a\": 3}}"}) {
        OwnSettings s(bad);
        AppSettings a;
        QString err;
        CHECK(!a.load(&err));
        CHECK(err.contains("fileAssociations"));
    }
}

TEST(file_types_page_sets_both_and_recolours_open_tabs) {
    OwnSettings s(R"({"mine": 7, "syntaxAssociations": {"*.zzz": "klingon"}, "fileAssociations": {"*.png": "system"}})");
    QTemporaryDir tmp;
    put(tmp.filePath("a.cfg"), "hostname x\n");
    MainWindow w;
    EditorWidget *ed = w.openPath(tmp.filePath("a.cfg"));
    CHECK(ed->mode() != "cisco_ios");
    SettingsDialog *d = w.openSettingsDialog(SettingsDialog::FileTypesTab);
    FileTypesPage *page = d->fileTypesPage();
    QTableWidget *t = page->table();
    CHECK_EQ(t->rowCount(), 2);
    CHECK(!page->isEdited());

    d->findChild<QPushButton *>("fileTypesAdd")->click();
    CHECK_EQ(t->rowCount(), 3);
    CHECK(!d->apply());  // no name yet
    CHECK(d->errorLabel()->text().contains("row 3"));
    t->item(2, FileTypesPage::Files)->setText("*.PNG");
    CHECK(!d->apply());  // there twice
    t->item(2, FileTypesPage::Files)->setText("*.cfg");
    page->syntaxBox(2)->setCurrentIndex(page->syntaxBox(2)->findData("cisco_ios"));
    t->setCurrentCell(2, FileTypesPage::Files);
    d->setBrowseHandler([](const QString &, const QString &) { return QString("/opt/My Viewer/view"); });
    d->findChild<QPushButton *>("fileTypesProgram")->click();
    CHECK(d->apply());
    CHECK(ed->mode() == "cisco_ios");  // at once, in the tab already open
    QJsonObject o = json(s.path);
    CHECK_EQ(o.value("mine").toInt(), 7);
    CHECK(o.value("syntaxAssociations").toObject() == (QJsonObject{{"*.zzz", "klingon"}, {"*.cfg", "cisco_ios"}}));
    CHECK(o.value("fileAssociations").toObject().value("*.png") == "system");
    const QString cmd = o.value("fileAssociations").toObject().value("*.cfg").toString();
    CHECK(cmd == "\"" + QDir::toNativeSeparators("/opt/My Viewer/view") + "\"");

    // The language dialog adds one while this is open and untouched.
    CHECK(w.appSettings()->setFileType("*.new", "yaml"));
    CHECK(d->apply());
    CHECK(json(s.path).value("syntaxAssociations").toObject().contains("*.new"));

    // The wheel over a box scrolls the page, and leaves the box alone.
    QWheelEvent wheel({5, 5}, {5, 5}, {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(page->syntaxBox(2), &wheel);
    CHECK(page->types().value("*.cfg") == "cisco_ios");

    t->setCurrentCell(2, FileTypesPage::Files);
    page->removeCurrent();
    CHECK(d->apply());
    CHECK(ed->mode() != "cisco_ios");
    d->reject();
}
