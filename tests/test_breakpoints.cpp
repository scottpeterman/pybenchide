// tests/test_breakpoints.cpp
//
// Phase 5: breakpoint properties against a real debugpy (condition, hit count,
// logpoint), and in the window: Edit Breakpoint, enable and disable, Mute,
// exception filters, the Breakpoints window, and properties following their
// breakpoint through an adapter move and a reload from disk.
//
// tests/fixtures/sample.py, the loop these use:
//   10      for i in items:        items = [1, 2, 3]
//   11          s = add(s, i)
//   12      print("done", s)
#include <QAction>
#include <QCheckBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "breakpointdialog.h"
#include "breakpointswindow.h"
#include "debugsession.h"
#include "mainwindow.h"
#include "testutil.h"

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;
using SB = DebugSession::SourceBreakpoint;

namespace {

struct Rec {
    int stops = 0;
    bool terminated = false;
    QString out;
    QVector<DebugSession::StackFrame> frames;
    explicit Rec(DebugSession &s) {
        QObject::connect(&s, &DebugSession::stopped,
                         [this](const QString &, const QString &,
                                const QVector<DebugSession::StackFrame> &f) {
                             frames = f;
                             ++stops;
                         });
        QObject::connect(&s, &DebugSession::terminated, [this](int) { terminated = true; });
        QObject::connect(&s, &DebugSession::output,
                         [this](const QString &t, bool) { out += t; });
    }
};

QString evalIn(DebugSession *s, const QString &expr, int frameId) {
    QString r;
    bool done = false;
    s->evaluate(expr, frameId, "watch", [&](DebugSession::EvalResult e) {
        r = e.ok ? e.result : QStringLiteral("<error>");
        done = true;
    });
    waitFor([&] { return done; }, 10000);
    return r;
}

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

bool rowHas(const EditorWidget *ed, LM kind, int row) {
    const auto rows = ed->lineMarkerRows(kind);
    return std::find(rows.begin(), rows.end(), row) != rows.end();
}

void finish(MainWindow *w) {
    w->stopDebugging();
    waitFor([&] { return !w->isRunning(); }, 10000);
    delete w;
}

// Answers Edit Breakpoint as a user would: fill the fields, press OK.
void answer(MainWindow *w, const QString &cond, const QString &hit, const QString &log,
            bool enabled = true) {
    w->setBreakpointDialogHandler([=](BreakpointDialog *d) {
        d->enabledBox()->setChecked(enabled);
        d->conditionEdit()->setText(cond);
        d->hitEdit()->setText(hit);
        d->logBox()->setChecked(!log.isEmpty());
        d->logEdit()->setText(log);
        return d->okButton()->isEnabled();
    });
}

}  // namespace

// --- the session: what debugpy does with each field ------------------------

TEST(bp_session_condition_stops_only_when_true) {
    DebugSession s;
    s.setPython(testPython());
    Rec rec(s);
    const QString script = fixture("sample.py");
    s.setBreakpoints(script, QVector<SB>{SB{11, "i == 3", {}, {}}});
    CHECK(s.start(script));
    CHECK(waitFor([&] { return rec.stops >= 1; }, 30000));
    if (rec.frames.isEmpty()) { s.stop(); return; }
    CHECK_EQ(evalIn(&s, "i", rec.frames[0].id).toStdString(), std::string("3"));
    s.resume();
    CHECK(waitFor([&] { return rec.terminated; }, 30000));
    CHECK_EQ(rec.stops, 1);
    CHECK(rec.out.contains("done 6"));
}

TEST(bp_session_hit_count_stops_on_that_hit) {
    DebugSession s;
    s.setPython(testPython());
    Rec rec(s);
    const QString script = fixture("sample.py");
    s.setBreakpoints(script, QVector<SB>{SB{11, {}, "2", {}}});
    CHECK(s.start(script));
    CHECK(waitFor([&] { return rec.stops >= 1; }, 30000));
    if (rec.frames.isEmpty()) { s.stop(); return; }
    CHECK_EQ(evalIn(&s, "i", rec.frames[0].id).toStdString(), std::string("2"));
    s.resume();
    CHECK(waitFor([&] { return rec.terminated; }, 30000));
    CHECK_EQ(rec.stops, 1);
}

TEST(bp_session_hit_count_from_a_hit_on) {
    DebugSession s;
    s.setPython(testPython());
    Rec rec(s);
    const QString script = fixture("sample.py");
    s.setBreakpoints(script, QVector<SB>{SB{11, {}, ">=2", {}}});
    CHECK(s.start(script));
    CHECK(waitFor([&] { return rec.stops >= 1; }, 30000));
    if (rec.frames.isEmpty()) { s.stop(); return; }
    CHECK_EQ(evalIn(&s, "i", rec.frames[0].id).toStdString(), std::string("2"));
    s.resume();
    CHECK(waitFor([&] { return rec.stops >= 2 || rec.terminated; }, 30000));
    CHECK_EQ(rec.stops, 2);
    s.resume();
    CHECK(waitFor([&] { return rec.terminated; }, 30000));
    CHECK_EQ(rec.stops, 2);
}

TEST(bp_session_logpoint_prints_and_never_stops) {
    DebugSession s;
    s.setPython(testPython());
    Rec rec(s);
    const QString script = fixture("sample.py");
    s.setBreakpoints(script, QVector<SB>{SB{11, {}, {}, "i={i} s={s}"}});
    CHECK(s.start(script));
    // debugpy sends a logpoint's message on its own path, not through the
    // script's stdout, so the two can interleave mid-line ("done i=1 s=0" then
    // "6" was seen). Each log line is whole; the script's own output is only
    // checked for having run to the end.
    CHECK(waitFor([&] { return rec.terminated && rec.out.contains("i=3 s=3"); }, 30000));
    CHECK_EQ(rec.stops, 0);
    CHECK(rec.out.contains("i=1 s=0"));
    CHECK(rec.out.contains("i=2 s=1"));
    CHECK(rec.out.contains("done"));
}

TEST(bp_session_keeps_properties_and_reports_lines) {
    DebugSession s;
    s.setBreakpoints("/tmp/x.py", QVector<SB>{SB{9, "a", {}, {}}, SB{3, {}, "%2", {}},
                                              SB{9, "dup", {}, {}}});
    const auto got = s.sourceBreakpoints("/tmp/x.py");
    CHECK_EQ(got.size(), 2);  // one per line, the first one kept
    CHECK_EQ(got.value(0).line, 3);
    CHECK_EQ(got.value(0).hitCondition.toStdString(), std::string("%2"));
    CHECK_EQ(got.value(1).condition.toStdString(), std::string("a"));
    CHECK(s.breakpoints().value(DebugSession::normalizePath("/tmp/x.py")) == QVector<int>({3, 9}));
}

// --- the dialog -------------------------------------------------------------

TEST(bp_dialog_validates_hit_count_and_log_message) {
    CHECK(BreakpointDialog::isValidHitCondition(""));
    CHECK(BreakpointDialog::isValidHitCondition("5"));
    CHECK(BreakpointDialog::isValidHitCondition(">= 5"));
    CHECK(BreakpointDialog::isValidHitCondition("%3"));
    CHECK(BreakpointDialog::isValidHitCondition("==2"));
    CHECK(!BreakpointDialog::isValidHitCondition("abc"));
    CHECK(!BreakpointDialog::isValidHitCondition(">"));
    CHECK(!BreakpointDialog::isValidHitCondition("i > 3"));

    BreakpointDialog d("sample.py:11", true);
    CHECK(d.okButton()->isEnabled());
    d.hitEdit()->setText("abc");
    CHECK(!d.okButton()->isEnabled());
    CHECK(!d.errorLabel()->text().isEmpty());
    d.hitEdit()->setText(">=2");
    CHECK(d.okButton()->isEnabled());
    d.logBox()->setChecked(true);
    CHECK(!d.okButton()->isEnabled());  // checked, nothing to log
    d.logEdit()->setText("x={x}");
    CHECK(d.okButton()->isEnabled());
    const BreakpointProps p = d.props();
    CHECK_EQ(p.hitCondition.toStdString(), std::string(">=2"));
    CHECK_EQ(p.logMessage.toStdString(), std::string("x={x}"));
    // Unchecking drops the message, though the field keeps its text.
    d.logBox()->setChecked(false);
    CHECK(d.props().logMessage.isEmpty());
}

// --- the window -------------------------------------------------------------

TEST(bp_window_edit_breakpoint_adds_one_with_a_condition) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    answer(w, "i == 2", "", "");
    w->editBreakpoint(ed, 10);
    CHECK(rowHas(ed, LM::Breakpoint, 10));
    CHECK_EQ(w->breakpointProps(ed, 10).condition.toStdString(), std::string("i == 2"));
    CHECK(w->breakpointTip(ed, 10).contains("Condition: i == 2"));

    action(w, "start")->trigger();
    CHECK(waitFor([&] { return w->pausedSession() != nullptr; }, 30000));
    if (DebugSession *d = w->pausedSession())
        CHECK_EQ(evalIn(d, "i", w->currentFrameId()).toStdString(), std::string("2"));
    action(w, "start")->trigger();  // resume: no more stops
    CHECK(waitFor([&] { return !w->isRunning(); }, 30000));
    CHECK(w->runConsole()->toPlainText().contains("done 6"));
    delete w;
}

TEST(bp_window_cancel_adds_nothing_and_remove_removes) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    w->setBreakpointDialogHandler([](BreakpointDialog *) { return false; });
    w->editBreakpoint(ed, 10);
    CHECK(MainWindow::allBreakpointRows(ed).isEmpty());

    answer(w, "i > 1", "", "");
    w->editBreakpoint(ed, 10);
    CHECK(rowHas(ed, LM::Breakpoint, 10));
    w->setBreakpointDialogHandler([](BreakpointDialog *d) {
        const auto *rm = d->findChild<QPushButton *>("bpRemove");
        CHECK(rm != nullptr);
        if (rm) const_cast<QPushButton *>(rm)->click();
        return d->removeRequested();
    });
    w->editBreakpoint(ed, 10);
    CHECK(MainWindow::allBreakpointRows(ed).isEmpty());
    // Its properties went with it: a new one on the row starts plain.
    w->toggleBreakpoint(ed, 10);
    CHECK(w->breakpointProps(ed, 10).isEmpty());
    delete w;
}

TEST(bp_window_disabled_breakpoint_does_not_stop) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    w->toggleBreakpoint(ed, 10);
    w->setBreakpointEnabled(ed, 10, false);
    CHECK(rowHas(ed, LM::DisabledBreakpoint, 10));
    CHECK(!MainWindow::isBreakpointEnabled(ed, 10));
    CHECK(w->sourceBreakpoints(ed).isEmpty());
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return !w->isRunning(); }, 30000));
    CHECK(w->runConsole()->toPlainText().contains("done 6"));
    // Still there, still disabled, and enabling brings it back.
    CHECK(rowHas(ed, LM::DisabledBreakpoint, 10));
    w->setBreakpointEnabled(ed, 10, true);
    CHECK(rowHas(ed, LM::Breakpoint, 10));
    CHECK_EQ(w->sourceBreakpoints(ed).size(), 1);
    delete w;
}

TEST(bp_window_enabling_while_running_reaches_the_run) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    w->toggleBreakpoint(ed, 1);   // in add(): stops first
    w->toggleBreakpoint(ed, 11);  // print("done"), disabled for now
    w->setBreakpointEnabled(ed, 11, false);
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return w->pausedSession() != nullptr; }, 30000));
    w->toggleBreakpoint(ed, 1);   // off
    w->setBreakpointEnabled(ed, 11, true);
    pump(400);  // the coalesced setBreakpoints
    action(w, "start")->trigger();
    CHECK(waitFor([&] {
        return w->pausedSession() && rowHas(ed, LM::ExecutionPoint, 11);
    }, 30000));
    finish(w);
}

TEST(bp_window_mute_keeps_breakpoints_and_stops_at_none) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    w->toggleBreakpoint(ed, 1);
    w->toggleBreakpoint(ed, 10);
    QAction *mute = action(w, "muteBreakpoints");
    CHECK(mute != nullptr);
    if (!mute) { delete w; return; }
    auto *label = w->findChild<QLabel *>("breakpointsMutedLabel");
    CHECK(label != nullptr && label->isHidden());
    mute->setChecked(true);
    CHECK(label && !label->isHidden());
    CHECK(w->sourceBreakpoints(ed).isEmpty());
    CHECK(w->breakpointTip(ed, 1).contains("muted"));
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return !w->isRunning(); }, 30000));
    CHECK(w->runConsole()->toPlainText().contains("done 6"));
    CHECK_EQ(MainWindow::allBreakpointRows(ed).size(), 2);
    mute->setChecked(false);
    CHECK(label && label->isHidden());
    CHECK_EQ(w->sourceBreakpoints(ed).size(), 2);
    delete w;
}

TEST(bp_window_logpoint_prints_to_the_run_tab) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    answer(w, "", "", "adding {i}");
    w->editBreakpoint(ed, 10);
    CHECK(w->breakpointTip(ed, 10).startsWith("Logpoint"));
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return !w->isRunning(); }, 30000));
    const QString out = w->runConsole()->toPlainText();
    CHECK(out.contains("adding 1"));
    CHECK(out.contains("adding 3"));
    CHECK(out.contains("exited with code 0"));
    delete w;
}

TEST(bp_window_properties_follow_an_adapter_move) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    answer(w, "True", "", "");
    w->editBreakpoint(ed, 3);  // line 4 is blank: debugpy moves it
    action(w, "start")->trigger();
    CHECK(waitFor([&] { return !MainWindow::allBreakpointRows(ed).contains(3); }, 30000));
    const auto rows = MainWindow::allBreakpointRows(ed);
    CHECK_EQ(rows.size(), 1);
    if (!rows.isEmpty())
        CHECK_EQ(w->breakpointProps(ed, rows[0]).condition.toStdString(), std::string("True"));
    finish(w);
}

TEST(bp_window_properties_survive_a_reload_from_disk) {
    Workspace ws;
    const QString path = ws.copy("sample.py");
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(path);
    if (!ed) { CHECK(false); delete w; return; }
    answer(w, "i == 3", "", "");
    w->editBreakpoint(ed, 10);
    w->toggleBreakpoint(ed, 1);
    w->setBreakpointEnabled(ed, 1, false);
    CHECK(w->reloadFromDisk(ed));
    CHECK(rowHas(ed, LM::Breakpoint, 10));
    CHECK(rowHas(ed, LM::DisabledBreakpoint, 1));
    CHECK_EQ(w->breakpointProps(ed, 10).condition.toStdString(), std::string("i == 3"));
    delete w;
}

TEST(bp_window_editor_menus_offer_edit_and_disable) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    pump(50);
    ed->setCursor(aced::Position{10, 4});
    const QPoint inText(ed->viewport()->width() / 2,
                        static_cast<int>((ed->screenLineForRow(10) + 0.5) * ed->lineHeight()));
    {
        std::unique_ptr<QMenu> m(w->buildEditorMenu(ed, inText));
        auto *edit = m->findChild<QAction *>("menuEditBreakpoint");
        CHECK(edit && edit->text().startsWith("Add Conditional"));
        CHECK(m->findChild<QAction *>("menuEnableBreakpoint") == nullptr);
    }
    w->toggleBreakpoint(ed, 10);
    {
        std::unique_ptr<QMenu> m(w->buildEditorMenu(ed, inText));
        auto *en = m->findChild<QAction *>("menuEnableBreakpoint");
        CHECK(en && en->text() == "Disable Breakpoint");
        if (en) en->trigger();
        CHECK(rowHas(ed, LM::DisabledBreakpoint, 10));
    }
    {
        std::unique_ptr<QMenu> m(w->buildEditorMenu(ed, inText));
        auto *en = m->findChild<QAction *>("menuEnableBreakpoint");
        CHECK(en && en->text() == "Enable Breakpoint");
        auto *edit = m->findChild<QAction *>("menuEditBreakpoint");
        CHECK(edit && edit->text().startsWith("Edit Breakpoint"));
    }
    delete w;
}

TEST(bp_window_exception_filters_follow_the_three_toggles) {
    auto *w = makeWindow();
    CHECK(w->exceptionFilters() == QStringList({"uncaught"}));
    action(w, "breakOnRaised")->setChecked(true);
    w->userUncaughtExceptionsAction()->setChecked(true);
    CHECK(w->exceptionFilters() == QStringList({"raised", "uncaught", "userUnhandled"}));
    w->uncaughtExceptionsAction()->setChecked(false);
    CHECK(w->exceptionFilters() == QStringList({"raised", "userUnhandled"}));
    delete w;
}

TEST(bp_breakpoints_window_lists_toggles_and_removes) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    w->toggleBreakpoint(ed, 1);
    answer(w, "i == 2", ">=1", "");
    w->editBreakpoint(ed, 10);
    action(w, "viewBreakpoints")->trigger();
    BreakpointsWindow *bw = w->breakpointsWindow();
    CHECK(bw != nullptr);
    if (!bw) { delete w; return; }
    QTreeWidget *t = bw->tree();
    CHECK_EQ(t->topLevelItemCount(), 1);
    QTreeWidgetItem *file = t->topLevelItem(0);
    CHECK_EQ(file->text(0).toStdString(), std::string("sample.py"));
    CHECK_EQ(file->childCount(), 2);
    if (file->childCount() < 2) { delete w; return; }
    CHECK_EQ(file->child(0)->text(0).toStdString(), std::string("Line 2"));
    CHECK_EQ(file->child(1)->text(0).toStdString(), std::string("Line 11"));
    CHECK(file->child(1)->text(1).contains("if i == 2"));
    CHECK(file->child(1)->text(1).contains("hit >=1"));

    // Unchecking disables it in the editor. The list is rebuilt, but not
    // before setCheckState() returns: Qt still uses the item after
    // itemChanged, and deleting it there crashed on Windows now and then.
    bool rebuiltInside = false;
    const auto conn = QObject::connect(t->model(), &QAbstractItemModel::modelReset, t,
                                       [&] { rebuiltInside = true; });
    file->child(0)->setCheckState(0, Qt::Unchecked);
    CHECK(!rebuiltInside);
    CHECK(waitFor([&] { return rebuiltInside; }, 5000));
    QObject::disconnect(conn);
    CHECK(rowHas(ed, LM::DisabledBreakpoint, 1));
    CHECK(t->topLevelItem(0)->child(0)->checkState(0) == Qt::Unchecked);

    // A toggle in the editor shows up in the list.
    w->toggleBreakpoint(ed, 6);
    CHECK_EQ(t->topLevelItem(0)->childCount(), 3);

    // The checkboxes and the actions follow each other.
    bw->muteBox()->setChecked(true);
    CHECK(w->breakpointsMuted());
    w->muteBreakpointsAction()->setChecked(false);
    CHECK(!bw->muteBox()->isChecked());
    bw->userUncaughtBox()->setChecked(true);
    CHECK(w->exceptionFilters().contains("userUnhandled"));

    // Remove one, then all.
    t->setCurrentItem(t->topLevelItem(0)->child(1));  // line 7
    bw->removeButton()->click();
    CHECK(!rowHas(ed, LM::Breakpoint, 6));
    CHECK_EQ(t->topLevelItem(0)->childCount(), 2);
    bw->removeAllButton()->click();
    CHECK(MainWindow::allBreakpointRows(ed).isEmpty());
    CHECK_EQ(t->topLevelItemCount(), 0);
    delete w;
}

TEST(bp_breakpoints_window_drops_a_closed_tab) {
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    w->toggleBreakpoint(ed, 10);
    w->showBreakpointsWindow();
    CHECK_EQ(w->breakpointsWindow()->tree()->topLevelItemCount(), 1);
    for (QTabWidget *tw : w->findChildren<QTabWidget *>())
        if (tw->indexOf(ed) >= 0) Q_EMIT tw->tabCloseRequested(tw->indexOf(ed));
    CHECK_EQ(w->breakpointsWindow()->tree()->topLevelItemCount(), 0);
    delete w;
}

// PYBENCHIDE_SHOT=/tmp/shot: /tmp/shot-bp-dialog.png (Edit Breakpoint with a
// condition and a log message) and /tmp/shot-bp-window.png (the Breakpoints
// window over three breakpoints, one disabled). No-op without the variable.
TEST(bp_screenshots) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    Workspace ws;
    auto *w = makeWindow();
    EditorWidget *ed = w->openPath(ws.copy("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    w->toggleBreakpoint(ed, 1);
    w->toggleBreakpoint(ed, 6);
    w->setBreakpointEnabled(ed, 6, false);
    answer(w, "i == 2", ">=1", "");
    w->editBreakpoint(ed, 10);
    w->setBreakpointDialogHandler([&](BreakpointDialog *d) {
        d->logBox()->setChecked(true);
        d->logEdit()->setText("i is {i}, s is {s}");
        d->show();
        pump(200);
        d->grab().save(shot + "-bp-dialog.png");
        return false;
    });
    w->editBreakpoint(ed, 10);
    w->showBreakpointsWindow();
    pump(300);
    w->breakpointsWindow()->grab().save(shot + "-bp-window.png");
    pump(100);
    w->grab().save(shot + "-bp-editor.png");
    delete w;
}
