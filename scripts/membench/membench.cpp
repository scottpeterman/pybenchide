// scripts/membench/membench.cpp
//
// pybenchide's own window, taken to one state after another for membench.py to
// measure. At each it prints "READY <name>" and waits for a line on stdin.
//
//   pybenchide_membench <scenario> <project> <plugins folder> <file>...
#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QPushButton>
#include <cstdio>
#include <cstdlib>

#include "acedqt/editorwidget.h"
#include "mainwindow.h"
#include "plugintab.h"

namespace {

void pump(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 20);
}

void ready(const char *name, int settleMs = 6000) {
    pump(settleMs);
    std::printf("READY %s\n", name);
    std::fflush(stdout);
    char line[8];
    if (!std::fgets(line, sizeof line, stdin)) std::_Exit(1);
}

int fail(const QString &why) {
    std::fprintf(stderr, "membench: %s\n", qPrintable(why));
    return 1;
}

int plugin(MainWindow &w, const QString &id, const QString &dir, const QString &project) {
    QString error;
    if (!w.linkPlugin(dir + "/" + id, &error)) return fail(error);
    PluginTab *tab = w.openPlugin(id);
    if (!tab) return fail(id + ": its packages are not installed");
    ready("one tab, idle");
    if (id == "markdown") {
        w.openInPlugin(id, project + "/README.md");
        ready("one tab, in use");
    } else if (id == "sqlbench") {
        tab->setHostHandler([&](const QString &method, const QJsonObject &, QJsonValue *r) {
            if (method != "host/pickFile") return false;
            *r = project + "/membench.db";
            return true;
        });
        auto *open = qobject_cast<QPushButton *>(tab->part("open"));
        auto *query = qobject_cast<acedqt::EditorWidget *>(tab->part("query"));
        auto *run = qobject_cast<QPushButton *>(tab->part("run"));
        if (!open || !query || !run) return fail("SQL Bench's screen has changed");
        open->click();
        pump(1500);
        query->setText("select * from membench");
        run->click();
        ready("one tab, in use");
    }
    for (int i = 0; i < 4; ++i) w.openPlugin(id);
    ready("five tabs");
    for (PluginTab *t : w.pluginTabs()) t->shutDown();
    ready("all closed");
    for (int i = 0; i < 20; ++i) {
        PluginTab *t = w.openPlugin(id);
        pump(1200);
        t->shutDown();
        pump(400);
    }
    ready("opened and closed 20 times");
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    Q_INIT_RESOURCE(resources);
    QApplication app(argc, argv);
    QApplication::setApplicationName("pybenchide");
    QApplication::setApplicationVersion(QStringLiteral(PYBENCHIDE_VERSION));
    const QStringList args = QApplication::arguments();
    if (args.size() < 5) return fail("run it with membench.py");
    const QString scenario = args[1], project = args[2], plugins = args[3];
    const QStringList files = args.mid(4);

    MainWindow w;
    w.resize(1600, 1000);
    w.show();
    if (scenario == "files") ready("no project");
    w.openProject(project);
    if (scenario == "files") ready("project open");
    w.openPath(files.first());
    ready("one file", 15000);

    if (scenario == "files") {
        for (const QString &f : files) w.openPath(f);
        ready("all files", 12000);
    } else if (scenario == "terminals") {
        for (int i = 0; i < 5; ++i) w.newTerminal();
        ready("five terminals");
    } else if (scenario == "debug") {
        const QString script = project + "/membench_script.py";
        QFile f(script);
        if (!f.open(QIODevice::WriteOnly)) return fail(f.errorString());
        f.write("items = list(range(10))\nprint('up')\n");
        f.close();
        auto *ed = w.openPath(script);
        if (!ed) return fail("the script did not open");
        ed->setCursor({1, 0});
        w.findChild<QAction *>("toggleBreakpoint")->trigger();
        w.findChild<QAction *>("start")->trigger();
        ready("paused at a breakpoint", 10000);
        w.stopAll();
        ready("stopped", 8000);
    } else {
        return plugin(w, scenario, plugins, project);
    }
    return 0;
}
