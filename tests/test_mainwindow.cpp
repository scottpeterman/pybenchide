// tests/test_mainwindow.cpp
//
// The window driven the way a user drives it -- lane clicks, the F-key
// actions, the watch box -- against a real debugpy, checking what ends up in
// the editor and the docks.
#include <cstdio>

#include <QAction>
#include <QMenu>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "mainwindow.h"
#include "testutil.h"

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;

namespace {

// A copy per test: the window saves files before running, and breakpoints
// that the adapter moves are written back to the markers.
struct Workspace {
    QTemporaryDir dir;
    QString copy(const char *name) {
        const QString dst = dir.filePath(QString::fromUtf8(name));
        QFile::copy(fixture(name), dst);
        QFile(dst).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        return dst;
    }
};

MainWindow *makeWindow() {
    auto *w = new MainWindow();
    w->pythonField()->setText(testPython());
    w->resize(1280, 820);
    w->show();
    return w;
}

QAction *action(MainWindow *w, const char *name) {
    return w->findChild<QAction *>(QString::fromUtf8(name));
}

void clickLane(EditorWidget *ed, int row) {
    const qreal lh = ed->lineHeight();
    const int line = ed->screenLineForRow(row) - ed->verticalScrollBar()->value();
    const qreal y = line * lh + lh / 2;
    for (qreal x = 0; x < 100; x += 1.0) {
        if (ed->markerLaneRowAt(QPointF(x, y)) != row) continue;
        const QPointF pt(x + 2, y);
        QMouseEvent press(QEvent::MouseButtonPress, pt, pt, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(ed->viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pt, pt, Qt::LeftButton, Qt::NoButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(ed->viewport(), &release);
        return;
    }
    CHECK(false);  // lane not found
}

bool rowHas(const EditorWidget *ed, LM kind, int row) {
    const auto rows = ed->lineMarkerRows(kind);
    return std::find(rows.begin(), rows.end(), row) != rows.end();
}

QTreeWidgetItem *child(QTreeWidgetItem *parent, const QString &name) {
    for (int i = 0; i < parent->childCount(); ++i)
        if (parent->child(i)->text(0) == name) return parent->child(i);
    return nullptr;
}

bool paused(MainWindow *w) { return (w->pausedSession() != nullptr); }

void finish(MainWindow *w) {
    w->stopDebugging();
    waitFor([&] { return !w->isRunning(); }, 10000);
    delete w;
}

}  // namespace

TEST(a_lane_click_and_f9_toggle_breakpoints) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    CHECK(ed != nullptr);
    if (!ed) { delete w; return; }
    CHECK(ed->markerLaneVisible());
    clickLane(ed, 10);
    CHECK(rowHas(ed, LM::Breakpoint, 10));
    clickLane(ed, 10);
    CHECK(!rowHas(ed, LM::Breakpoint, 10));
    ed->setCursor({6, 0});
    action(w, "toggleBreakpoint")->trigger();
    CHECK(rowHas(ed, LM::Breakpoint, 6));
    CHECK_EQ(MainWindow::breakpointLines(ed).size(), 1);
    delete w;
}

TEST(a_debug_run_shows_where_it_stopped_and_what_is_in_scope) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    clickLane(ed, 10);  // line 11: s = add(s, i)
    w->addWatch("s * 10");
    w->addWatch("data['n']");

    action(w, "start")->trigger();
    CHECK(waitFor([&] { return paused(w); }, 30000));
    if (!paused(w)) { finish(w); return; }

    // The arrow and the band on the stopped line, the breakpoint still there.
    CHECK(rowHas(ed, LM::ExecutionPoint, 10));
    CHECK(rowHas(ed, LM::Breakpoint, 10));
    CHECK_EQ(ed->cursor().row, 10);
    CHECK(w->stackView()->count() >= 2);
    CHECK(w->stackView()->item(0)->text().startsWith("main"));

    // Locals open on their own and list the frame's names.
    QTreeWidget *vars = w->variablesTree();
    CHECK(waitFor([&] {
        return vars->topLevelItemCount() > 0 && child(vars->topLevelItem(0), "items");
    }, 10000));
    QTreeWidgetItem *items = vars->topLevelItemCount() ? child(vars->topLevelItem(0), "items")
                                                       : nullptr;
    if (items) {
        CHECK_EQ(items->text(1).toStdString(), std::string("[1, 2, 3]"));
        items->setExpanded(true);
        CHECK(waitFor([&] { return child(items, "1") != nullptr; }, 10000));
    }

    QTreeWidget *watch = w->watchTree();
    CHECK(waitFor([&] { return watch->topLevelItem(0)->text(1) == "0"; }, 10000));
    CHECK(waitFor([&] { return watch->topLevelItem(1)->text(1) == "7"; }, 10000));

    // Into add(): the arrow moves to line 2 and the stack grows.
    action(w, "stepInto")->trigger();
    CHECK(waitFor([&] { return paused(w) && rowHas(ed, LM::ExecutionPoint, 1); }, 15000));
    CHECK(!rowHas(ed, LM::ExecutionPoint, 10));
    CHECK(w->stackView()->item(0)->text().startsWith("add"));
    // s is not a local of add(): the watch says so instead of going stale.
    CHECK(waitFor([&] { return watch->topLevelItem(0)->text(1).contains("s"); }, 10000));

    // Selecting the caller frame moves the band and the variables, not the
    // arrow.
    w->stackView()->setCurrentRow(1);
    CHECK(waitFor([&] {
        return vars->topLevelItemCount() > 0 && child(vars->topLevelItem(0), "items");
    }, 10000));
    CHECK(rowHas(ed, LM::ExecutionPoint, 1));

    // Continue to the breakpoint's next hit, then run out.
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return paused(w) && rowHas(ed, LM::ExecutionPoint, 10); }, 15000));
    CHECK(waitFor([&] { return watch->topLevelItem(0)->text(1) == "10"; }, 10000));
    clickLane(ed, 10);  // remove it while paused
    CHECK(!rowHas(ed, LM::Breakpoint, 10));
    pump(400);          // let the coalesced setBreakpoints go out
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return !w->isRunning(); }, 30000));
    CHECK(w->runConsole()->toPlainText().contains("done 6"));
    CHECK(w->runConsole()->toPlainText().contains("exited with code 0"));
    // Nothing left behind in the editor or the docks.
    CHECK(ed->lineMarkerRows(LM::ExecutionPoint).empty());
    CHECK_EQ(w->stackView()->count(), 0);
    CHECK_EQ(vars->topLevelItemCount(), 0);
    delete w;
}

TEST(a_breakpoint_the_adapter_moves_moves_in_the_editor) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    clickLane(ed, 3);  // line 4 is blank
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return !rowHas(ed, LM::Breakpoint, 3); }, 30000));
    CHECK_EQ(MainWindow::breakpointLines(ed).size(), 1);
    CHECK(MainWindow::breakpointLines(ed).value(0) != 3);
    finish(w);
}

TEST(the_repl_evaluates_in_the_selected_frame) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    clickLane(ed, 10);
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return paused(w); }, 30000));
    w->replField()->setText("sum(items) * 2");
    emit w->replField()->returnPressed();
    CHECK(waitFor([&] { return w->runConsole()->toPlainText().contains("\n12\n"); }, 10000));
    finish(w);
}

TEST(an_uncaught_exception_pauses_on_the_raising_line) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("raise.py"));
    if (!ed) { CHECK(false); delete w; return; }
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return paused(w); }, 30000));
    CHECK(rowHas(ed, LM::ExecutionPoint, 1));
    CHECK(w->runConsole()->toPlainText().contains("exception"));
    // Shot for eyeballing, when asked for.
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (!shot.isEmpty()) w->grab().save(shot + "-exception.png");
    finish(w);
}

TEST(window_screenshot_when_asked) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { delete w; return; }
    clickLane(ed, 10);
    clickLane(ed, 6);
    w->addWatch("s * 10");
    w->addWatch("len(data)");
    action(w, "start")->trigger();
    waitFor([&] { return paused(w); }, 30000);
    action(w, "start")->trigger();  // second stop at line 11
    waitFor([&] { return paused(w) && rowHas(ed, LM::ExecutionPoint, 10); }, 30000);
    action(w, "stepInto")->trigger();
    waitFor([&] { return paused(w) && rowHas(ed, LM::ExecutionPoint, 1); }, 30000);
    w->stackView()->setCurrentRow(0);
    QTreeWidget *vars = w->variablesTree();
    waitFor([&] { return vars->topLevelItemCount() > 0 && vars->topLevelItem(0)->childCount() > 1; }, 10000);
    pump(500);
    w->grab().save(shot + ".png");
    finish(w);
}

TEST(log_debugger_traffic_shows_the_dap_messages_in_their_own_tab) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    clickLane(ed, 10);
    CHECK(w->bottomPanel()->indexOf(w->debugLogView()) < 0);
    action(w, "logTraffic")->setChecked(true);
    // After Messages and Problems.
    CHECK_EQ(w->bottomPanel()->indexOf(w->debugLogView()), 2);
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return paused(w); }, 30000));
    const QString log = w->debugLogView()->toPlainText();
    CHECK(log.contains(">>> {"));
    CHECK(log.contains("\"command\":\"initialize\""));
    CHECK(log.contains("<<< {"));
    // Incoming is shown as debugpy sent it, which puts a space after colons.
    CHECK(log.contains("\"stopped\""));
    // The run's tab keeps the program's output and the app's notes about it.
    const QString console = w->runConsole()->toPlainText();
    CHECK(!console.contains(">>> {"));
    // debugpy's own log files are a separate switch now (Write debugpy Log
    // Files): its launcher writes the program's whole environment there.
    CHECK(!console.contains("debugpy logs: "));
    action(w, "logTraffic")->setChecked(false);  // not left on for later cases
    CHECK(w->bottomPanel()->indexOf(w->debugLogView()) < 0);
    finish(w);
}

// Editing keys belong to the editor. A window-level shortcut on one of them
// takes it from every editor in the window: Qt's standard Back binding on
// Windows includes bare Backspace, and Navigate > Back made Backspace print
// "Nowhere to go back to" instead of deleting. Checked on every platform, so
// the Windows run is the one that would catch it.
TEST(no_action_takes_an_editing_key_from_the_editor) {
    MainWindow w;
    const QList<QKeySequence> editing{QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::Key_Delete),
                                      QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Tab)};
    for (QAction *a : w.findChildren<QAction *>()) {
        // A WidgetShortcut fires only with the focus on the widget it is on,
        // so it can never take a key from an editor unless it is on one. The
        // Edit menu's Indent and Unindent (Tab, Shift+Tab, on no widget but a
        // menu) and the project tree's Delete are both of that kind. Anything
        // else with an editing key is the bug.
        bool scoped = a->shortcutContext() == Qt::WidgetShortcut;
        for (QObject *o : a->associatedObjects())
            if (qobject_cast<EditorWidget *>(o)) scoped = false;
        if (scoped) continue;
        for (const QKeySequence &k : a->shortcuts()) {
            if (editing.contains(k)) {
                std::fprintf(stderr, "    %s has %s\n", qUtf8Printable(a->objectName()),
                             qUtf8Printable(k.toString()));
                CHECK(false);
            }
        }
    }
}
