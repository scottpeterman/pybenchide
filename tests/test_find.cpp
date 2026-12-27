// tests/test_find.cpp
//
// Ported from anyeditqt app/tests/test_find.cpp with the bar itself; the
// read-only and window cases at the end are this repo's.
//
// The find bar against a real EditorWidget. The search itself is tested without
// Qt in core/tests/test_search.cpp; what is tested here is the part that only
// exists once there is a widget: what gets selected, what gets highlighted,
// what the status line says, and what happens to undo.
#include <QApplication>
#include <QCheckBox>
#include <QKeyEvent>
#include <QLineEdit>

#include "aced/document.h"
#include "aced/undo.h"
#include "acedqt/editorwidget.h"
#include "findbar.h"
#include "harness.h"

#include <ostream>

inline std::ostream &operator<<(std::ostream &o, const QString &s) {
    return o << s.toStdString();
}

using acedqt::EditorWidget;

namespace {

struct Rig {
    EditorWidget ed;
    FindBar bar;
    QString status;

    explicit Rig(const QString &text) {
        ed.resize(600, 400);
        ed.show();
        ed.setText(text);
        bar.setEditor(&ed);
        QObject::connect(&bar, &FindBar::statusChanged, &bar,
                         [this](const QString &t) { status = t; });
    }
    QString sel() const {
        return ed.hasSelection()
                   ? QString::fromStdString(ed.document()->textInRange(ed.selection()))
                   : QString();
    }
    int selRow() const { return ed.selection().start.row; }
    int selCol() const { return ed.selection().start.column; }
    // Controls are found by the text they carry rather than by object name, so
    // the test exercises the bar a user sees rather than a naming convention.
    QCheckBox *toggle(const QString &label) {
        for (QCheckBox *c : bar.findChildren<QCheckBox *>())
            if (c->text() == label) return c;
        return nullptr;
    }
};

}  // namespace

TEST(findbar_typing_a_term_highlights_every_match) {
    Rig r("foo bar\nfoo baz\nnothing");
    r.bar.setSearchText("foo");
    CHECK_EQ(r.ed.searchMatchCount(), 2);
    CHECK_EQ(r.status.toStdString(), std::string("2 matches"));
}

TEST(findbar_clearing_the_term_clears_the_highlights) {
    Rig r("foo foo");
    r.bar.setSearchText("foo");
    CHECK_EQ(r.ed.searchMatchCount(), 2);
    r.bar.setSearchText("");
    CHECK_EQ(r.ed.searchMatchCount(), 0);
}

TEST(findbar_find_next_selects_each_match_in_turn_and_wraps) {
    Rig r("foo\nfoo\nfoo");
    r.bar.setSearchText("foo");
    r.ed.setCursor({0, 0});
    r.bar.findNext();
    CHECK_EQ(r.selRow(), 0);
    r.bar.findNext();
    CHECK_EQ(r.selRow(), 1);
    r.bar.findNext();
    CHECK_EQ(r.selRow(), 2);
    // Round the end, back to the top.
    r.bar.findNext();
    CHECK_EQ(r.selRow(), 0);
}

TEST(findbar_find_next_does_not_stick_on_the_match_the_cursor_is_inside) {
    // Click in the middle of a hit and press F3: the next one has to be the
    // NEXT one. Searching from the cursor rather than past the selection start
    // returns the same match forever, which reads as Find Next being broken.
    Rig r("foo foo");
    r.bar.setSearchText("foo");
    r.ed.setCursor({0, 1});  // inside the first match
    r.bar.findNext();
    CHECK_EQ(r.selCol(), 4);
}

TEST(findbar_find_previous_walks_the_other_way) {
    Rig r("foo\nfoo\nfoo");
    r.bar.setSearchText("foo");
    r.ed.setCursor({2, 3});
    r.bar.findPrevious();
    CHECK_EQ(r.selRow(), 2);
    r.bar.findPrevious();
    CHECK_EQ(r.selRow(), 1);
    r.bar.findPrevious();
    CHECK_EQ(r.selRow(), 0);
}

TEST(findbar_the_status_counts_which_match_you_are_on) {
    Rig r("x\nx\nx");
    r.bar.setSearchText("x");
    r.ed.setCursor({0, 0});
    r.bar.findNext();
    CHECK_EQ(r.status.toStdString(), std::string("1 of 3"));
    r.bar.findNext();
    CHECK_EQ(r.status.toStdString(), std::string("2 of 3"));
}

TEST(findbar_no_matches_says_so_rather_than_saying_nothing) {
    Rig r("abc");
    r.bar.setSearchText("zzz");
    CHECK_EQ(r.ed.searchMatchCount(), 0);
    CHECK_EQ(r.status.toStdString(), std::string("no matches"));
}

TEST(findbar_a_half_typed_regex_is_reported_and_drops_the_stale_highlights) {
    Rig r("aaa aaa");
    r.toggle(".*")->setChecked(true);
    r.bar.setSearchText("a+");
    CHECK_EQ(r.ed.searchMatchCount(), 2);
    // Every regex is invalid partway through being typed. The old highlights
    // must go, or they sit there looking like results for what is on screen.
    r.bar.setSearchText("a+(");
    CHECK_EQ(r.ed.searchMatchCount(), 0);
    CHECK(r.status.contains("missing closing parenthesis")
          || r.status.contains("parenthes"));
}

TEST(findbar_the_toggles_change_what_matches) {
    Rig r("Cat concatenate cat");
    r.bar.setSearchText("cat");
    CHECK_EQ(r.ed.searchMatchCount(), 3);

    r.toggle("Aa")->setChecked(true);
    CHECK_EQ(r.ed.searchMatchCount(), 2);  // "concatenate" and "cat"

    r.toggle("Word")->setChecked(true);
    CHECK_EQ(r.ed.searchMatchCount(), 1);  // just "cat"
}

TEST(findbar_opening_the_bar_seeds_it_from_the_selection) {
    Rig r("alpha beta gamma");
    r.ed.setSelection({{0, 6}, {0, 10}});  // "beta"
    r.bar.activate(false);
    CHECK_EQ(r.bar.searchText().toStdString(), std::string("beta"));
    CHECK_EQ(r.ed.searchMatchCount(), 1);
}

TEST(findbar_a_multi_line_selection_does_not_become_the_search_term) {
    // aced::Search cannot match across a newline, so seeding from one would put
    // a term in the box that can never match anything.
    Rig r("alpha\nbeta");
    r.bar.setSearchText("keep me");
    r.ed.setSelection({{0, 0}, {1, 4}});
    r.bar.activate(false);
    CHECK_EQ(r.bar.searchText().toStdString(), std::string("keep me"));
}

TEST(findbar_replace_only_fires_when_the_selection_is_actually_a_match) {
    Rig r("foo bar foo");
    r.bar.setSearchText("foo");
    r.bar.setReplaceText("X");
    // Cursor parked on "bar", which is not a hit: this must find rather than
    // overwrite whatever happens to be next to the cursor.
    r.ed.setCursor({0, 4});
    r.ed.clearSelection();
    r.bar.replaceCurrent();
    CHECK_EQ(r.ed.text().toStdString(), std::string("foo bar foo"));
    CHECK_EQ(r.sel().toStdString(), std::string("foo"));

    // Now it is on a hit.
    r.bar.replaceCurrent();
    CHECK_EQ(r.ed.text().toStdString(), std::string("foo bar X"));
}

TEST(findbar_replace_all_rewrites_everything_in_one_undo_step) {
    Rig r("foo foo foo\nfoo");
    r.bar.setSearchText("foo");
    r.bar.setReplaceText("bar");
    r.bar.replaceAll();
    CHECK_EQ(r.ed.text().toStdString(), std::string("bar bar bar\nbar"));
    CHECK_EQ(r.status.toStdString(), std::string("replaced 4"));

    // ONE press, not four. A mark per replacement would make undoing a large
    // replace-all a job rather than a keystroke.
    CHECK(r.ed.undo()->undo());
    CHECK_EQ(r.ed.text().toStdString(), std::string("foo foo foo\nfoo"));
}

TEST(findbar_editing_the_document_refreshes_the_matches) {
    // The ranges point into a document that just changed, so leaving them is
    // painting highlights at offsets that no longer mean anything.
    Rig r("foo foo");
    r.bar.setSearchText("foo");
    CHECK_EQ(r.ed.searchMatchCount(), 2);
    r.ed.document()->insert({0, 0}, "foo ");
    r.bar.refresh();
    CHECK_EQ(r.ed.searchMatchCount(), 3);
}

TEST(findbar_pointing_the_bar_at_another_editor_clears_the_first_ones_highlights) {
    Rig r("foo foo");
    r.bar.setSearchText("foo");
    CHECK_EQ(r.ed.searchMatchCount(), 2);

    EditorWidget other;
    other.setText("foo");
    r.bar.setEditor(&other);
    CHECK_EQ(r.ed.searchMatchCount(), 0);
    r.bar.setEditor(nullptr);
}

TEST(findbar_escape_closes_the_bar_and_takes_the_highlights_with_it) {
    Rig r("foo foo");
    r.bar.activate(false);
    r.bar.setSearchText("foo");
    CHECK(r.bar.isVisible());
    CHECK_EQ(r.ed.searchMatchCount(), 2);

    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(&r.bar, &esc);
    CHECK(!r.bar.isVisible());
    CHECK_EQ(r.ed.searchMatchCount(), 0);
}

TEST(findbar_escape_from_inside_the_text_field_also_closes_it) {
    // The field has focus whenever the bar is open, so if QLineEdit swallowed
    // Escape the key would do nothing where it is actually pressed.
    Rig r("foo");
    r.bar.activate(false);
    QLineEdit *field = r.bar.findChildren<QLineEdit *>().value(0);
    CHECK(field != nullptr);
    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(field, &esc);
    CHECK(!r.bar.isVisible());
}

TEST(findbar_replace_is_hidden_until_asked_for) {
    Rig r("foo");
    r.bar.activate(false);
    CHECK(!r.bar.replaceVisible());
    r.bar.activate(true);
    CHECK(r.bar.replaceVisible());
}

// --- this repo's: read-only tabs and the window -----------------------------

#include <QAction>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <map>

#include "mainwindow.h"
#include "testutil.h"

namespace {

void writeFile(const QString &path, const QByteArray &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    f.write(text);
}

QAction *windowAction(MainWindow &w, const char *name) {
    return w.findChild<QAction *>(QString::fromLatin1(name));
}

}  // namespace

TEST(findbar_replace_is_refused_on_a_read_only_editor) {
    Rig r("foo bar foo");
    r.ed.setReadOnly(true);
    r.bar.activate(true);
    r.bar.setSearchText("foo");
    r.bar.setReplaceText("X");
    r.bar.replaceAll();
    CHECK_EQ(r.ed.text(), QString("foo bar foo"));
    CHECK(r.status.contains("read-only"));
    r.bar.findNext();
    r.bar.replaceCurrent();
    CHECK_EQ(r.ed.text(), QString("foo bar foo"));
    // Finding still works.
    CHECK_EQ(r.sel(), QString("foo"));
}

TEST(find_window_find_seeds_steps_and_follows_the_tab_in_front) {
    QTemporaryDir t;
    const QString root = QDir(t.path()).canonicalPath();
    writeFile(root + "/a.py", "conn = 1\nprint(conn)\nconn.close()\n");
    writeFile(root + "/b.py", "x = conn\n");
    MainWindow w;
    w.show();
    EditorWidget *a = w.openPath(root + "/a.py");
    a->setSelection({{0, 0}, {0, 4}});
    windowAction(w, "find")->trigger();
    FindBar *bar = w.findBar();
    CHECK(!bar->isHidden());
    CHECK_EQ(bar->searchText(), QString("conn"));
    CHECK(!bar->replaceVisible());
    CHECK_EQ(a->searchMatchCount(), 3);

    windowAction(w, "findNext")->trigger();
    CHECK_EQ(a->selection().start.row, 1);
    windowAction(w, "findNext")->trigger();
    CHECK_EQ(a->selection().start.row, 2);
    windowAction(w, "findPrevious")->trigger();
    CHECK_EQ(a->selection().start.row, 1);

    // Another tab: the bar moves to it, and the first loses its highlights.
    EditorWidget *b = w.openPath(root + "/b.py");
    CHECK(bar->editor() == b);
    CHECK_EQ(b->searchMatchCount(), 1);
    CHECK_EQ(a->searchMatchCount(), 0);

    // Closing the tab the bar is on leaves it on the next one, not dangling.
    for (QTabWidget *tw : w.findChildren<QTabWidget *>())
        if (tw->indexOf(b) >= 0) tw->tabCloseRequested(tw->indexOf(b));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(bar->editor() == a);
    windowAction(w, "findNext")->trigger();
    CHECK(a->hasSelection());
}

TEST(find_window_replace_edits_and_a_disk_reload_refreshes_the_matches) {
    QTemporaryDir t;
    const QString f = QDir(t.path()).canonicalPath() + "/a.py";
    writeFile(f, "a = 1\na = 2\n");
    MainWindow w;
    w.show();
    w.fileWatch()->setSettleMs(20);
    EditorWidget *ed = w.openPath(f);
    windowAction(w, "replace")->trigger();
    FindBar *bar = w.findBar();
    CHECK(bar->replaceVisible());
    bar->setSearchText("a");
    bar->setReplaceText("b");
    bar->replaceAll();
    CHECK_EQ(ed->text(), QString("b = 1\nb = 2\n"));
    // One step back.
    CHECK(ed->undoEdit());
    CHECK_EQ(ed->text(), QString("a = 1\na = 2\n"));
    // Saved state again, then the file changes outside: the reloaded text's
    // matches are what the bar shows.
    ed->setModified(false);
    writeFile(f, "a = 1\na = 2\na = 3\n");
    CHECK(waitFor([&] { return ed->text().count("a =") == 3; }, 3000));
    CHECK(waitFor([&] { return ed->searchMatchCount() == 3; }, 3000));
}

TEST(find_window_keys_are_bound_on_the_editor_tabs_and_the_bar) {
    MainWindow w;
    QTabWidget *tabs = nullptr;
    for (QTabWidget *tw : w.findChildren<QTabWidget *>())
        if (tw->objectName().isEmpty() && tw->parentWidget() == w.findBar()->parentWidget()) tabs = tw;
    CHECK(tabs != nullptr);
    if (!tabs) return;
    for (const char *name : {"find", "replace", "findNext", "findPrevious"}) {
        QAction *a = windowAction(w, name);
        CHECK(a != nullptr);
        if (!a) continue;
        CHECK(a->shortcutContext() == Qt::WidgetWithChildrenShortcut);
        CHECK(tabs->actions().contains(a));
        CHECK(w.findBar()->actions().contains(a));
    }
    CHECK(windowAction(w, "find")->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_F));
    CHECK(windowAction(w, "findNext")->shortcuts().contains(QKeySequence(Qt::Key_F3)));
    // Ctrl+G is Go to Line off the Mac, so not Find Next there.
#ifndef Q_OS_MACOS
    CHECK(!windowAction(w, "findNext")->shortcuts().contains(QKeySequence(Qt::CTRL | Qt::Key_G)));
#endif
}

// Two live actions on one key: Qt fires neither and reports an ambiguous
// shortcut, so the key silently does nothing. Display-only menu entries (a
// WidgetShortcut on a menu-only action) can never fire and don't count, and
// nor do two that are live in different places: Shift+F6 renames a file in the
// project tree and a name in an editor.
TEST(no_two_live_actions_share_a_key) {
    MainWindow w;
    struct Owner { QString name; QWidgetList where; };  // nowhere given: the whole window
    std::map<QString, QVector<Owner>> owners;
    for (QAction *a : w.findChildren<QAction *>()) {
        const auto context = a->shortcutContext();
        const bool scoped =
            context == Qt::WidgetShortcut || context == Qt::WidgetWithChildrenShortcut;
        Owner o{a->objectName().isEmpty() ? a->text() : a->objectName(), {}};
        for (QObject *at : a->associatedObjects())
            if (auto *widget = qobject_cast<QWidget *>(at); widget && !qobject_cast<QMenu *>(at))
                o.where << widget;
        if (context == Qt::WidgetShortcut && o.where.isEmpty()) continue;
        if (!scoped) o.where.clear();
        for (const QKeySequence &k : a->shortcuts()) owners[k.toString()] << o;
    }
    const auto meet = [](const Owner &a, const Owner &b) {
        if (a.where.isEmpty() || b.where.isEmpty()) return true;
        for (QWidget *x : a.where)
            for (QWidget *y : b.where)
                if (x == y || x->isAncestorOf(y) || y->isAncestorOf(x)) return true;
        return false;
    };
    for (const auto &[key, list] : owners)
        for (int i = 0; i < list.size(); ++i)
            for (int k = i + 1; k < list.size(); ++k)
                if (meet(list[i], list[k])) {
                    std::fprintf(stderr, "    %s: %s, %s\n", qUtf8Printable(key),
                                 qUtf8Printable(list[i].name), qUtf8Printable(list[k].name));
                    CHECK(false);
                }
}
