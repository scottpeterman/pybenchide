// tests/test_language.cpp
//
// The language server against a real jedi-language-server: started under the
// project's interpreter, kept in step with edits, and asked where things are
// defined and used. tests/fixtures/lspproj is a two-file project: main.py
// calls helpers.greet and json.dumps.
#include <QAction>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <ostream>

#include "aced/document.h"
#include "mainwindow.h"
#include "testutil.h"

using acedqt::EditorWidget;

namespace {

struct LspProject {
    QTemporaryDir dir;
    MainWindow *w = nullptr;
    EditorWidget *main = nullptr;
    bool ok = false;
    LspProject() {
        for (const char *f : {"helpers.py", "main.py"}) {
            QFile::copy(fixture((QStringLiteral("lspproj/") + f).toUtf8().constData()), dir.filePath(f));
            QFile(dir.filePath(f)).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        }
        w = new MainWindow();
        w->pythonField()->setText(testPython());
        w->resize(1280, 820);
        w->show();
        if (!w->openProject(dir.path())) return;
        w->pythonField()->setText(testPython());
        // The project opened with the default interpreter; the box set after
        // it does not restart the server the way typing in it does, so restart
        // it here. Without this the server ran under whatever python3 is on
        // PATH, which only worked where that one had jedi-language-server too.
        w->restartLanguageServer();
        main = w->openPath(dir.filePath("main.py"));
        ok = main && waitFor([&] { return w->languageService()->isReady(); }, 60000);
    }
    ~LspProject() { delete w; }
    QString path(const char *f) const { return QDir(dir.path()).canonicalPath() + "/" + f; }
};

QString currentPath(MainWindow *w) { return w->currentEditor() ? w->pathOf(w->currentEditor()) : QString(); }

}  // namespace

TEST(the_language_server_starts_under_the_project_interpreter) {
    LspProject p;
    CHECK(p.ok);
    if (!p.ok) {
        std::fprintf(stderr, "lsp: %s\n", qUtf8Printable(p.w->languageService()->client()->lastError()));
        return;
    }
    LspClient *c = p.w->languageService()->client();
    CHECK(c->positionEncoding() == "utf-32");
    CHECK(c->rootDir() == QDir(p.dir.path()).canonicalPath() || c->rootDir() == p.dir.path());
    CHECK(p.w->findChild<QLabel *>("languageServerStatus")->text().startsWith("Python LS"));
}

TEST(go_to_definition_opens_the_target_and_back_returns) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    // Row 5 is `    message = greet("peer1")`; column 15 is inside greet.
    p.w->goToDefinition(p.main, {5, 15});
    CHECK(waitFor([&] { return currentPath(p.w) == p.path("helpers.py"); }, 15000));
    CHECK(p.w->currentEditor() && p.w->currentEditor()->cursor().row == 0);
    CHECK(p.w->navigateBack());
    CHECK(currentPath(p.w) == p.path("main.py"));
    CHECK(p.main->cursor().row == 5);
}

TEST(go_to_definition_reaches_the_standard_library) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    // Row 7 is `    return json.dumps({"m": message})`; column 17 is in dumps.
    p.w->goToDefinition(p.main, {7, 17});
    CHECK(waitFor([&] { return currentPath(p.w).endsWith("json/__init__.py"); }, 15000));
    EditorWidget *ed = p.w->currentEditor();
    CHECK(ed && QString::fromStdString(ed->document()->line(ed->cursor().row)).contains("def dumps"));
}

TEST(cmd_click_goes_to_definition) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    // Where on screen row 5 column 16 is: the caret's own rectangle.
    p.main->setCursor({5, 16});
    // inputMethodQuery is protected on EditorWidget and public on QWidget.
    const QRectF r = static_cast<QWidget *>(p.main)->inputMethodQuery(Qt::ImCursorRectangle).toRectF();
    const QPointF pt(r.center().x() + 1, r.center().y());
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, pt, p.main->viewport()->mapToGlobal(pt), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                      Qt::ControlModifier);
        QCoreApplication::sendEvent(p.main->viewport(), &e);
    }
    CHECK(waitFor([&] { return currentPath(p.w) == p.path("helpers.py"); }, 15000));
}

TEST(find_references_lists_every_use_by_file) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    EditorWidget *helpers = p.w->openPath(p.dir.filePath("helpers.py"));
    if (!helpers) { CHECK(false); return; }
    p.w->findReferences(helpers, {0, 5});  // `def greet`
    QTreeWidget *refs = p.w->referencesView();
    CHECK(waitFor([&] { return refs->topLevelItemCount() == 2; }, 15000));
    CHECK(p.w->bottomPanel()->currentWidget() == refs);
    int uses = 0;
    bool sawCall = false;
    for (int i = 0; i < refs->topLevelItemCount(); ++i)
        for (int j = 0; j < refs->topLevelItem(i)->childCount(); ++j) {
            ++uses;
            if (refs->topLevelItem(i)->child(j)->text(1).contains("greet(\"peer1\")")) sawCall = true;
        }
    CHECK(uses >= 3);  // the def, the import, the call
    CHECK(sawCall);
    // The tab closes.
    Q_EMIT p.w->bottomPanel()->tabCloseRequested(p.w->bottomPanel()->indexOf(refs));
    CHECK(p.w->bottomPanel()->indexOf(refs) < 0);
}

TEST(edits_reach_the_server_incrementally) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    aced::Document *doc = p.main->document();
    // A new function above run(), and a call to it inside run().
    doc->insert({4, 0}, "def added():\n    return 1\n\n\n");
    doc->insert({10, 4}, "added()\n    ");
    CHECK(QString::fromStdString(doc->line(10)).trimmed() == "added()");
    p.w->goToDefinition(p.main, {10, 6});
    CHECK(waitFor([&] { return p.main->cursor().row == 4; }, 15000));
    // And a removal: take the call out again, then ask about greet, whose
    // line has moved back up by one.
    doc->remove({{10, 4}, {11, 4}});
    p.w->goToDefinition(p.main, {9, 15});
    CHECK(waitFor([&] { return currentPath(p.w) == p.path("helpers.py"); }, 15000));
}

TEST(a_syntax_error_is_listed_in_problems_and_cleared_when_fixed) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    aced::Document *doc = p.main->document();
    const int rows = doc->lineCount();
    doc->insert({rows - 1, static_cast<int>(doc->line(rows - 1).size())}, "\ndef broken(:\n");
    QTreeWidget *problems = p.w->problemsView();
    CHECK(waitFor([&] { return problems->topLevelItemCount() == 1; }, 15000));
    CHECK(problems->topLevelItemCount() && problems->topLevelItem(0)->text(0).startsWith("main.py"));
    CHECK(p.w->bottomPanel()->tabText(1).startsWith("Problems ("));
    CHECK(p.w->findChild<QLabel *>("languageServerStatus")->text().contains("error"));
    // Fixed: gone from the list.
    doc->remove({{rows - 1, static_cast<int>(doc->line(rows - 1).size())}, {doc->lineCount() - 1, 0}});
    CHECK(waitFor([&] { return problems->topLevelItemCount() == 0; }, 15000));
    CHECK(p.w->bottomPanel()->tabText(1) == "Problems");
}

TEST(a_python_without_jedi_language_server_is_reported) {
    QTemporaryDir venv;
    QProcess mk;
    mk.start(testPython(), {"-m", "venv", "--without-pip", venv.path()});
    if (!mk.waitForFinished(60000) || mk.exitCode() != 0) { CHECK(false); return; }
    QTemporaryDir dir;
    QFile::copy(fixture("lspproj/main.py"), dir.filePath("main.py"));
    auto *w = new MainWindow();
    w->resize(1280, 820);
    w->show();
#ifdef Q_OS_WIN
    const QString venvPython = venv.filePath("Scripts/python.exe");
#else
    const QString venvPython = venv.filePath("bin/python");
#endif
    w->pythonField()->setText(venvPython);
    w->openProject(dir.path());
    w->pythonField()->setText(venvPython);
    Q_EMIT w->pythonField()->editingFinished();
    w->openPath(dir.filePath("main.py"));
    CHECK(waitFor([&] { return w->languageService()->state() == LspClient::State::Failed; }, 30000));
    CHECK(w->languageService()->client()->lastError().contains("pip install jedi-language-server"));
    CHECK(w->findChild<QLabel *>("languageServerStatus")->text().contains("off"));
    CHECK(w->consoleView()->toPlainText().contains("jedi-language-server is not installed"));
    delete w;
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-problems.png (a syntax error: the
// row band and the Problems tab) and /tmp/shot-references.png.
TEST(language_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    aced::Document *doc = p.main->document();
    doc->insert({6, 0}, "    print(message\n");
    waitFor([&] { return p.w->problemsView()->topLevelItemCount() == 1; }, 15000);
    p.w->bottomPanel()->setCurrentWidget(p.w->problemsView());
    pump(400);
    p.w->grab().save(shot + "-problems.png");
    doc->remove({{6, 0}, {7, 0}});
    waitFor([&] { return p.w->problemsView()->topLevelItemCount() == 0; }, 15000);
    EditorWidget *helpers = p.w->openPath(p.dir.filePath("helpers.py"));
    p.w->findReferences(helpers, {0, 5});
    waitFor([&] { return p.w->referencesView()->topLevelItemCount() == 2; }, 15000);
    pump(400);
    p.w->grab().save(shot + "-references.png");
}

// Characters, not bytes: everything after an accent or an emoji on its line
// was looked up, and reported, in the wrong column.
TEST(positions_are_right_after_non_ascii_text_on_the_line) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    aced::Document *doc = p.main->document();
    const int top = doc->lineCount();
    doc->insert({top - 1, doc->lineLength(top - 1)},
                "\ndef hub(): pass\ns = \"\xc3\xa9\xc3\xa9\xf0\x9f\x98\x80\"; hub(); xx = 1\n");
    const std::string line = doc->line(top + 1);
    const int at = static_cast<int>(line.find("hub()"));
    CHECK(at > 14);  // bytes
    p.w->goToDefinition(p.main, {top + 1, at + 1});
    CHECK(waitFor([&] { return p.main->cursor().row == top; }, 15000));
    // Edits there, one line and several, leave the server with the same text.
    doc->remove({{top + 1, at}, {top + 1, at + 7}});
    doc->insert({top + 1, at}, "hub()\nu = \"\xc3\xa9\"; hub(); ");
    doc->remove({{top + 1, at - 4}, {top + 2, 9}});
    // s = "ee<emoji...>hub(); is broken now; put back as one good line.
    doc->remove({{top + 1, 0}, {top + 1, doc->lineLength(top + 1)}});
    doc->insert({top + 1, 0}, "u = \"\xc3\xa9\"; hub(); hub()");
    QVector<LanguageService::Location> found;
    bool done = false;
    p.w->languageService()->references(p.main, {top, 5}, [&](const auto &l, const QString &) {
        found = l;
        done = true;
    });
    CHECK(waitFor([&] { return done; }, 15000));
    std::string cols;
    for (const auto &l : found)
        cols += std::to_string(l.range.start.row - top) + ":" + std::to_string(l.range.start.column) +
                "-" + std::to_string(l.range.end.column) + " ";
    CHECK_EQ(cols, std::string("0:4-7 1:10-13 1:17-20 "));
}

namespace {
std::string underlined(const char *line, aced::Range r, const char *message) {
    const std::string l = line;
    r = LanguageService::problemRange(r, QString::fromUtf8(message), l);
    if (r.end.row != r.start.row || r.start.column > int(l.size())) return "elsewhere";
    return l.substr(r.start.column, r.end.column - r.start.column);
}
}  // namespace

// The ranges are jedi 0.20's, for Python 3.13.
TEST(problem_ranges_are_narrowed_to_what_is_wrong) {
    CHECK_EQ(underlined("    x = (1,", {{1, 0}, {1, 8}}, "SyntaxError: '(' was never closed"),
             std::string("("));
    CHECK_EQ(underlined("a = 1)", {{0, 0}, {0, 5}}, "SyntaxError: unmatched ')'"), std::string(")"));
    CHECK_EQ(underlined("  2)", {{1, 0}, {1, 3}},
                        "SyntaxError: closing parenthesis ')' does not match opening "
                        "parenthesis '[' on line 1"), std::string(")"));
    CHECK_EQ(underlined("    print(\"abc  ", {{2, 0}, {2, 10}},
                        "SyntaxError: unterminated string literal (detected at line 3)"),
             std::string("\"abc"));
    CHECK_EQ(underlined("x = f\"abc", {{0, 0}, {0, 4}},
                        "SyntaxError: unterminated f-string literal"), std::string("f\"abc"));
    CHECK_EQ(underlined("x = \xe2\x80\x9c" "a", {{0, 0}, {0, 4}},
                        "SyntaxError: invalid character '\xe2\x80\x9c' (U+201C)"), std::string("\xe2\x80\x9c"));
    CHECK_EQ(underlined("  b = 2", {{0, 0}, {0, 1}}, "IndentationError: unexpected indent"),
             std::string("b = 2"));
    // Python 3.10 and 3.11, which give these no width.
    CHECK_EQ(underlined("def f()", {{0, 0}, {0, 7}}, "SyntaxError: expected ':' (a.py, line 1)"),
             std::string());
    CHECK_EQ(LanguageService::problemRange({{0, 0}, {0, 7}},
                                           "SyntaxError: invalid syntax (a.py, line 1)", "x = 5 +")
                 .start.column, 7);
    CHECK_EQ(underlined("else", {{0, 0}, {0, 4}}, "SyntaxError: invalid syntax (a.py, line 1)"),
             std::string("else"));
    // Already right, or not where the message says: left as they are.
    CHECK_EQ(underlined("foo bar", {{0, 4}, {0, 7}}, "SyntaxError: invalid syntax"),
             std::string("bar"));
    CHECK_EQ(underlined("foo() = 1", {{0, 0}, {0, 5}},
                        "SyntaxError: cannot assign to function call here."), std::string("foo()"));
    CHECK_EQ(underlined("x = 1 + 2", {{0, 0}, {0, 4}}, "SyntaxError: '(' was never closed"),
             std::string("x = "));
    CHECK_EQ(underlined("def f()", {{0, 7}, {0, 8}}, "SyntaxError: expected ':'"), std::string());
}

TEST(a_syntax_error_gets_a_squiggle_under_it_and_loses_it_when_fixed) {
    LspProject p;
    if (!p.ok) { CHECK(false); return; }
    p.w->setDiagnosticsDelay(50);
    aced::Document *doc = p.main->document();
    const int row = doc->lineCount() - 1;
    // A byte more than characters before the error.
    doc->insert({row, doc->lineLength(row)}, "\ns = \"\xc3\xa9\"; foo bar");
    CHECK(waitFor([&] { return p.w->squiggles(p.main).size() == 1; }, 15000));
    if (p.w->squiggles(p.main).size() != 1) return;
    const aced::Range r = p.w->squiggles(p.main).first();
    CHECK_EQ(doc->line(r.start.row).substr(r.start.column, r.end.column - r.start.column),
             std::string("bar"));
    // It stays on its text while the file changes above it...
    doc->insert({0, 0}, "\n");
    CHECK_EQ(p.w->squiggles(p.main).first().start.row, r.start.row + 1);
    // ...and goes with the error.
    doc->remove({{row + 2, 10}, {row + 2, doc->lineLength(row + 2)}});
    CHECK(waitFor([&] { return p.w->squiggles(p.main).isEmpty(); }, 15000));
    // Past the end of a line, where the ':' is missing.
    doc->insert({row + 2, 10}, "\ndef f()\n    pass");
    CHECK(waitFor([&] { return p.w->squiggles(p.main).size() == 1; }, 15000));
    if (p.w->squiggles(p.main).size() != 1) return;
    CHECK_EQ(p.w->squiggles(p.main).first().start.column, 7);
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-squiggles.png.
TEST(squiggles_shot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    LspProject p;
    if (!p.ok) return;
    p.w->resize(1100, 640);
    p.w->show();
    p.w->setAppearance(appearance::Mode::Dark);
    p.main->document()->insert({4, 0}, "x = (1, 2\n");
    waitFor([&] { return p.w->squiggles(p.main).size() == 1; }, 15000);
    p.w->bottomPanel()->setCurrentWidget(p.w->problemsView());
    pump(300);
    p.w->grab().save(shot + "-squiggles.png");
    p.w->setAppearance(appearance::Mode::System);
}
