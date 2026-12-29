// tests/test_outputlinks.cpp
//
// The files a run's output names, as links.
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>

#include <ostream>

#include "acedqt/editorwidget.h"
#include "mainwindow.h"
#include "ansistrip.h"
#include "outputlinks.h"
#include "runinstance.h"
#include "testutil.h"

namespace {

std::string found(const char *line) {
    QStringList l;
    const QString s = QString::fromUtf8(line);
    for (const auto &k : outputlinks::find(s))
        l << QStringLiteral("%1|%2|%3").arg(k.path).arg(k.row).arg(s.mid(k.start, k.length));
    return l.join(' ').toStdString();
}

void put(const QString &path, const QByteArray &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

// How many characters of `block` are drawn as a link.
int underlined(const QTextBlock &block) {
    int n = 0;
    for (const auto &r : block.layout()->formats())
        if (r.format.fontUnderline()) n += r.length;
    return n;
}

void click(QPlainTextEdit *v, const QPoint &p) {
    for (QEvent::Type t : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(t, QPointF(p), QPointF(v->viewport()->mapToGlobal(p)), Qt::LeftButton,
                      t == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(v->viewport(), &e);
    }
}

QPoint pointAt(QPlainTextEdit *v, const QTextBlock &b, int column) {
    QTextCursor c(b);
    c.setPosition(b.position() + column);
    return v->cursorRect(c).center();
}

}  // namespace

TEST(links_are_found_in_tracebacks_pytest_and_warnings) {
    CHECK_EQ(found("  File \"/a b/x.py\", line 42, in main"),
             std::string("/a b/x.py|41|/a b/x.py\", line 42"));
    CHECK_EQ(found("  |   File \"C:\\w\\x.py\", line 7"),
             std::string("C:\\w\\x.py|6|C:\\w\\x.py\", line 7"));
    CHECK_EQ(found("tests/test_a.py:12: AssertionError"),
             std::string("tests/test_a.py|11|tests/test_a.py:12"));
    CHECK_EQ(found("C:\\w\\x.py:3: UserWarning: old"), std::string("C:\\w\\x.py|2|C:\\w\\x.py:3"));
    // A time, a port and a path in a sentence are not places.
    CHECK_EQ(found("12:42:07 connected to 10.0.0.1:22"), std::string());
    CHECK_EQ(found("see x.py for more"), std::string());
    CHECK_EQ(found("File \"x.py\", line 0"), std::string());
    CHECK_EQ(found("File \"x.py\", line 99999999999999"), std::string());
}

TEST(links_resolve_against_the_run_and_never_reach_for_a_network_share) {
#ifdef Q_OS_WIN
    const QString base = "C:/work";
#else
    const QString base = "/work";
#endif
    CHECK(outputlinks::resolve("a/x.py", base) == base + "/a/x.py");
    CHECK(outputlinks::resolve(base + "/x.py", "/other") == base + "/x.py");
    CHECK(outputlinks::resolve("<string>", base).isEmpty());
    CHECK(outputlinks::resolve("<frozen runpy>", base).isEmpty());
    CHECK(outputlinks::resolve("\\\\evil\\share\\x.py", base).isEmpty());
    CHECK(outputlinks::resolve("//evil/share/x.py", base).isEmpty());
    CHECK(outputlinks::resolve("//evil/share/x.py", "//nas/work").isEmpty());
#ifdef Q_OS_WIN
    CHECK(outputlinks::resolve("//nas/work/x.py", "//nas/work") == "//nas/work/x.py");
#endif
}

TEST(links_of_a_program_elsewhere_go_to_the_files_here) {
    using outputlinks::resolveRemote;
    const QString here = QDir::cleanPath(QDir::tempPath() + "/proj");
    CHECK(resolveRemote("/app/pkg/x.py", here, "/app") == here + "/pkg/x.py");
    CHECK(resolveRemote("/app/x.py", here, "/app/") == here + "/x.py");
    CHECK(resolveRemote("x.py", here, "/app") == here + "/x.py");
    CHECK(resolveRemote("c:\\App\\pkg\\x.py", here, "C:/app") == here + "/pkg/x.py");
    // Files of that machine, whatever is at the same path on this one.
    CHECK(resolveRemote("/usr/lib/python3/runpy.py", here, "/app").isEmpty());
    CHECK(resolveRemote("/application/x.py", here, "/app").isEmpty());
    CHECK(resolveRemote("<string>", here, "/app").isEmpty());
}

TEST(colour_codes_are_taken_out_whole_or_in_pieces) {
    const QString esc(QChar(0x1b));
    // Python 3.14's traceback.
    const QString line = "  File " + esc + "[35m\"app.py\"" + esc + "[0m, line " + esc + "[35m14" + esc +
                         "[0m, in " + esc + "[1;31mf" + esc + "[0m\n";
    const QString plain = "  File \"app.py\", line 14, in f\n";
    AnsiStrip s;
    CHECK(s.feed(line) == plain);
    QString out;
    for (const QChar c : line) out += s.feed(QString(c));
    CHECK(out == plain);
    // A window title, a link, a character set, and no code at all.
    CHECK(s.feed(esc + "]0;title" + QChar(0x07) + "a") == "a");
    CHECK(s.feed(esc + "]8;;http://x" + esc + "\\b" + esc + "]8;;" + esc + "\\c") == "bc");
    CHECK(s.feed(esc + "(Bd" + esc + "7e") == "de");
    CHECK(s.feed("[35m stays") == "[35m stays");
    // Never finished: that line and no more.
    CHECK(s.feed(esc + "]0;title\nnext") == "\nnext");
}

TEST(links_are_drawn_once_the_line_is_whole_and_only_for_files_that_exist) {
    QTemporaryDir tmp;
    put(tmp.filePath("x.py"), "a = 1\n");
    QPlainTextEdit v;
    OutputLinks links(&v);
    links.setBaseDir(tmp.path());
    QTextCursor c(v.document());
    c.insertText("  File \"x.p");
    CHECK_EQ(underlined(v.document()->firstBlock()), 0);
    c.insertText("y\", line 1, in f\n  File \"gone.py\", line 1\n");
    CHECK_EQ(underlined(v.document()->firstBlock()), int(qstrlen("x.py\", line 1")));
    CHECK_EQ(underlined(v.document()->firstBlock().next()), 0);
    CHECK(v.toPlainText().startsWith("  File \"x.py\", line 1, in f"));
}

TEST(links_in_a_real_traceback_open_the_line) {
    QTemporaryDir tmp;
    const QString r = QFileInfo(tmp.path()).canonicalFilePath();
    put(r + "/helper.py", "def boom():\n    x = 1\n    raise ValueError(x)\n");
    put(r + "/app.py", "import helper\n\nhelper.boom()\n");
    MainWindow w;
    w.resize(1000, 800);
    w.show();
    w.pythonField()->setText(testPython());
    w.openPath(r + "/app.py");
    w.runFile(r + "/app.py");
    RunInstance *inst = nullptr;
    CHECK(waitFor([&] {
        inst = w.currentRun();
        return inst && inst->console->toPlainText().contains("ValueError") && !inst->isActive();
    }));
    if (!inst) return;
    QPlainTextEdit *v = inst->console;
    QTextBlock b = v->document()->firstBlock();
    while (b.isValid() && !b.text().contains("helper.py\"")) b = b.next();
    CHECK(b.isValid());
    if (!b.isValid()) return;
    CHECK(underlined(b) > 0);
    v->setTextCursor(QTextCursor(b));
    v->ensureCursorVisible();
    // Beside the link, first: nothing opens.
    click(v, pointAt(v, b, 1));
    pump(50);
    CHECK(w.currentEditor() == w.editorForPath(r + "/app.py"));
    click(v, pointAt(v, b, int(b.text().indexOf("line 3"))));
    CHECK(waitFor([&] { return w.editorForPath(r + "/helper.py") != nullptr; }, 3000));
    acedqt::EditorWidget *ed = w.editorForPath(r + "/helper.py");
    if (!ed) return;
    CHECK(w.currentEditor() == ed);
    CHECK_EQ(ed->cursor().row, 2);
    CHECK(w.navigateBack());
    CHECK(w.currentEditor() == w.editorForPath(r + "/app.py"));
}
