// tests/test_runtocursor.cpp
//
// Run to Cursor, the return value after a step out, Remove once hit, one-click
// Rerun, and ~ in a script's arguments.
//
//   walk.py    1 def double(n):      5 for i in range(4):   9 done = True
//              2     m = n * 2       6     total += i      10 print("total", total, r)
//              3     return m        7
//              4 total = 0           8 r = double(21)
#include <QAction>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <memory>
#include <ostream>

#include "breakpointdialog.h"
#include "mainwindow.h"
#include "project.h"
#include "runargs.h"
#include "testutil.h"
#include "venvutil.h"

using acedqt::EditorWidget;

namespace {

using State = DebugSession::State;

struct Walk {
    QTemporaryDir tmp;
    QString r = QFileInfo(tmp.path()).canonicalFilePath();
    QString walk = r + "/walk.py";
    QString server = r + "/server.py";
    SettingsFile settings;
    MainWindow *w = nullptr;
    int asked = 0;
    Walk() {
        put(walk, "def double(n):\n    m = n * 2\n    return m\ntotal = 0\nfor i in range(4):\n"
                  "    total += i\n\nr = double(21)\ndone = True\nprint('total', total, r)\n");
        put(server, "import time\nprint('serving', flush=True)\nwhile True:\n    time.sleep(0.05)\n");
        settings.write(toolsJson(testPython()));
        w = new MainWindow();
        w->resize(1200, 800);
        w->show();
        w->openProject(r);
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        w->setRerunConfirmation([this](const QString &) {
            ++asked;
            return true;
        });
    }
    ~Walk() {
        w->stopAll();
        waitFor([&] { return !w->isRunning(); }, 15000);
        delete w;
    }
    static void put(const QString &p, const QByteArray &d) {
        QFile f(p);
        if (f.open(QIODevice::WriteOnly)) f.write(d);
    }
    EditorWidget *open(const QString &p) { return w->openPath(p); }
    DebugSession *d(const char *key = "walk") const {
        RunInstance *i = w->runFor(QString::fromLatin1(key));
        return i ? i->debugSession() : nullptr;
    }
    // Paused, at this line of walk.py (1-based), with its frames in.
    bool at(int line) {
        return waitFor([&] {
            return d() && d()->state() == State::Stopped && !d()->lastFrames().isEmpty() &&
                   d()->lastFrames().first().line == line;
        }, 30000);
    }
    bool ended() { return waitFor([&] { return !w->isRunning(); }, 30000); }
    QString out(const char *key = "walk") const {
        RunInstance *i = w->runFor(QString::fromLatin1(key));
        return i && i->console ? i->console->toPlainText() : QString();
    }
    QAction *act(const char *n) const { return w->findChild<QAction *>(QString::fromLatin1(n)); }
};

}  // namespace

TEST(rtc_runs_to_the_cursor_and_leaves_no_breakpoint) {
    Walk t;
    EditorWidget *ed = t.open(t.walk);
    CHECK(!t.act("runToCursor")->isEnabled());  // nothing paused
    t.w->toggleBreakpoint(ed, 3);
    t.w->debugFile(t.walk);
    CHECK(t.at(4));
    ed->setCursor({8, 0});
    CHECK(t.act("runToCursor")->isEnabled());
    t.act("runToCursor")->trigger();
    CHECK(t.at(9));  // past the loop
    CHECK_EQ(MainWindow::allBreakpointRows(ed).size(), 1);
    CHECK_EQ(t.d()->sourceBreakpoints(t.walk).size(), 1);
    t.d()->resume();
    CHECK(t.ended());
    CHECK(t.out().contains("total 6 42"));
}

TEST(rtc_an_earlier_breakpoint_stops_first_and_ends_it) {
    Walk t;
    EditorWidget *ed = t.open(t.walk);
    t.w->toggleBreakpoint(ed, 3);
    t.w->toggleBreakpoint(ed, 7);
    t.w->debugFile(t.walk);
    CHECK(t.at(4));
    t.w->runToRow(ed, 9);
    CHECK(t.at(8));
    // The cursor's line was given up at that stop: Resume goes to the end.
    t.d()->resume();
    CHECK(t.ended());
}

TEST(rtc_stops_on_a_line_whose_breakpoint_would_not_and_when_muted) {
    Walk t;
    EditorWidget *ed = t.open(t.walk);
    t.w->toggleBreakpoint(ed, 3);
    ed->addLineMarker(5, EditorWidget::LineMarker::Breakpoint);
    BreakpointProps never;
    never.condition = "False";
    t.w->setBreakpointProps(ed, 5, never);
    t.w->debugFile(t.walk);
    CHECK(t.at(4));
    t.w->runToRow(ed, 5);
    CHECK(t.at(6));
    // Its condition is back: the loop's other passes do not stop there.
    CHECK_EQ(t.w->breakpointProps(ed, 5).condition.toStdString(), std::string("False"));
    t.act("muteBreakpoints")->setChecked(true);
    t.w->runToRow(ed, 9);
    CHECK(t.at(10));
    t.act("muteBreakpoints")->setChecked(false);
    t.d()->resume();
    CHECK(t.ended());
}

TEST(rtc_a_line_in_library_code_stays_paused_and_says_so) {
    Walk t;
    EditorWidget *ed = t.open(t.walk);
    t.w->toggleBreakpoint(ed, 3);
    t.w->debugFile(t.walk);
    CHECK(t.at(4));
    QString lib;
    bool answered = false;
    t.d()->evaluate("__import__('json').__file__", t.d()->lastFrames().first().id, "repl",
                    [&](DebugSession::EvalResult r) {
                        lib = r.result.mid(1, r.result.size() - 2).replace("\\\\", "\\");
                        answered = true;
                    });
    CHECK(waitFor([&] { return answered; }));
    t.d()->runTo(lib, 299);
    CHECK(waitFor([&] { return t.out().contains("library code"); }));
    CHECK(t.d()->state() == State::Stopped);
    CHECK(t.at(4));
    t.d()->resume();
    CHECK(t.ended());
}

TEST(rtc_menus_offer_it_only_while_paused) {
    Walk t;
    EditorWidget *ed = t.open(t.walk);
    {
        const std::unique_ptr<QMenu> m(t.w->buildEditorMenu(ed, QPoint(200, 10)));
        QAction *a = m->findChild<QAction *>("menuRunToCursor");
        CHECK(a && !a->isEnabled());
    }
    t.w->toggleBreakpoint(ed, 3);
    t.w->debugFile(t.walk);
    CHECK(t.at(4));
    const std::unique_ptr<QMenu> m(t.w->buildEditorMenu(ed, QPoint(200, 10)));
    QAction *a = m->findChild<QAction *>("menuRunToCursor");
    CHECK(a && a->isEnabled());
}

TEST(rtc_step_out_shows_the_return_value) {
    Walk t;
    EditorWidget *ed = t.open(t.walk);
    t.w->toggleBreakpoint(ed, 1);
    t.w->debugFile(t.walk);
    CHECK(t.at(2));
    t.d()->stepOut();
    CHECK(t.at(8));
    QTreeWidget *vars = t.w->findChild<QTreeWidget *>("variables");
    CHECK(vars != nullptr);
    if (!vars) return;
    const auto value = [&]() -> QString {
        const auto hits = vars->findItems("(return)", Qt::MatchStartsWith | Qt::MatchRecursive);
        return hits.isEmpty() ? QString() : hits.first()->text(1);
    };
    CHECK(waitFor([&] { return value() == "42"; }));
    t.d()->resume();
    CHECK(t.ended());
}

TEST(rtc_remove_once_hit) {
    BreakpointDialog dlg("x.py:1", true);
    BreakpointProps p;
    p.removeOnHit = true;
    CHECK(!p.isEmpty());
    dlg.setValues(true, p);
    CHECK(dlg.onceBox()->isChecked());
    CHECK(dlg.props() == p);
    CHECK(p.summary().contains("once"));
    dlg.logBox()->setChecked(true);  // a logpoint never stops
    CHECK(!dlg.onceBox()->isEnabled());
    dlg.logEdit()->setText("hi");
    CHECK(!dlg.props().removeOnHit);

    Walk t;
    EditorWidget *ed = t.open(t.walk);
    t.w->toggleBreakpoint(ed, 5);  // in the loop: would stop four times
    t.w->setBreakpointProps(ed, 5, p);
    t.w->debugFile(t.walk);
    CHECK(t.at(6));
    CHECK(MainWindow::allBreakpointRows(ed).isEmpty());
    CHECK(waitFor([&] { return t.d()->sourceBreakpoints(t.walk).isEmpty(); }));
    t.d()->resume();
    CHECK(t.ended());
    CHECK(t.out().contains("total 6 42"));
}

TEST(rerun_starts_the_selected_run_again_without_asking) {
    Walk t;
    CHECK(!t.act("rerun")->isEnabled());
    t.w->runFile(t.server);
    CHECK(waitFor([&] { return t.out("server").contains("serving"); }, 20000));
    CHECK(t.act("rerun")->isEnabled());
    t.act("rerun")->trigger();
    t.act("rerun")->trigger();  // twice in a hurry is still one rerun
    CHECK(waitFor([&] { return t.out("server").count("serving") == 2; }, 30000));
    CHECK_EQ(t.asked, 0);
    CHECK_EQ(t.w->runs().size(), 1);
    CHECK(t.w->runFor("server")->mode() == RunInstance::Mode::Run);
    t.w->stopAll();
    CHECK(t.ended());
    // Ended: started again. Whatever the box shows, it is the run in front.
    EditorWidget *ed = t.open(t.walk);
    t.w->toggleBreakpoint(ed, 3);
    t.w->debugFile(t.walk);
    CHECK(t.at(4));
    t.act("rerun")->trigger();
    CHECK(waitFor([&] { return t.out().count("--- debug") == 2; }, 30000));
    CHECK(t.at(4));
    CHECK_EQ(MainWindow::allBreakpointRows(ed).size(), 1);
    CHECK_EQ(t.asked, 0);
}

TEST(runargs_expand_the_home_folder_as_a_shell_does) {
    const QString home = QDir::toNativeSeparators(QDir::homePath());
    const auto one = [](const QString &s) { return runargs::split(s).join('|').toStdString(); };
    CHECK_EQ(one("~/.ssh/id_rsa"), (home + "/.ssh/id_rsa").toStdString());
    CHECK_EQ(one("-i ~/key ~"), ("-i|" + home + "/key|" + home).toStdString());
    CHECK_EQ(one("\"~/key\""), std::string("~/key"));
    CHECK_EQ(one("--key=~/x a~ ~bob/x"), std::string("--key=~/x|a~|~bob/x"));
    CHECK_EQ(one("\"two words\" ~/a"), ("two words|" + home + "/a").toStdString());
    CHECK_EQ(one("\"\"\"q\"\"\" ~/a"), ("\"q\"|" + home + "/a").toStdString());
    CHECK_EQ(runargs::split("  ").size(), 0);
    // A home folder with a space in it is still one argument.
    CHECK_EQ(runargs::split("~/a b").size(), 2);
}

TEST(runargs_quotes) {
    const auto one = [](const QString &s) { return runargs::split(s).join('|').toStdString(); };
    CHECK_EQ(one("--filter 'a b' c"), std::string("--filter|a b|c"));
    CHECK_EQ(one("--filter='a b' c"), std::string("--filter=a b|c"));
    CHECK_EQ(one("--filter=\"a b\" c"), std::string("--filter=a b|c"));
    CHECK_EQ(one("'say \"hi\"' '~/x' 'C:\\new dir\\'"),
             std::string("say \"hi\"|~/x|C:\\new dir\\"));
    CHECK_EQ(one("\"it's here\" 'x'"), std::string("it's here|x"));
    // An apostrophe, not a quote.
    CHECK_EQ(one("C:\\Users\\O'Brien\\a.txt D:\\O'Neil b"),
             std::string("C:\\Users\\O'Brien\\a.txt|D:\\O'Neil|b"));
    CHECK_EQ(one("'tis the season"), std::string("'tis|the|season"));
    // Empty ones count.
    CHECK(runargs::split("--password '' --user \"\" x") ==
          (QStringList{"--password", "", "--user", "", "x"}));
    // As before.
    CHECK_EQ(one("a\"b c\"d  \t e"), std::string("ab cd|e"));
    CHECK_EQ(one("\"open to the end"), std::string("open to the end"));
}
