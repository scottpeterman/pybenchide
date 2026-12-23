// tests/test_evaluate.cpp
//
// Debug > Evaluate Expression against a real debugpy: what the field is
// filled with, the result tree and its lazy children, errors, history, and
// Add to Watches.
#include <QAction>
#include <QComboBox>
#include <QFile>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <ostream>

#include "appstate.h"
#include "aced/document.h"
#include "mainwindow.h"
#include "testutil.h"

using acedqt::EditorWidget;

namespace {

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

bool paused(MainWindow *w) { return (w->pausedSession() != nullptr); }

void finish(MainWindow *w) {
    w->stopDebugging();
    waitFor([&] { return !w->isRunning(); }, 10000);
    delete w;
}

// sample.py paused on line 11, `s = add(s, i)`, the first time round.
struct PausedSample {
    QTemporaryDir dir;
    MainWindow *w = nullptr;
    EditorWidget *ed = nullptr;
    bool ok = false;
    PausedSample() {
        appState().remove("evaluateHistory");
        const QString path = dir.filePath("sample.py");
        QFile::copy(fixture("sample.py"), path);
        QFile(path).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        w = makeWindow();
        ed = w->openPath(path);
        if (!ed) return;
        w->toggleBreakpoint(ed, 10);
        action(w, "start")->trigger();
        ok = waitFor([&] { return paused(w) && w->currentFrameId() != 0; }, 30000);
    }
    ~PausedSample() { finish(w); }
    QTreeWidgetItem *evaluate(const QString &expr) {
        EvaluateDialog *d = w->evaluateDialog();
        d->setExpression(expr);
        Q_EMIT d->expressionBox()->lineEdit()->returnPressed();
        QTreeWidget *t = d->resultTree();
        waitFor([&] {
            return t->topLevelItemCount() == 1 && t->topLevelItem(0)->text(1) != "evaluating...";
        }, 10000);
        return t->topLevelItemCount() ? t->topLevelItem(0) : nullptr;
    }
};

}  // namespace

TEST(expression_at_takes_the_dotted_name_under_the_caret) {
    const std::string line = "    total = self.conn.host + data[0]";
    const auto at = [&](int col) { return MainWindow::expressionAt(line, col).toStdString(); };
    CHECK_EQ(at(23), std::string("self.conn.host"));  // inside "host"
    CHECK_EQ(at(17), std::string("self.conn"));       // inside "conn"
    CHECK_EQ(at(26), std::string("self.conn.host"));  // just after it
    CHECK_EQ(at(4), std::string("total"));
    CHECK_EQ(at(30), std::string("data"));
    CHECK_EQ(at(2), std::string());                    // in the indent
    CHECK_EQ(MainWindow::expressionAt("x = 3.real", 8).toStdString(), std::string("real"));
    CHECK_EQ(MainWindow::expressionAt("café.x", 7).toStdString(), std::string("café.x"));
}

TEST(evaluate_is_only_offered_while_paused) {
    auto *w = makeWindow();
    CHECK(!action(w, "evaluate")->isEnabled());
    CHECK(w->openEvaluate() == nullptr);
    delete w;
}

TEST(evaluate_fills_the_field_from_the_selection_or_the_caret) {
    PausedSample p;
    if (!p.ok) { CHECK(false); return; }
    CHECK(action(p.w, "evaluate")->isEnabled());
    // Line 8 is `    data = {"k": "v", "n": 7}`.
    p.ed->setCursor({7, 6});
    action(p.w, "evaluate")->trigger();
    EvaluateDialog *d = p.w->evaluateDialog();
    if (!d) { CHECK(false); return; }
    CHECK(d->isVisible());
    CHECK_EQ(d->expression().toStdString(), std::string("data"));
    p.ed->setSelection({{7, 11}, {7, 29}});
    action(p.w, "evaluate")->trigger();
    CHECK_EQ(d->expression().toStdString(), std::string("{\"k\": \"v\", \"n\": 7}"));
}

TEST(evaluate_shows_the_result_with_children_errors_and_history) {
    PausedSample p;
    if (!p.ok) { CHECK(false); return; }
    p.w->openEvaluate();
    QTreeWidgetItem *r = p.evaluate("data");
    if (!r) { CHECK(false); return; }
    CHECK(r->text(1).contains("'k'"));
    CHECK_EQ(r->text(2).toStdString(), std::string("dict"));
    // Opened one level, children loaded lazily.
    CHECK(waitFor([&] {
        for (int i = 0; i < r->childCount(); ++i)
            if (r->child(i)->text(0).contains("n")) return true;
        return false;
    }, 10000));
    CHECK(r->isExpanded());

    QTreeWidgetItem *e = p.evaluate("no_such_name");
    if (!e) { CHECK(false); return; }
    CHECK(e->text(1).contains("NameError"));
    CHECK_EQ(e->childCount(), 0);

    // Statements run, as in PyCharm's dialog.
    p.evaluate("s = 41");
    QTreeWidgetItem *s = p.evaluate("s + 1");
    CHECK(s && s->text(1) == "42");

    const QStringList h = p.w->evaluateDialog()->history();
    CHECK(h.size() >= 4 && h.first() == "s + 1" && h.contains("data"));
    CHECK_EQ(h.count("data"), 1);
    CHECK(appState().value("evaluateHistory").toStringList() == h);
}

TEST(evaluate_add_to_watches_and_stepping_clears_the_result) {
    PausedSample p;
    if (!p.ok) { CHECK(false); return; }
    EvaluateDialog *d = p.w->openEvaluate();
    if (!d) { CHECK(false); return; }
    d->setExpression("len(items)");
    Q_EMIT d->addWatchRequested(d->expression());
    CHECK(p.w->watchExpressions().contains("len(items)"));
    CHECK(waitFor([&] {
        QTreeWidget *wt = p.w->watchTree();
        for (int i = 0; i < wt->topLevelItemCount(); ++i)
            if (wt->topLevelItem(i)->text(0) == "len(items)") return wt->topLevelItem(i)->text(1) == "3";
        return false;
    }, 10000));
    p.evaluate("items");
    CHECK_EQ(d->resultTree()->topLevelItemCount(), 1);
    action(p.w, "stepOver")->trigger();
    CHECK(waitFor([&] { return d->resultTree()->topLevelItemCount() == 0; }, 10000));
    CHECK(d->isVisible());  // stays open across steps, as PyCharm's
    appState().remove("watches");  // not left for later cases
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-evaluate.png: the dialog with a
// dict result opened one level.
TEST(evaluate_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    PausedSample p;
    if (!p.ok) { CHECK(false); return; }
    EvaluateDialog *d = p.w->openEvaluate();
    p.evaluate("items");
    QTreeWidgetItem *r = p.evaluate("data");
    waitFor([&] { return r && r->childCount() > 1; }, 10000);
    pump(300);
    d->grab().save(shot + "-evaluate.png");
}
