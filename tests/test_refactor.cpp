// tests/test_refactor.cpp
//
// Rename and Reformat File, against a real jedi-language-server and ruff.
#include <QAction>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <ostream>

#include "aced/document.h"
#include "acedqt/editorwidget.h"
#include "editcommands.h"
#include "mainwindow.h"
#include "projecttree.h"
#include "rename.h"
#include "testutil.h"

// What QTest::keyClick() calls: the shortcuts get the key first. True when one
// took it, false when two could.
QT_BEGIN_NAMESPACE
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k,
                                               Qt::KeyboardModifiers mods,
                                               const QString &text = QString(),
                                               bool autorep = false, ushort count = 1);
QT_END_NAMESPACE

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;

namespace {

void put(const QString &path, const QByteArray &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}
QByteArray slurp(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

const char kUtil[] =
    "def helper(count):\n"            // 0
    "    total = count + 1\n"
    "    return total\n"
    "\n"
    "\n"
    "class Other:\n"
    "    def helper(self):\n"         // 6: another one
    "        return 1\n";
const char kMain[] =
    "import os\n"
    "from pkg.util import Other, helper\n"  // 1
    "\n"
    "\n"
    "# helper is explained here\n"          // 4
    "def go(thing):\n"
    "    Other().helper()\n"                // 6
    "    thing.helper()\n"                  // 7: cannot be told
    "    return helper(count=2)\n";         // 8

struct Refactor {
    QTemporaryDir dir;
    QString r;
    MainWindow w;
    explicit Refactor(int modules = 3) {
        r = QFileInfo(dir.path()).canonicalFilePath();
        put(r + "/pkg/__init__.py", "");
        put(r + "/pkg/util.py", kUtil);
        put(r + "/main.py", kMain);
        for (int i = 0; i < modules; ++i)
            put(r + QStringLiteral("/pkg/m%1.py").arg(i),
                "from pkg.util import helper\r\nx = helper(1)\r\n");
        w.pythonField()->setText(testPython());
        w.resize(1100, 800);
        w.show();
        CHECK(w.openProject(r));
        w.pythonField()->setText(testPython());
        w.restartLanguageServer();
    }
    EditorWidget *open(const QString &rel) {
        EditorWidget *ed = w.openPath(r + "/" + rel);
        CHECK(ed && waitFor([&] { return w.languageService()->isReady(); }, 60000));
        return ed;
    }
    // Answers the dialog: waits for the search, then `fn` looks and decides.
    void answer(std::function<bool(RenameDialog *)> fn) {
        w.setRenameDialogHandler([fn](RenameDialog *d) {
            CHECK(waitFor([&] { return !d->summary()->text().contains("Looking") &&
                                       !d->summary()->text().contains("Checking"); }, 60000));
            return fn(d);
        });
    }
};

bool okEnabled(RenameDialog *d) {
    return d->buttons()->button(QDialogButtonBox::Ok)->isEnabled();
}

}  // namespace

TEST(rename_finds_the_files_jedi_stops_short_of) {
    Refactor p(45);
    EditorWidget *ed = p.open("pkg/util.py");
    if (!ed) return;
    int fromJedi = -1;
    p.w.languageService()->references(ed, {0, 5}, [&](const auto &l, const QString &) {
        fromJedi = int(l.size());
    });
    CHECK(waitFor([&] { return fromJedi >= 0; }, 30000));
    CHECK(fromJedi < 93);  // why this search exists; if it fails, jedi has no limit now
    p.answer([](RenameDialog *d) {
        CHECK_EQ(d->places().size(), 1 + 2 + 45 * 2);
        d->nameField()->setText("assist");
        CHECK(okEnabled(d));
        return true;
    });
    p.w.renameSymbol(ed, {0, 5});
    CHECK(ed->text().startsWith("def assist(count):"));
    CHECK(!ed->isModified());  // it was saved, so it is saved again
    CHECK(slurp(p.r + "/pkg/util.py").contains("    def helper(self):"));
    int left = 0;
    for (int i = 0; i < 45; ++i)
        if (slurp(p.r + QStringLiteral("/pkg/m%1.py").arg(i)) !=
            "from pkg.util import assist\r\nx = assist(1)\r\n")
            ++left;
    CHECK_EQ(left, 0);
    const QByteArray m = slurp(p.r + "/main.py");
    CHECK(m.contains("import Other, assist"));
    CHECK(m.contains("return assist(count=2)"));
    CHECK(m.contains("Other().helper()"));
    CHECK(m.contains("thing.helper()"));
    CHECK(m.contains("# helper is explained"));
    // One undo step in the tab.
    ed->undoEdit();
    CHECK_EQ(ed->text().toStdString(), std::string(kUtil));
}

TEST(rename_lists_what_it_is_not_sure_of_unticked) {
    Refactor p;
    EditorWidget *ed = p.open("main.py");
    if (!ed) return;
    p.answer([](RenameDialog *d) {
        CHECK(d->summary()->text().contains("2 other uses of the word are a different helper"));
        QTreeWidgetItem *head = d->list()->topLevelItem(d->list()->topLevelItemCount() - 1);
        CHECK(head->text(0).contains("Not sure (2)"));  // the comment, and thing.helper()
        const int sure = d->places().size();
        head->child(0)->child(0)->setCheckState(0, Qt::Checked);
        CHECK_EQ(d->places().size(), sure + 1);
        d->nameField()->setText("assist");
        return true;
    });
    p.w.renameSymbol(ed, {8, 12});
    CHECK(ed->text().contains("# assist is explained"));
    CHECK(ed->text().contains("thing.helper()"));
}

TEST(rename_of_a_parameter_follows_calls_that_name_it) {
    Refactor p;
    EditorWidget *ed = p.open("pkg/util.py");
    if (!ed) return;
    p.answer([](RenameDialog *d) {
        d->nameField()->setText("total");
        CHECK(d->note()->text().contains("already used in util.py"));
        CHECK(okEnabled(d));  // a warning, not a refusal
        d->nameField()->setText("2x");
        CHECK(!okEnabled(d));
        d->nameField()->setText("class");
        CHECK(!okEnabled(d));
        d->nameField()->setText("n");
        return true;
    });
    p.w.renameSymbol(ed, {1, 14});
    CHECK(ed->text().startsWith("def helper(n):\n    total = n + 1\n"));
    CHECK(slurp(p.r + "/main.py").contains("helper(n=2)"));
}

TEST(rename_refuses_what_is_not_the_projects) {
    Refactor p;
    EditorWidget *ed = p.open("main.py");
    if (!ed) return;
    ed->document()->insert({8, 0}, "    os.getcwd()\n");
    int asked = 0;
    p.answer([&](RenameDialog *d) {
        ++asked;
        CHECK(d->summary()->text().contains("outside the project"));
        CHECK(!okEnabled(d));
        return false;
    });
    p.w.renameSymbol(ed, {8, 9});
    CHECK_EQ(asked, 1);
    p.w.renameSymbol(ed, {2, 0});   // a blank line
    p.w.renameSymbol(ed, {9, 5});   // "return"
    CHECK_EQ(asked, 1);
}

TEST(rename_changes_nothing_if_a_file_changed_meanwhile) {
    Refactor p;
    EditorWidget *ed = p.open("pkg/util.py");
    if (!ed) return;
    p.answer([&](RenameDialog *d) {
        d->nameField()->setText("assist");
        put(p.r + "/pkg/m1.py", "\n\nfrom pkg.util import helper\n");
        return true;
    });
    p.w.renameSymbol(ed, {0, 5});
    CHECK_EQ(ed->text().toStdString(), std::string(kUtil));
    CHECK_EQ(slurp(p.r + "/main.py").toStdString(), std::string(kMain));
    CHECK(slurp(p.r + "/pkg/m0.py").contains("helper"));
}

TEST(rename_leaves_a_tab_with_changes_unsaved) {
    Refactor p;
    EditorWidget *m = p.open("main.py");
    m->document()->insert({0, 0}, "# mine\n");
    EditorWidget *ed = p.open("pkg/util.py");
    if (!ed) return;
    p.answer([](RenameDialog *d) { d->nameField()->setText("assist"); return true; });
    p.w.renameSymbol(ed, {0, 5});
    CHECK(m->isModified());
    CHECK(m->text().contains("return assist(count=2)"));
    CHECK_EQ(slurp(p.r + "/main.py").toStdString(), std::string(kMain));
}

TEST(rename_replace_checks_every_place_first) {
    QByteArray t = "\xEF\xBB\xBFn = 1\r\nnn = n\n";
    CHECK(rename_::replaceAll(&t, {{0, 0}, {1, 5}}, "n", "count"));
    CHECK_EQ(t.toStdString(), std::string("\xEF\xBB\xBF" "count = 1\r\nnn = count\n"));
    const QByteArray before = t;
    CHECK(!rename_::replaceAll(&t, {{0, 0}, {1, 0}}, "count", "x"));
    CHECK(!rename_::replaceAll(&t, {{9, 0}}, "count", "x"));
    CHECK(t == before);
}

TEST(rename_knows_a_local_from_an_attribute) {
    const QStringList l = QString("class A:\n    size = 1\n    def f(self, n):\n        if n:\n"
                                  "            x = n\n        self.y = 2\nz = 3\ndef g(\n    a,\n):\n"
                                  "    pass").split('\n');
    CHECK(!rename_::isLocal(l, {1, 4}));
    CHECK(!rename_::isLocal(l, {2, 8}));
    CHECK(rename_::isLocal(l, {2, 16}));
    CHECK(rename_::isLocal(l, {4, 12}));
    CHECK(!rename_::isLocal(l, {5, 13}));
    CHECK(!rename_::isLocal(l, {6, 0}));
    CHECK(rename_::isLocal(l, {8, 4}));
}

TEST(apply_text_changes_only_the_lines_that_differ) {
    EditorWidget ed;
    const auto to = [&](const char *from, const char *text, int want) {
        ed.setText(QString::fromUtf8(from));
        CHECK_EQ(editcmd::applyText(&ed, QString::fromUtf8(text)), want);
        CHECK_EQ(ed.text().toStdString(), std::string(text));
        if (want) ed.undoEdit();
        CHECK_EQ(ed.text().toStdString(), std::string(from));
    };
    to("a\nb\nc\n", "a\nb\nc\n", 0);
    to("a\nb\nc\n", "a\nB\nc\n", 1);
    to("a\nc\n", "a\nb\nc\nd\n", 2);
    to("a\nb\nc\nd", "d", 3);
    to("a\nb\nc", "a", 2);
    to("a", "a\nb\nc", 2);
    to("", "a\nb\n", 2);
    to("a\n\n\n\n", "a\n", 3);
    to("x = 'caf\u00e9'\n", "x = 'caf\u00e8'\n", 1);
    // Any text to any other.
    unsigned s = 7;
    const auto rnd = [&](int n) { s = s * 1664525u + 1013904223u; return int((s >> 16) % n); };
    for (int i = 0; i < 400; ++i) {
        std::string t[2];
        for (std::string &x : t)
            for (int k = rnd(12); k > 0; --k) x += "ab\n\n"[rnd(4)];
        ed.setText(QString::fromStdString(t[0]));
        editcmd::applyText(&ed, QString::fromStdString(t[1]));
        CHECK_EQ(ed.text().toStdString(), t[1]);
    }
}

TEST(reformat_keeps_breakpoints_and_says_what_is_wrong) {
    Refactor p;
    put(p.r + "/f.py", "x = {  'a':1 }\ndef f( a ):\n  y = a\n  return y\nprint(f(1))\n");
    put(p.r + "/bad.py", "def f(:\n");
    EditorWidget *ed = p.w.openPath(p.r + "/f.py");
    p.w.toggleBreakpoint(ed, 2);
    p.w.toggleBreakpoint(ed, 4);
    ed->setCursor({4, 2});
    p.w.reformatFile(ed);
    CHECK(waitFor([&] { return ed->text().startsWith("x = {\"a\": 1}"); }, 20000));
    CHECK_EQ(ed->text().toStdString(),
             std::string("x = {\"a\": 1}\n\n\ndef f(a):\n    y = a\n    return y\n\n\nprint(f(1))\n"));
    const auto rows = ed->lineMarkerRows(LM::Breakpoint);
    CHECK(rows == (std::vector<int>{4, 8}));
    CHECK_EQ(ed->cursor().row, 8);
    CHECK(ed->isModified());
    ed->undoEdit();
    CHECK(ed->text().startsWith("x = {  'a':1 }\ndef f( a ):\n"));

    EditorWidget *bad = p.w.openPath(p.r + "/bad.py");
    p.w.reformatFile(bad);
    CHECK(waitFor([&] { return p.w.consoleView()->toPlainText().contains("not reformatted"); }, 20000));
    CHECK(p.w.consoleView()->toPlainText().contains("bad.py"));
    CHECK_EQ(bad->text().toStdString(), std::string("def f(:\n"));
}

TEST(rename_key_is_the_editors_in_an_editor_and_the_trees_in_the_tree) {
    Refactor p;
    EditorWidget *ed = p.open("main.py");
    if (!ed) return;
    int asked = 0;
    p.answer([&](RenameDialog *) { ++asked; return false; });
    ed->setCursor({8, 12});
    ed->setFocus();
    pump(50);
    CHECK(qt_sendShortcutOverrideEvent(ed, 0, Qt::Key_F6, Qt::ShiftModifier));
    CHECK(waitFor([&] { return asked == 1; }, 10000));
    auto *tree = p.w.findChild<ProjectTree *>();
    int fromTree = 0;
    QAction *treeKey = tree->findChild<QAction *>("treeKeyRename");
    CHECK(treeKey && treeKey->shortcutContext() != Qt::WindowShortcut);
    if (treeKey) {
        treeKey->disconnect();
        QObject::connect(treeKey, &QAction::triggered, [&] { ++fromTree; });
    }
    tree->setFocus();
    pump(50);
    CHECK(qt_sendShortcutOverrideEvent(tree, 0, Qt::Key_F6, Qt::ShiftModifier));
    CHECK_EQ(fromTree, 1);
    CHECK_EQ(asked, 1);
}

TEST(rename_dialog_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    Refactor p;
    EditorWidget *ed = p.open("main.py");
    p.answer([&](RenameDialog *d) {
        d->nameField()->setText("assist");
        d->show();
        pump(200);
        d->grab().save(shot + "-rename.png");
        return false;
    });
    p.w.renameSymbol(ed, {8, 12});
}
