// tests/test_readme.cpp
//
// PYBENCHIDE_SHOT=/path/prefix renders the README's feature screenshots from
// the netdemo project (tests/fixtures/netdemo): <prefix>-terminal.png,
// -completion.png, -hover.png, -references.png, -evaluate.png,
// -hover-value.png, -runs.png, -editor-menu.png and -runconfigs.png.
// Without it the case does nothing.
//
// Run it under Xvfb with QT_QPA_PLATFORM=xcb (README-Claude-Sandbox.md): the
// shots are taken from the screen, not the window, so tooltips, the
// completion list and separate dialogs are in them; offscreen has no screen
// to grab and falls back to the window alone.
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScreen>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "appstate.h"
#include "aced/document.h"
#include "mainwindow.h"
#include "runconfigdialog.h"
#include "terminaltab.h"
#include "testutil.h"

using acedqt::EditorWidget;

namespace {

void put(const QString &path, const QByteArray &data) {
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(data);
}

void key(EditorWidget *ed, int k, const QString &text = QString()) {
    QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier, text);
    QCoreApplication::sendEvent(ed, &e);
    pump(30);
}

void type(EditorWidget *ed, const QString &s) {
    for (const QChar ch : s) key(ed, ch.toUpper().unicode(), QString(ch));
}

QPoint pointAt(EditorWidget *ed, aced::Position at) {
    ed->setCursor(at);
    const QRect r = static_cast<QWidget *>(ed)->inputMethodQuery(Qt::ImCursorRectangle).toRect();
    return QPoint(r.left() + 3, r.center().y());
}

// The screen inside `area` (global coordinates), or the window alone where
// there is no screen to grab.
void shoot(QWidget *w, const QString &file, const QRect &area = QRect()) {
    pump(500);
    QScreen *s = QGuiApplication::primaryScreen();
    const QRect r = area.isValid() ? area : w->frameGeometry();
    QPixmap px = QGuiApplication::platformName() == QLatin1String("offscreen")
                     ? QPixmap()
                     : s->grabWindow(0, r.x(), r.y(), r.width(), r.height());
    if (px.isNull()) px = w->grab();
    px.save(file);
}

}  // namespace

TEST(readme_feature_screenshots) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    QTemporaryDir t;
    const QString r = QDir(t.path()).canonicalPath() + "/netdemo";
    QDir().mkpath(r + "/tests");
    QFile::copy(fixture("netdemo/inventory.py"), r + "/inventory.py");
    QFile(r + "/inventory.py").setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    put(r + "/tests/test_inventory.py", "from inventory import summarise\n");
    put(r + "/README.md", "# netdemo\n");
    // Polls the devices until stopped: the Run beside the paused debug run.
    put(r + "/poller.py",
        "import time\n"
        "for i in range(1, 100000):\n"
        "    print(f'poll {i}: 4 interfaces, 3 up', flush=True)\n"
        "    time.sleep(0.5)\n");

    qputenv("SHELL", "/bin/bash");
    MainWindow w;
    w.move(0, 0);
    w.resize(1400, 860);
    w.show();
    // Dark by default, as the README shows them; PYBENCHIDE_SHOT_APPEARANCE=light
    // for the light set.
    w.setAppearance(qEnvironmentVariable("PYBENCHIDE_SHOT_APPEARANCE") == "light"
                        ? appearance::Mode::Light
                        : appearance::Mode::Dark);
    w.setDiagnosticsDelay(50);
    CHECK(w.openProject(r));
    w.pythonField()->setText(testPython());
    w.restartLanguageServer();  // see test_language.cpp
    EditorWidget *ed = w.openPath(r + "/inventory.py");
    if (!ed || !waitFor([&] { return w.languageService()->isReady(); }, 60000)) {
        CHECK(false);
        return;
    }
    CodeAssist *ca = w.codeAssist();
    ca->setAutoPopup(0, 0);
    aced::Document *doc = ed->document();
    ed->scrollToRow(0);

    // A terminal tab in the project root.
    if (TerminalTab *term = w.newTerminal()) {
        // After the prompt, so the command is not echoed twice.
        waitFor([&] { return term->text().contains("netdemo"); }, 10000);
        pump(300);
        term->send("ls -1 && python3 -c 'import sys; print(sys.version.split()[0])'\r");
        waitFor([&] { return term->text().contains("inventory.py"); }, 10000);
        shoot(&w, shot + "-terminal.png");
    }
    w.bottomPanel()->setCurrentIndex(0);

    // Completion: `report.` on a new line in summarise().
    const int end17 = static_cast<int>(doc->line(17).size());
    doc->insert({17, end17}, "\n    ");
    ed->setCursor({18, 4});
    ed->setFocus();
    type(ed, "report.");
    waitFor([&] { return ca->completionVisible(); }, 15000);
    shoot(&w, shot + "-completion.png");
    key(ed, Qt::Key_Escape);
    doc->remove({{17, end17}, {18, static_cast<int>(doc->line(18).size())}});
    ed->setModified(false);

    // Hover documentation: list.append on line 21.
    {
        const QPoint pt = pointAt(ed, {20, 23});
        ca->hoverAt(ed, pt, ed->viewport()->mapToGlobal(pt));
        waitFor([&] { return ca->lastHover().contains("Append"); }, 15000);
        shoot(&w, shot + "-hover.png");
        ca->hidePopups();
    }

    // Find References on classify.
    w.findReferences(ed, {10, 6});
    waitFor([&] { return w.referencesView()->topLevelItemCount() > 0; }, 15000);
    shoot(&w, shot + "-references.png");
    Q_EMIT w.bottomPanel()->tabCloseRequested(w.bottomPanel()->indexOf(w.referencesView()));

    // Paused on the third pass through the loop: Evaluate Expression on
    // report, and View Value on INTERFACES.
    w.toggleBreakpoint(ed, 21);  // report["jumbo"] += jumbo
    int stops = 0;
    const auto paused = [&] { return (w.pausedSession() != nullptr); };
    w.findChild<QAction *>("start")->trigger();
    // The run's session exists once it has started.
    QObject::connect(w.session(), &DebugSession::stopped, [&] { ++stops; });
    CHECK(waitFor([&] { return stops == 1 && paused(); }, 30000));
    for (int want = 2; want <= 3; ++want) {
        w.findChild<QAction *>("start")->trigger();
        CHECK(waitFor([&] { return stops == want && paused(); }, 15000));
    }
    waitFor([&] { return w.variablesTree()->topLevelItemCount() > 0; }, 10000);
    w.variablesTree()->setColumnWidth(0, 150);

    // Hover a live value.
    {
        const QPoint pt = pointAt(ed, {21, 10});
        ca->hoverAt(ed, pt, ed->viewport()->mapToGlobal(pt));
        waitFor([&] { return ca->lastHover().startsWith("report = "); }, 15000);
        shoot(&w, shot + "-hover-value.png");
        ca->hidePopups();
    }

    if (EvaluateDialog *d = w.openEvaluate("report")) {
        QTreeWidget *rt = d->resultTree();
        waitFor([&] { return rt->topLevelItemCount() == 1 && rt->topLevelItem(0)->childCount() > 2; }, 15000);
        d->resize(620, 400);
        d->move(760, 70);
        w.addWatch("INTERFACES");
        QTreeWidget *wt = w.watchTree();
        QTreeWidgetItem *iface = nullptr;
        waitFor([&] {
            for (int i = 0; i < wt->topLevelItemCount(); ++i)
                if (wt->topLevelItem(i)->text(0) == "INTERFACES" && !wt->topLevelItem(i)->text(1).isEmpty())
                    iface = wt->topLevelItem(i);
            return iface != nullptr;
        }, 10000);
        if (ValueViewer *v = iface ? w.viewValue(iface) : nullptr) {
            v->resize(700, 260);
            v->move(240, 540);
            waitFor([&] { return v->text().contains("Loopback0"); }, 10000);
            v->raise();
        }
        d->raise();
        shoot(&w, shot + "-evaluate.png", QRect(0, 0, 1400, 860));
        d->close();
        for (QWidget *tw : QApplication::topLevelWidgets())
            if (qobject_cast<ValueViewer *>(tw)) tw->close();
    }

    // Run and Debug side by side: the poller under Run while inventory stays
    // paused, inventory's tab in front with the panes on it.
    {
        RunInstance *inv = w.currentRun();
        w.runFile(r + "/poller.py");
        RunInstance *poller = w.runFor("poller");
        waitFor([&] { return poller && poller->console->toPlainText().count("poll ") >= 4; }, 15000);
        w.selectRun(inv);
        w.openPath(r + "/inventory.py");
        waitFor([&] { return w.variablesTree()->topLevelItemCount() > 0; }, 10000);
        shoot(&w, shot + "-runs.png");
    }

    // The editor's right-click menu on report, while paused.
    {
        const QPoint vp = pointAt(ed, {21, 10});
        std::unique_ptr<QMenu> m(w.buildEditorMenu(ed, vp));
        m->popup(ed->viewport()->mapToGlobal(vp));
        shoot(&w, shot + "-editor-menu.png");
        m->close();
    }
    w.stopAll();
    waitFor([&] { return !w.isRunning(); }, 10000);

    // Run/Debug Configurations, over the window, with two configurations.
    if (Project *p = w.project()) {
        p->runConfigs = {{"inventory", r + "/inventory.py", "--site denver -v", QString(), QString()},
                         {"tests", r + "/tests/test_inventory.py", "", QString(), QString()}};
        w.selectRunConfig("inventory");
        // Through the Args box, as a user would; selecting again stores it.
        w.argsField()->setText("--site denver -v");
        w.selectRunConfig("inventory");
        if (EvaluateDialog *d = w.evaluateDialog()) d->close();
        for (QWidget *tw : QApplication::topLevelWidgets())
            if (qobject_cast<ValueViewer *>(tw)) tw->close();
        RunConfigDialog dlg(*p, QString(), &w);
        dlg.show();
        dlg.move(w.geometry().center() - QPoint(380, 190));
        pump(400);
        shoot(&w, shot + "-runconfigs.png", QRect(0, 0, 1400, 860));
    }
    w.setAppearance(appearance::Mode::System);
    appState().remove("watches");
}
