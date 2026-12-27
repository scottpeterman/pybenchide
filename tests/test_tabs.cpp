// tests/test_tabs.cpp
//
// The tab menu and Reopen Closed Tab, files that are not text, Duplicate in
// the tree, word wrap and the editor's zoom.
#include <QAction>
#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QMenu>
#include <QTabWidget>
#include <QTemporaryDir>

#include <memory>
#include <ostream>

#include "aced/document.h"
#include "acedqt/editorwidget.h"
#include "appstate.h"
#include "fsutil.h"
#include "mainwindow.h"
#include "projecttree.h"
#include "testutil.h"

using acedqt::EditorWidget;
using OpenChoice = MainWindow::OpenChoice;

namespace {

void put(const QString &path, const QByteArray &text = "a = 1\nb = 2\nc = 3\n") {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

struct Tabs {
    QTemporaryDir tmp;
    QString r = QFileInfo(tmp.path()).canonicalFilePath();
    MainWindow w;
    QTabWidget *bar = nullptr;
    Tabs() {
        for (const char *n : {"a.py", "b.py", "c.py", "d.py"}) {
            put(r + "/" + n);
            w.openPath(r + "/" + n);
        }
        for (QTabWidget *t : w.findChildren<QTabWidget *>())
            if (t->indexOf(w.currentEditor()) >= 0) bar = t;
    }
    std::string names() const {
        QStringList l;
        for (int i = 0; i < bar->count(); ++i) l << bar->tabText(i);
        return l.join(' ').toStdString();
    }
    void pick(int tab, const char *name) {
        const std::unique_ptr<QMenu> m(w.buildTabMenu(tab));
        QAction *a = m ? m->findChild<QAction *>(QString::fromLatin1(name)) : nullptr;
        CHECK(a != nullptr);
        if (a) a->trigger();
    }
};

}  // namespace

TEST(tabs_menu_closes_others_right_and_all) {
    Tabs t;
    CHECK(t.bar != nullptr);
    if (!t.bar) return;
    t.pick(1, "tabCloseRight");  // the tab clicked, not the one in front
    CHECK_EQ(t.names(), std::string("a.py b.py"));
    {
        const std::unique_ptr<QMenu> m(t.w.buildTabMenu(1));
        CHECK(!m->findChild<QAction *>("tabCloseRight")->isEnabled());
        CHECK(m->findChild<QAction *>("tabCloseOthers")->isEnabled());
    }
    t.pick(1, "tabCloseOthers");
    CHECK_EQ(t.names(), std::string("b.py"));
    t.pick(0, "tabCloseAll");
    CHECK_EQ(t.bar->count(), 0);
    CHECK(t.w.buildTabMenu(-1) == nullptr);
}

TEST(tabs_unsaved_changes_are_asked_about_once_and_cancel_closes_nothing) {
    Tabs t;
    for (const char *n : {"b.py", "c.py"})
        t.w.editorForPath(t.r + "/" + n)->document()->insert({0, 0}, "# ");
    CHECK(t.w.editorForPath(t.r + "/b.py")->isModified());
    int asked = 0;
    QStringList named;
    bool answer = false;
    t.w.setDiscardConfirmation([&](const QStringList &names) {
        ++asked;
        named = names;
        return answer;
    });
    t.pick(0, "tabCloseOthers");
    CHECK_EQ(asked, 1);
    CHECK_EQ(named.join(' ').toStdString(), std::string("b.py c.py"));
    CHECK_EQ(t.bar->count(), 4);
    answer = true;
    t.pick(0, "tabCloseOthers");
    CHECK_EQ(asked, 2);
    CHECK_EQ(t.names(), std::string("a.py"));
}

TEST(tabs_reopen_brings_back_the_last_closed_with_its_caret) {
    Tabs t;
    auto *act = t.w.findChild<QAction *>("reopenClosedTab");
    CHECK(!act->isEnabled());
    t.w.editorForPath(t.r + "/b.py")->setCursor({2, 1});
    t.pick(1, "tabClose");
    t.pick(1, "tabClose");  // c.py
    CHECK_EQ(t.names(), std::string("a.py d.py"));
    QFile::remove(t.r + "/c.py");
    CHECK(act->isEnabled());
    act->trigger();  // c.py is gone from disk: b.py
    CHECK_EQ(t.w.pathOf(t.w.currentEditor()).toStdString(), (t.r + "/b.py").toStdString());
    CHECK_EQ(t.w.currentEditor()->cursor().row, 2);
    CHECK_EQ(t.w.currentEditor()->cursor().column, 1);
    CHECK(!act->isEnabled());
    CHECK(!t.w.reopenClosedTab());
    // Loose tabs join a project that is opened, and closed ones with them;
    // from one project to another they do not follow.
    CHECK(t.w.openProject(t.r));
    t.pick(0, "tabClose");
    CHECK(act->isEnabled());
    QTemporaryDir other;
    CHECK(t.w.openProject(other.path()));
    CHECK(!act->isEnabled());
}

TEST(files_binary_and_program_are_told_apart) {
    QTemporaryDir tmp;
    put(tmp.filePath("a.bin"), QByteArray("ab\0cd", 5));
    put(tmp.filePath("doc.pdf"), "%PDF-1.7 no NUL yet");
    put(tmp.filePath("empty.txt"), "");
    put(tmp.filePath("page.svg"), "<svg/>");
    CHECK(fsutil::isBinaryFile(tmp.filePath("a.bin")));
    CHECK(fsutil::isBinaryFile(tmp.filePath("doc.pdf")));
    CHECK(!fsutil::isBinaryFile(tmp.filePath("empty.txt")));
    CHECK(!fsutil::isBinaryFile(tmp.filePath("page.svg")));
    CHECK(!fsutil::isBinaryFile(tmp.filePath("not there")));
    CHECK(fsutil::isProgram("C:/x/setup.EXE"));
    CHECK(fsutil::isProgram("run.bat"));
    CHECK(!fsutil::isProgram(tmp.filePath("doc.pdf")));
}

TEST(files_binary_asks_and_opens_only_when_told_to) {
    QTemporaryDir tmp;
    const QString r = QFileInfo(tmp.path()).canonicalFilePath();
    put(r + "/data.bin", QByteArray("ab\0cd\n", 6));
    put(r + "/big.log", QByteArray(11 * 1024 * 1024, 'x').replace(100, 1, "\n"));
    put(r + "/app.py");
    MainWindow w;
    int asked = 0;
    bool binary = false;
    OpenChoice answer = OpenChoice::Cancel;
    w.setOpenQuestion([&](const QString &, bool b) {
        ++asked;
        binary = b;
        return answer;
    });
    CHECK(w.openPath(r + "/app.py") != nullptr);
    CHECK_EQ(asked, 0);
    CHECK(w.openPath(r + "/data.bin") == nullptr);
    CHECK_EQ(asked, 1);
    CHECK(binary);
    CHECK(w.openPath(r + "/big.log") == nullptr);
    CHECK_EQ(asked, 2);
    CHECK(!binary);
    CHECK_EQ(w.findChildren<EditorWidget *>().size(), 1);
    answer = OpenChoice::AsText;
    CHECK(w.openPath(r + "/data.bin") != nullptr);
    CHECK(w.openPath(r + "/data.bin") != nullptr);  // already open: not asked
    CHECK_EQ(asked, 3);
}

TEST(tree_duplicate_makes_a_copy_beside_the_original) {
    QTemporaryDir tmp;
    const QString r = QFileInfo(tmp.path()).canonicalFilePath();
    put(r + "/pkg/a.py", "one\n");
    MainWindow w;
    CHECK(w.openProject(r));
    ProjectTree *tree = w.projectTree();
    tree->revealPath(r + "/pkg/a.py");
    CHECK(waitFor([&] { return tree->itemForPath(r + "/pkg/a.py") != nullptr; }));
    const std::unique_ptr<QMenu> m(tree->buildContextMenu(tree->itemForPath(r + "/pkg/a.py")));
    CHECK(m->findChild<QAction *>("treeOpenSystem") != nullptr);
    m->findChild<QAction *>("treeDuplicate")->trigger();
    CHECK(waitFor([&] { return !tree->isTransferring(); }));
    const QStringList files = QDir(r + "/pkg").entryList(QDir::Files);
    CHECK_EQ(files.size(), 2);
    const QString copy = files.value(0) == "a.py" ? files.value(1) : files.value(0);
    QFile f(r + "/pkg/" + copy);
    CHECK(f.open(QIODevice::ReadOnly) && f.readAll() == "one\n");
    CHECK(copy.endsWith(".py"));
    // A folder too, and it offers no system app.
    const std::unique_ptr<QMenu> d(tree->buildContextMenu(tree->itemForPath(r + "/pkg")));
    CHECK(d->findChild<QAction *>("treeOpenSystem") == nullptr);
    d->findChild<QAction *>("treeDuplicate")->trigger();
    CHECK(waitFor([&] { return !tree->isTransferring(); }));
    // By name: .pybenchide is there too, and Windows does not call it hidden.
    CHECK_EQ(QDir(r).entryList({"pkg*"}, QDir::Dirs).size(), 2);
    CHECK(tree->duplicatePath(r) == nullptr);
}

namespace {
const char kFolds[] =
    "def one(\n"           // 0
    "    a,\n"
    "):\n"
    "    if a:\n"          // 3
    "        return 1\n"
    "    return 2\n"
    "\n"
    "def two():\n"         // 7
    "    return 3\n";
}  // namespace

TEST(folding_menu_folds_the_editor_in_front) {
    Tabs t;
    put(t.r + "/f.py", kFolds);
    EditorWidget *ed = t.w.openPath(t.r + "/f.py");
    const auto pick = [&](const char *name) { t.w.findChild<QAction *>(name)->trigger(); };
    ed->setCursor({4, 0});
    pick("fold");                          // from inside: the block around it
    CHECK(ed->isFolded(3) && !ed->isFolded(0));
    pick("unfold");
    CHECK(!ed->isFolded(3));
    pick("foldAll");
    CHECK(ed->isFolded(0) && ed->isFolded(7));
    pick("unfoldAll");
    CHECK_EQ(ed->screenLineCount(), ed->document()->lineCount());
}

TEST(closed_folds_come_back_with_the_project) {
    QTemporaryDir t;
    const QString r = QFileInfo(t.path()).canonicalFilePath();
    put(r + "/f.py", kFolds);
    put(r + "/g.py", kFolds);
    {
        MainWindow w;
        w.openProject(r);
        for (const char *n : {"/f.py", "/g.py"}) {
            EditorWidget *ed = w.openPath(r + n);
            ed->foldRow(3);
            ed->foldRow(0);
        }
        w.close();
    }
    put(r + "/g.py", QByteArray("import os\n") + kFolds);  // changed meanwhile
    MainWindow w;
    w.openProject(r);
    EditorWidget *f = w.editorForPath(r + "/f.py"), *g = w.editorForPath(r + "/g.py");
    CHECK(f && g);
    if (!f || !g) return;
    CHECK(f->isFolded(0) && f->isFolded(3) && !f->isFolded(7));
    CHECK_EQ(g->screenLineCount(), g->document()->lineCount());
}

TEST(closed_folds_follow_their_lines_through_a_reload) {
    Tabs t;
    put(t.r + "/f.py", kFolds);
    EditorWidget *ed = t.w.openPath(t.r + "/f.py");
    ed->foldRow(0);
    ed->foldRow(7);
    put(t.r + "/f.py", QByteArray("import os\nimport sys\n") + kFolds);
    CHECK(waitFor([&] { return ed->text().startsWith("import os"); }, 5000));
    CHECK(ed->isFolded(2) && ed->isFolded(9));
    CHECK(!ed->isFolded(0));
}

TEST(view_wrap_and_zoom_apply_to_every_tab_and_are_remembered) {
    Tabs t;
    auto *wrap = t.w.findChild<QAction *>("wordWrap");
    EditorWidget *a = t.w.editorForPath(t.r + "/a.py"), *d = t.w.currentEditor();
    const double base = QFontInfo(d->editorFont()).pointSizeF();
    CHECK(!a->softWrap());
    wrap->setChecked(true);
    CHECK(a->softWrap() && d->softWrap());
    t.w.findChild<QAction *>("zoomIn")->trigger();
    t.w.findChild<QAction *>("zoomIn")->trigger();
    CHECK(qAbs(a->editorFont().pointSizeF() - (base + 2)) < 0.6);
    CHECK_EQ(t.w.editorZoom(), 2);
    {
        MainWindow next;  // the next start
        put(t.r + "/e.py");
        EditorWidget *e = next.openPath(t.r + "/e.py");
        CHECK(e && e->softWrap());
        CHECK_EQ(next.editorZoom(), 2);
        CHECK(e && qAbs(e->editorFont().pointSizeF() - (base + 2)) < 0.6);
    }
    t.w.setEditorZoom(-500);
    CHECK(a->editorFont().pointSizeF() >= 6);
    const int least = t.w.editorZoom();
    t.w.findChild<QAction *>("zoomIn")->trigger();  // back at once, not 490 presses later
    CHECK_EQ(t.w.editorZoom(), least + 1);
    t.w.findChild<QAction *>("zoomReset")->trigger();
    CHECK_EQ(t.w.editorZoom(), 0);
    CHECK(qAbs(a->editorFont().pointSizeF() - base) < 0.6);
    wrap->setChecked(false);  // not left on for later cases
}
