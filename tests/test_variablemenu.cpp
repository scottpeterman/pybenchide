// tests/test_variablemenu.cpp
//
// What the Variables, Watch and Evaluate-result context menus do: the
// expression an item evaluates to, Evaluate Expression opened on it (and
// re-centred from inside the dialog), and View Value with the whole value.
#include <QAction>
#include <QCheckBox>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "appstate.h"
#include "mainwindow.h"
#include "testutil.h"

using acedqt::EditorWidget;

namespace {

bool paused(MainWindow *w) { return (w->pausedSession() != nullptr); }

QTreeWidgetItem *childNamed(QTreeWidgetItem *parent, const QString &name) {
    for (int i = 0; i < parent->childCount(); ++i)
        if (parent->child(i)->text(0) == name) return parent->child(i);
    return nullptr;
}

// Waits for `name` under `parent`, expanding `parent` to load it.
QTreeWidgetItem *waitChild(QTreeWidgetItem *parent, const QString &name) {
    if (!parent) return nullptr;
    parent->setExpanded(true);
    QTreeWidgetItem *found = nullptr;
    waitFor([&] { return (found = childNamed(parent, name)) != nullptr; }, 10000);
    return found;
}

// values.py paused on its return line.
struct PausedValues {
    QTemporaryDir dir;
    MainWindow *w = nullptr;
    bool ok = false;
    PausedValues() {
        const QString path = dir.filePath("values.py");
        QFile::copy(fixture("values.py"), path);
        QFile(path).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        w = new MainWindow();
        w->pythonField()->setText(testPython());
        w->resize(1280, 820);
        w->show();
        EditorWidget *ed = w->openPath(path);
        if (!ed) return;
        w->toggleBreakpoint(ed, 5);
        w->findChild<QAction *>("start")->trigger();
        ok = waitFor([&] { return paused(w) && w->variablesTree()->topLevelItemCount() > 0; }, 30000);
    }
    ~PausedValues() {
        w->stopDebugging();
        waitFor([&] { return !w->isRunning(); }, 10000);
        delete w;
    }
    QTreeWidgetItem *local(const QString &name) {
        return waitChild(w->variablesTree()->topLevelItem(0), name);
    }
    QTreeWidgetItem *evalResult() {
        QTreeWidget *t = w->evaluateDialog()->resultTree();
        waitFor([&] {
            return t->topLevelItemCount() == 1 && t->topLevelItem(0)->text(1) != "evaluating...";
        }, 10000);
        return t->topLevelItemCount() ? t->topLevelItem(0) : nullptr;
    }
};

ValueViewer *latestViewer(MainWindow *w) {
    const auto all = w->findChildren<ValueViewer *>();
    return all.isEmpty() ? nullptr : all.last();
}

}  // namespace

TEST(variables_items_know_the_expression_they_evaluate_to) {
    PausedValues p;
    if (!p.ok) { CHECK(false); return; }
    QTreeWidgetItem *device = p.local("device");
    if (!device) { CHECK(false); return; }
    CHECK(p.w->expressionOf(device) == "device");
    QTreeWidgetItem *nested = waitChild(device, "'nested'");
    CHECK(nested && p.w->expressionOf(nested) == "device['nested']");
    // A group row evaluates to nothing.
    QTreeWidgetItem *special = waitChild(device, "special variables");
    CHECK(special && p.w->expressionOf(special).isEmpty());
    // A watch is its own text.
    p.w->addWatch("len(big)");
    QTreeWidget *wt = p.w->watchTree();
    CHECK(p.w->expressionOf(wt->topLevelItem(wt->topLevelItemCount() - 1)) == "len(big)");
    appState().remove("watches");
}

TEST(evaluate_from_a_variable_opens_on_it_and_recentres_from_the_result) {
    PausedValues p;
    if (!p.ok) { CHECK(false); return; }
    QTreeWidgetItem *device = p.local("device");
    if (!device) { CHECK(false); return; }
    // Variables > Evaluate Expression...
    EvaluateDialog *d = p.w->openEvaluate(p.w->expressionOf(device));
    if (!d) { CHECK(false); return; }
    QTreeWidgetItem *r = p.evalResult();
    CHECK(r && r->text(0) == "device" && r->text(1).contains("peer1"));
    // Evaluate Here on a child of the result.
    QTreeWidgetItem *nested = waitChild(r, "'nested'");
    if (!nested) { CHECK(false); return; }
    CHECK(p.w->expressionOf(nested) == "device['nested']");
    p.w->openEvaluate(p.w->expressionOf(nested));
    r = p.evalResult();
    CHECK(r && r->text(0) == "device['nested']");
    CHECK(r && r->text(1).contains("'a'"));
    CHECK(d->expression() == "device['nested']");
    CHECK(d->history().first() == "device['nested']");
    // And again, one level further down.
    QTreeWidgetItem *a = waitChild(r, "'a'");
    CHECK(a && p.w->expressionOf(a) == "device['nested']['a']");
}

TEST(view_value_shows_the_whole_value_wrapped) {
    PausedValues p;
    if (!p.ok) { CHECK(false); return; }
    QTreeWidgetItem *big = p.local("big");
    if (!big) { CHECK(false); return; }
    ValueViewer *v = p.w->viewValue(big);
    if (!v) { CHECK(false); return; }
    if (!waitFor([&] { return v->text().contains("399]"); }, 10000)) {
        CHECK(false);
        std::fprintf(stderr, "viewer: %s\nrow: %s\n", qUtf8Printable(v->text().left(300)),
                     qUtf8Printable(big->text(1).left(300)));
    }
    CHECK(v->text().startsWith("[0, 1, 2"));
    CHECK(v->view()->lineWrapMode() == QPlainTextEdit::WidgetWidth);
    // Pretty-printed by default, one element per line at this length; the
    // repr is one line.
    CHECK(v->toggleBox()->isVisible());
    CHECK(v->text().contains("\n"));
    v->toggleBox()->setChecked(false);
    CHECK(!v->text().contains("\n"));
    CHECK(v->text().endsWith("399]"));
    CHECK(v->windowTitle().contains("big"));
}

TEST(view_value_shows_a_string_as_text_or_as_its_repr) {
    PausedValues p;
    if (!p.ok) { CHECK(false); return; }
    QTreeWidgetItem *out = p.local("output");
    if (!out) { CHECK(false); return; }
    ValueViewer *v = p.w->viewValue(out);
    if (!v) { CHECK(false); return; }
    CHECK(waitFor([&] { return v->text().contains("line one\nline two\ttabbed\n"); }, 10000));
    CHECK(v->text().endsWith(QString::fromUtf8("\ncafé ✓")));
    CHECK(v->text().contains(QString(500, 'x')));
    CHECK(v->toggleBox()->isVisible());
    v->toggleBox()->setChecked(false);
    CHECK(v->text().startsWith("'line one\\nline two\\ttabbed\\n"));
    CHECK(latestViewer(p.w) == v);
    v->close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(latestViewer(p.w) == nullptr);
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-view-str.png and -view-list.png.
TEST(view_value_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    PausedValues p;
    if (!p.ok) { CHECK(false); return; }
    ValueViewer *s = p.w->viewValue(p.local("output"));
    ValueViewer *l = p.w->viewValue(p.local("big"));
    waitFor([&] { return s->text().contains("caf") && l->text().contains("399"); }, 10000);
    pump(300);
    s->grab().save(shot + "-view-str.png");
    l->grab().save(shot + "-view-list.png");
}
