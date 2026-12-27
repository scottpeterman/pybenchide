// tests/test_editormenu.cpp
//
// The editor's right-click menu: what it offers for a Python file and for
// anything else, the caret following the click unless it lands in the
// selection, the clipboard entries' state, Add to Watches and Evaluate taking
// the dotted name that was clicked, Add / Remove Breakpoint on the clicked
// row, the marker lane's own menu, and Run / Debug of the file.
//
//   demo.py
//   0 import sys
//   1 class Conn:
//   2     host = "peer1"
//   3 conn = Conn()
//   4 name = conn.host
//   5 print(name, sys.argv[1:])
//   6 total = conn.host + conn.host + conn.host + conn.host
#include <QAction>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTemporaryDir>

#include <ostream>

#include "acedqt/editorwidget.h"
#include "aced/document.h"
#include "appearance.h"
#include "mainwindow.h"
#include "project.h"
#include "testutil.h"
#include "venvutil.h"

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;

inline std::ostream &operator<<(std::ostream &o, const QString &s) {
    return o << s.toStdString();
}
inline std::ostream &operator<<(std::ostream &o, const QStringList &l) {
    return o << l.join(", ").toStdString();
}
inline std::ostream &operator<<(std::ostream &o, const QVector<int> &v) {
    for (int i : v) o << i << ' ';
    return o;
}

namespace {

void put(const QString &path, const QByteArray &data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(data);
}

// The viewport point of a document position, without moving the caret.
QPoint pointAt(EditorWidget *ed, aced::Position at) {
    const aced::Position keep = ed->cursor();
    const bool hadSel = ed->hasSelection();
    const aced::Range sel = ed->selection();
    ed->setCursor(at);
    const QRect r = static_cast<QWidget *>(ed)->inputMethodQuery(Qt::ImCursorRectangle).toRect();
    if (hadSel) ed->setSelection(sel);
    else ed->setCursor(keep);
    return QPoint(r.left() + 3, r.center().y());
}

// A viewport point in the marker lane beside `row`.
QPoint lanePoint(EditorWidget *ed, int row) {
    const qreal lh = ed->lineHeight();
    const int line = ed->screenLineForRow(row) - ed->verticalScrollBar()->value();
    const qreal y = line * lh + lh / 2;
    for (qreal x = 0; x < 100; x += 1.0)
        if (ed->markerLaneRowAt(QPointF(x, y)) == row) return QPoint(int(x) + 2, int(y));
    return QPoint(-1, -1);
}

QStringList names(QMenu *m) {
    QStringList out;
    for (QAction *a : m->actions())
        if (!a->isSeparator()) out << a->objectName();
    return out;
}

QAction *find(QMenu *m, const char *name) {
    for (QAction *a : m->actions())
        if (a->objectName() == QLatin1String(name)) return a;
    return nullptr;
}

struct Win {
    QTemporaryDir t;
    QString root, demo, notes;
    SettingsFile settings;
    MainWindow *w = nullptr;
    EditorWidget *ed = nullptr;
    bool ok = false;
    explicit Win(bool project = true) {
        root = QDir(t.path()).canonicalPath();
        demo = root + "/demo.py";
        notes = root + "/notes.txt";
        put(demo,
            "import sys\nclass Conn:\n    host = \"peer1\"\nconn = Conn()\nname = conn.host\n"
            "print(name, sys.argv[1:])\n"
            "total = conn.host + conn.host + conn.host + conn.host\n");
        put(notes, "plain words\n");
        settings.write(toolsJson(testPython()));
        w = new MainWindow();
        w->resize(1200, 800);
        w->show();
        if (project && !w->openProject(root)) return;
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        ed = w->openPath(demo);
        ok = ed != nullptr;
        pump(50);
    }
    ~Win() {
        if (!w) return;
        w->stopAll();
        waitFor([&] { return !w->isRunning(); }, 15000);
        delete w;
    }
    std::unique_ptr<QMenu> menuAt(aced::Position at) {
        return std::unique_ptr<QMenu>(w->buildEditorMenu(ed, pointAt(ed, at)));
    }
};

}  // namespace

TEST(editor_menu_offers_run_debug_edit_navigate_and_debugger_entries) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    auto m = win.menuAt({4, 2});
    const QStringList n = names(m.get());
    // In PyCharm's order: run the file, the clipboard, code, the debugger.
    CHECK_EQ(n, QStringList({"menuRunFile", "menuDebugFile", "cut", "copy", "paste", "selectAll",
                             "toggleComment", "menuGoToDefinition", "menuFindReferences",
                             "menuRename", "menuReformat",
                             "menuToggleBreakpoint", "menuEditBreakpoint", "menuRunToCursor", "menuEvaluate",
                             "menuAddWatch"}));
    CHECK_EQ(find(m.get(), "menuRunFile")->text(), QStringLiteral("Run 'demo.py'"));
    CHECK_EQ(find(m.get(), "menuDebugFile")->text(), QStringLiteral("Debug 'demo.py'"));
    // Not paused: Evaluate is greyed; a watch can be added for later.
    CHECK(!find(m.get(), "menuEvaluate")->isEnabled());
    CHECK(find(m.get(), "menuAddWatch")->isEnabled());
    // Nothing selected: Cut and Copy greyed, as in the Edit menu.
    CHECK(!find(m.get(), "cut")->isEnabled());
    CHECK(!find(m.get(), "copy")->isEnabled());
}

TEST(editor_menu_for_a_text_file_has_no_run_or_python_entries) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    EditorWidget *txt = win.w->openPath(win.notes);
    if (!txt) { CHECK(false); return; }
    std::unique_ptr<QMenu> m(win.w->buildEditorMenu(txt, pointAt(txt, {0, 2})));
    const QStringList n = names(m.get());
    CHECK(!n.contains("menuRunFile"));
    CHECK(!n.contains("menuDebugFile"));
    CHECK(!n.contains("menuGoToDefinition"));
    CHECK(n.contains("copy"));
    CHECK(n.contains("menuToggleBreakpoint"));
}

TEST(editor_menu_moves_the_caret_unless_the_click_is_in_the_selection) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    EditorWidget *ed = win.ed;
    // "conn.host" on row 4 selected; a right-click inside keeps it.
    ed->setSelection({{4, 7}, {4, 16}});
    auto inside = win.menuAt({4, 10});
    CHECK(ed->hasSelection());
    CHECK(find(inside.get(), "copy")->isEnabled());
    CHECK(find(inside.get(), "cut")->isEnabled());
    CHECK_EQ(find(inside.get(), "menuAddWatch")->text(), QStringLiteral("Add 'conn.host' to Watches"));
    // Outside: the selection goes and the caret is where the click was.
    auto outside = win.menuAt({0, 3});
    CHECK(!ed->hasSelection());
    CHECK_EQ(ed->cursor().row, 0);
    CHECK(!find(outside.get(), "copy")->isEnabled());
}

TEST(editor_menu_read_only_tab_refuses_the_edits) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    win.ed->setReadOnly(true);
    win.ed->setSelection({{0, 0}, {0, 6}});
    auto m = win.menuAt({0, 2});
    CHECK(find(m.get(), "copy")->isEnabled());  // copying is still fine
    CHECK(!find(m.get(), "cut")->isEnabled());
    CHECK(!find(m.get(), "paste")->isEnabled());
    CHECK(!find(m.get(), "toggleComment")->isEnabled());
    win.ed->setReadOnly(false);
}

TEST(editor_menu_add_to_watches_takes_the_dotted_name_clicked) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    // On "host" in "name = conn.host": the qualifier comes along.
    auto m = win.menuAt({4, 13});
    QAction *watch = find(m.get(), "menuAddWatch");
    CHECK_EQ(watch->text(), QStringLiteral("Add 'conn.host' to Watches"));
    watch->trigger();
    CHECK(win.w->watchExpressions().contains("conn.host"));
    // A long name is shortened in the label, not in the watch.
    win.ed->setSelection({{6, 8}, {6, 53}});
    auto m2 = win.menuAt({6, 10});
    QAction *longWatch = find(m2.get(), "menuAddWatch");
    CHECK(longWatch->text().contains("..."));
    longWatch->trigger();
    CHECK(win.w->watchExpressions().contains("conn.host + conn.host + conn.host + conn.host"));
    // Several lines selected: nothing to watch.
    win.ed->setSelection({{3, 0}, {4, 5}});
    auto m3 = win.menuAt({3, 2});
    CHECK(!find(m3.get(), "menuAddWatch")->isEnabled());
}

TEST(editor_menu_toggles_the_breakpoint_on_the_clicked_row) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    EditorWidget *ed = win.ed;
    ed->setCursor({0, 0});
    auto m = win.menuAt({4, 2});
    QAction *bp = find(m.get(), "menuToggleBreakpoint");
    CHECK_EQ(bp->text(), QStringLiteral("Add Breakpoint"));
    bp->trigger();
    CHECK_EQ(MainWindow::breakpointLines(ed), QVector<int>({4}));
    auto again = win.menuAt({4, 6});
    CHECK_EQ(find(again.get(), "menuToggleBreakpoint")->text(), QStringLiteral("Remove Breakpoint"));
    find(again.get(), "menuToggleBreakpoint")->trigger();
    CHECK(MainWindow::breakpointLines(ed).isEmpty());
}

TEST(editor_menu_in_the_marker_lane_is_the_rows_breakpoint_entries) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    EditorWidget *ed = win.ed;
    const QPoint pt = lanePoint(ed, 3);
    CHECK(pt.x() >= 0);
    std::unique_ptr<QMenu> m(win.w->buildEditorMenu(ed, pt));
    CHECK_EQ(names(m.get()), QStringList({"menuLaneBreakpoint", "menuEditBreakpoint", "menuLaneRunTo"}));
    CHECK_EQ(find(m.get(), "menuLaneBreakpoint")->text(), QStringLiteral("Add Breakpoint"));
    const aced::Position before = ed->cursor();
    find(m.get(), "menuLaneBreakpoint")->trigger();
    CHECK_EQ(MainWindow::breakpointLines(ed), QVector<int>({3}));
    // The lane does not move the caret.
    CHECK(ed->cursor() == before);
    std::unique_ptr<QMenu> m2(win.w->buildEditorMenu(ed, pt));
    CHECK_EQ(find(m2.get(), "menuLaneBreakpoint")->text(), QStringLiteral("Remove Breakpoint"));
    // With one there: Disable and Edit as well.
    CHECK_EQ(names(m2.get()), QStringList({"menuLaneBreakpoint", "menuEnableBreakpoint",
                                           "menuEditBreakpoint", "menuLaneRunTo"}));
}

TEST(editor_menu_debug_file_starts_it_and_evaluate_follows_the_pause) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    win.ed->addLineMarker(5, LM::Breakpoint);
    auto m = win.menuAt({0, 0});
    find(m.get(), "menuDebugFile")->trigger();
    CHECK(waitFor([&] { return w->pausedSession() != nullptr; }, 30000));
    RunInstance *r = w->runFor("demo");
    CHECK(r && r->mode() == RunInstance::Mode::Debug);
    CHECK_EQ(w->project()->currentRun, QStringLiteral("demo"));  // selected, as from the tree
    // Paused: Evaluate on the clicked name opens the dialog on it.
    auto paused = win.menuAt({4, 13});
    QAction *eval = find(paused.get(), "menuEvaluate");
    CHECK(eval->isEnabled());
    CHECK_EQ(eval->text(), QStringLiteral("Evaluate 'conn.host'..."));
    eval->trigger();
    CHECK(w->evaluateDialog() != nullptr);
    if (w->evaluateDialog()) CHECK_EQ(w->evaluateDialog()->expression(), QStringLiteral("conn.host"));
    w->stopAll();
    CHECK(waitFor([&] { return !w->isRunning(); }, 15000));
}

TEST(editor_menu_run_file_runs_it_without_the_debugger) {
    Win win;
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    win.ed->addLineMarker(5, LM::Breakpoint);  // ignored by Run
    auto m = win.menuAt({0, 0});
    find(m.get(), "menuRunFile")->trigger();
    RunInstance *r = w->runFor("demo");
    CHECK(r && r->mode() == RunInstance::Mode::Run);
    CHECK(waitFor([&] { return !w->isRunning(); }, 20000));
    CHECK(r && r->console->toPlainText().contains("peer1"));
    CHECK(r && r->console->toPlainText().contains("exited with code 0"));
}

TEST(editor_menu_without_a_project_runs_the_file_by_path) {
    Win win(false);
    CHECK(win.ok);
    if (!win.ok) return;
    MainWindow *w = win.w;
    auto m = win.menuAt({0, 0});
    find(m.get(), "menuRunFile")->trigger();
    CHECK(waitFor([&] { return w->runFor(win.demo) && !w->isRunning(); }, 20000));
    RunInstance *r = w->runFor(win.demo);
    CHECK(r && r->console->toPlainText().contains("peer1"));
}

// PYBENCHIDE_SHOT=/tmp/shot, under Xvfb with QT_QPA_PLATFORM=xcb, writes
// /tmp/shot-editor-menu.png: the menu open on a name, paused, in the dark
// appearance. It grabs the screen, since the menu is its own window.
TEST(editor_menu_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty() || QGuiApplication::platformName() != QLatin1String("xcb")) return;
    Win win;
    if (!win.ok) return;
    MainWindow *w = win.w;
    w->setAppearance(appearance::Mode::Dark);
    win.ed->addLineMarker(5, LM::Breakpoint);
    auto start = win.menuAt({0, 0});
    find(start.get(), "menuDebugFile")->trigger();
    waitFor([&] { return w->pausedSession() != nullptr; }, 30000);
    pump(400);
    const QPoint vp = pointAt(win.ed, {4, 13});
    std::unique_ptr<QMenu> m(w->buildEditorMenu(win.ed, vp));
    m->popup(win.ed->viewport()->mapToGlobal(vp));
    pump(500);
    QGuiApplication::primaryScreen()->grabWindow(0).save(shot + "-editor-menu.png");
    m->close();
    w->setAppearance(appearance::Mode::System);
}
