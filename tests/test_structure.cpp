// tests/test_structure.cpp
//
// View > Structure against a real jedi-language-server.
#include <QAction>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTemporaryDir>

#include <memory>
#include <ostream>

#include "aced/document.h"
#include "acedqt/editorwidget.h"
#include "mainwindow.h"
#include "runinstance.h"
#include "structureview.h"
#include "testutil.h"

using acedqt::EditorWidget;

namespace {

const char kText[] =
    "import os\n"
    "from pathlib import (\n"
    "    Path,\n"
    "    PurePath as PP)\n"
    "\n"
    "LIMIT = 3\n"
    "\n"
    "class Router:\n"
    "    port = 22\n"
    "\n"
    "    def connect(self):\n"
    "        def retry():\n"
    "            pass\n"
    "        return retry\n"
    "\n"
    "    async def close(self):\n"
    "        pass\n"
    "\n"
    "def main():\n"
    "    pass\n";

std::string names(const QTreeWidgetItem *it) {
    std::string s;
    for (int i = 0; i < it->childCount(); ++i) {
        if (i) s += ' ';
        s += it->child(i)->text(0).toStdString();
        if (it->child(i)->childCount()) s += "(" + names(it->child(i)) + ")";
    }
    return s;
}

struct JediProject {
    QTemporaryDir dir;
    QString r = QFileInfo(dir.path()).canonicalFilePath();
    std::unique_ptr<MainWindow> w;
    StructureView *view = nullptr;
    EditorWidget *ed = nullptr;
    bool ok = false;
    JediProject() {
        QFile f(r + "/net.py");
        if (f.open(QIODevice::WriteOnly)) f.write(kText);
        f.close();
        QFile g(r + "/notes.md");
        if (g.open(QIODevice::WriteOnly)) g.write("# hi\n");
        g.close();
        w = std::make_unique<MainWindow>();
        w->resize(1200, 800);
        w->show();
        w->openProject(r);
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        w->restartLanguageServer();
        ed = w->openPath(r + "/net.py");
        view = w->structureView();
        w->structureDock()->toggleViewAction()->trigger();
        ok = ed && waitFor([&] { return view->topLevelItemCount() > 0; }, 60000);
    }
    std::string all() const { return names(view->invisibleRootItem()); }
    std::string selected() const {
        const auto l = view->selectedItems();
        return l.isEmpty() ? std::string() : l.first()->text(0).toStdString();
    }
};

}  // namespace

TEST(structure_lists_what_the_file_defines_not_what_it_imports) {
    MainWindow fresh;
    CHECK(!fresh.structureDock()->isVisibleTo(&fresh));  // closed until asked for
    JediProject p;
    CHECK(p.ok);
    if (!p.ok) return;
    CHECK_EQ(p.all(), std::string("LIMIT Router(port connect(retry) close) main"));
    // The caret selects the innermost, and nothing between definitions.
    p.ed->setCursor({12, 0});
    CHECK(waitFor([&] { return p.selected() == "retry"; }, 3000));
    p.ed->setCursor({4, 0});
    CHECK(waitFor([&] { return p.selected().empty(); }, 3000));
}

TEST(structure_a_click_goes_there_and_back_returns) {
    JediProject p;
    CHECK(p.ok);
    if (!p.ok) return;
    p.ed->setCursor({0, 0});
    QTreeWidgetItem *close = p.view->topLevelItem(1)->child(2);
    Q_EMIT p.view->itemClicked(close, 0);
    CHECK_EQ(p.ed->cursor().row, 15);
    CHECK_EQ(p.ed->cursor().column, 14);  // on the name, past "async def"
    CHECK(p.w->navigateBack());
    CHECK_EQ(p.ed->cursor().row, 0);
}

TEST(structure_follows_edits_and_tabs_and_keeps_what_was_collapsed) {
    JediProject p;
    CHECK(p.ok);
    if (!p.ok) return;
    p.view->topLevelItem(1)->setExpanded(false);
    p.ed->document()->insert({4, 0}, "def first():\n    pass\n");
    CHECK(waitFor([&] { return p.view->topLevelItemCount() == 4; }, 20000));
    CHECK_EQ(p.all(), std::string("first LIMIT Router(port connect(retry) close) main"));
    CHECK(!p.view->topLevelItem(2)->isExpanded());
    p.w->openPath(p.r + "/notes.md");
    CHECK(waitFor([&] { return p.view->topLevelItemCount() == 0; }, 5000));
    CHECK(p.view->message().contains("Python"));
    p.w->openPath(p.r + "/net.py");
    CHECK(waitFor([&] { return p.view->topLevelItemCount() == 4; }, 20000));
    CHECK(!p.view->topLevelItem(2)->isExpanded());
}

// A layout saved before there was a Structure dock.
TEST(structure_an_older_saved_layout_still_loads) {
    QByteArray state;
    {
        MainWindow old;
        old.resize(1200, 800);
        old.show();
        QDockWidget *d = old.structureDock();
        old.removeDockWidget(d);
        d->setParent(nullptr);
        state = old.saveState();
        d->setParent(&old);
    }
    MainWindow w;
    w.resize(1200, 800);
    w.show();
    CHECK(w.restoreState(state));
    CHECK(!w.structureDock()->isVisible());
    CHECK(w.findChild<QDockWidget *>("variablesDock")->isVisible());
    w.structureDock()->toggleViewAction()->trigger();
    CHECK(w.structureDock()->isVisible());
    CHECK(!w.structureDock()->isFloating());
    CHECK(w.dockWidgetArea(w.structureDock()) == Qt::LeftDockWidgetArea);
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-structure.png: Structure beside
// the file, a traceback with its links, and the status bar. -structure-dark
// is the same in dark.
TEST(structure_shot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    JediProject p;
    if (!p.ok) return;
    QFile f(p.r + "/poll.py");
    if (f.open(QIODevice::WriteOnly))
        f.write("import net\n\n\nclass Poller:\n    interval = 30\n\n    def __init__(self, host):\n"
                "        self.host = host\n\n    def poll(self):\n"
                "        raise TimeoutError(f\"{self.host}: no answer\")\n\n\n"
                "def main():\n    Poller(\"denver1\").poll()\n\n\nmain()\n");
    f.close();
    EditorWidget *ed = p.w->openPath(p.r + "/poll.py");
    p.w->runFile(p.r + "/poll.py");
    waitFor([&] { return p.w->currentRun() && !p.w->currentRun()->isActive() &&
                         p.w->currentRun()->console->toPlainText().contains("TimeoutError: "); });
    ed->setSelection({{10, 14}, {10, 26}});
    waitFor([&] { return p.selected() == "poll"; }, 10000);
    pump(300);
    p.w->grab().save(shot + "-structure.png");
    p.w->setAppearance(appearance::Mode::Dark);
    pump(300);
    p.w->grab().save(shot + "-structure-dark.png");
    p.w->setAppearance(appearance::Mode::System);
}
