// tests/test_lint.cpp
//
// Undefined names and unused imports, from a real ruff running beside
// jedi-language-server.
#include <QAction>
#include <QDir>
#include <QFile>
#include <QApplication>
#include <QFontDatabase>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTemporaryDir>
#include <QTabWidget>
#include <QToolTip>
#include <QTreeWidget>

#include <memory>
#include <cmath>
#include <ostream>

#include "aced/document.h"
#include "acedqt/editorwidget.h"
#include "appsettings.h"
#include "mainwindow.h"
#include "messagecolors.h"
#include "testutil.h"

using acedqt::EditorWidget;

namespace {

void put(const QString &path, const QByteArray &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

struct LintProject {
    QTemporaryDir dir;
    QString r = QFileInfo(dir.path()).canonicalFilePath();
    QByteArray before = qgetenv("PYBENCHIDE_SETTINGS");
    QTemporaryDir settings;
    std::unique_ptr<MainWindow> w;
    explicit LintProject(const QByteArray &json = "{}") {
        put(settingsPath(), json);
        qputenv("PYBENCHIDE_SETTINGS", settingsPath().toUtf8());
        w = std::make_unique<MainWindow>();
        w->setDiagnosticsDelay(50);
        w->show();
    }
    ~LintProject() {
        w.reset();
        qputenv("PYBENCHIDE_SETTINGS", before);
    }
    QString settingsPath() const { return settings.filePath("settings.json"); }
    void open() {
        w->openProject(r);
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        w->restartLanguageServer();
    }
    // Both servers have answered about everything that is open.
    bool ready() const {
        const LspClient *c = w->languageService()->linterClient();
        return waitFor([&] {
            return w->languageService()->isReady() && c && c->state() == LspClient::State::Ready;
        }, 60000);
    }
    // "3:undefined text" for each problem of a file, in order.
    std::string problems(const QString &path) const {
        auto list = w->languageService()->diagnostics(path);
        std::sort(list.begin(), list.end(),
                  [](const auto &a, const auto &b) { return a.range.start < b.range.start; });
        EditorWidget *ed = w->editorForPath(path);
        std::string s;
        for (const auto &d : list)
            s += std::to_string(d.range.start.row + 1) + ":" + d.code.toStdString() + ":" +
                 ed->document()->line(d.range.start.row)
                     .substr(d.range.start.column, d.range.end.column - d.range.start.column) + " ";
        return s;
    }
};

}  // namespace

TEST(lint_marks_undefined_names_and_unused_imports) {
    LintProject p;
    put(p.r + "/a.py",
        "import os\nimport sys  # noqa\n\n\ndef main():\n    s = \"\xc3\xa9\xc3\xa9\xf0\x9f\x98\x80\"; "
        "prnt(s)\n    x = 1\n\n\nmain()\n");
    p.open();
    EditorWidget *ed = p.w->openPath(p.r + "/a.py");
    CHECK(p.ready());
    // Not x, assigned and never used: that is not one of the rules.
    CHECK(waitFor([&] { return p.problems(p.r + "/a.py") == "1:F401:os 6:F821:prnt "; }, 15000));
    CHECK_EQ(p.problems(p.r + "/a.py"), std::string("1:F401:os 6:F821:prnt "));
    CHECK(waitFor([&] { return p.w->squiggles(ed).size() == 2; }, 5000));
    const auto list = p.w->languageService()->diagnostics(p.r + "/a.py");
    for (const auto &d : list) {
        CHECK(d.source == "ruff");
        CHECK_EQ(d.severity, d.code == "F821" ? 1 : 2);
        CHECK(!d.message.contains('`') && !d.message.contains('\n'));
    }
    CHECK_EQ(p.w->problemsView()->topLevelItemCount(), 1);
    // Fixed as it is typed.
    ed->document()->insert({5, int(ed->document()->line(5).find("prnt")) + 2}, "i");
    CHECK(waitFor([&] { return p.problems(p.r + "/a.py") == "1:F401:os "; }, 15000));
    // A syntax error is said once, by jedi.
    ed->document()->insert({6, 4}, "foo bar ");
    CHECK(waitFor([&] {
        const auto l = p.w->languageService()->diagnostics(p.r + "/a.py");
        return l.size() == 1 && l.first().message.startsWith("SyntaxError");
    }, 15000));
}

TEST(lint_follows_the_projects_own_ruff_settings_except_its_rules) {
    LintProject p;
    put(p.r + "/ruff.toml",
        "builtins = [\"host_api\"]\n[lint]\nselect = [\"E\", \"W\", \"D\"]\n"
        "[lint.per-file-ignores]\n\"skip.py\" = [\"F401\"]\n");
    put(p.r + "/a.py", "import os\nhost_api()\nnope()\n");
    put(p.r + "/skip.py", "import os\nnope()\n");
    // Names an __init__.py imports are for others to import.
    put(p.r + "/pkg/__init__.py", "from os import sep\nnope()\n");
    p.open();
    for (const char *f : {"/a.py", "/skip.py", "/pkg/__init__.py"}) p.w->openPath(p.r + f);
    CHECK(p.ready());
    CHECK(waitFor([&] { return p.problems(p.r + "/a.py") == "1:F401:os 3:F821:nope "; }, 15000));
    CHECK(waitFor([&] { return p.problems(p.r + "/skip.py") == "2:F821:nope "; }, 15000));
    CHECK(waitFor([&] { return p.problems(p.r + "/pkg/__init__.py") == "2:F821:nope "; }, 15000));
}

TEST(lint_rules_come_from_settings_and_change_while_open) {
    LintProject p("{\"lint\": false}");
    put(p.r + "/a.py", "import os\nnope()\n\n\ndef f():\n    x = 1\n");
    p.open();
    p.w->openPath(p.r + "/a.py");
    CHECK(waitFor([&] { return p.w->languageService()->isReady(); }, 60000));
    CHECK(p.w->languageService()->linterClient() == nullptr);
    put(p.settingsPath(), "{\"lint\": [\"F821\", \"F841\"]}");
    CHECK(waitFor([&] { return p.problems(p.r + "/a.py") == "2:F821:nope 6:F841:x "; }, 30000));
    put(p.settingsPath(), "{\"lint\": false}");
    CHECK(waitFor([&] { return p.problems(p.r + "/a.py").empty(); }, 30000));
    put(p.settingsPath(), "{}");
    CHECK(waitFor([&] { return p.problems(p.r + "/a.py") == "1:F401:os 2:F821:nope "; }, 30000));
}

TEST(lint_settings_are_checked) {
    QTemporaryDir tmp;
    const QByteArray before = qgetenv("PYBENCHIDE_SETTINGS");
    qputenv("PYBENCHIDE_SETTINGS", tmp.filePath("s.json").toUtf8());
    AppSettings s;
    qputenv("PYBENCHIDE_SETTINGS", before);
    QString err;
    const auto load = [&](const char *json) {
        put(tmp.filePath("s.json"), json);
        return s.load(&err);
    };
    CHECK(load("{}"));
    CHECK(s.lintRules() == AppSettings::defaultLintRules());
    CHECK(load("{\"lint\": [\"f\", \"E711\"]}"));
    CHECK(s.lintRules() == QStringList({"F", "E711"}));
    CHECK(load("{\"lint\": []}"));
    CHECK(s.lintRules().isEmpty());
    CHECK(load("{\"lint\": true}"));
    CHECK(s.lintRules() == AppSettings::defaultLintRules());
    for (const char *bad : {"{\"lint\": \"F821\"}", "{\"lint\": [3]}", "{\"lint\": [\"--fix\"]}"}) {
        err.clear();
        CHECK(!load(bad));
        CHECK(err.contains("lint"));
    }
}

// Without ruff everything else works, and Messages says what is missing, once.
TEST(lint_without_ruff_is_said_once_and_breaks_nothing) {
    LintProject p;
    QTemporaryDir venv;
    QProcess mk;
    mk.start(testPython(), {"-m", "venv", "--without-pip", venv.path()});
    CHECK(mk.waitForFinished(60000));
#ifdef Q_OS_WIN
    const QString py = venv.path() + "/Scripts/python.exe";
#else
    const QString py = venv.path() + "/bin/python";
#endif
    put(p.r + "/a.py", "import os\n");
    CHECK(LspClient::ruffBeside(py).isEmpty());
    LanguageService *s = p.w->languageService();
    p.w->openPath(p.r + "/a.py");
    p.w->pythonField()->setText(testPython());
    p.w->restartLanguageServer();
    CHECK(waitFor([&] { return s->isReady(); }, 60000));
    const QStringList rules = AppSettings::defaultLintRules();
    for (int i = 0; i < 2; ++i) {
        s->startLinter(py, p.r, rules);
        CHECK(waitFor([&] { return s->linterClient()->state() == LspClient::State::Failed; }, 30000));
        pump(50);
    }
    CHECK_EQ(p.w->consoleView()->toPlainText().count("ruff is not installed"), 1);
    CHECK(p.w->findChild<QLabel *>("languageServerStatus")->toolTip().contains("ruff is not installed"));
    CHECK(s->isReady());
    CHECK(s->diagnostics(p.r + "/a.py").isEmpty());
}

TEST(lint_leaves_library_code_alone) {
    LintProject p;
    put(p.r + "/a.py", "import json.tool\nprint(json)\n");
    p.open();
    EditorWidget *ed = p.w->openPath(p.r + "/a.py");
    CHECK(p.ready());
    p.w->goToDefinition(ed, {0, 13});
    CHECK(waitFor([&] { return p.w->currentEditor() != ed; }, 20000));
    EditorWidget *lib = p.w->currentEditor();
    if (!lib || lib == ed) return;
    CHECK(p.w->languageService()->hasEditor(lib));
    CHECK(p.w->languageService()->isLinted(ed));
    CHECK(p.w->isLibraryPath(p.w->pathOf(lib)));
    CHECK(!p.w->languageService()->isLinted(lib));
}

TEST(message_colours_read_on_their_background) {
    const auto contrast = [](const QColor &a, const QColor &b) {
        const auto lum = [](const QColor &c) {
            const auto ch = [](double v) {
                return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * ch(c.redF()) + 0.7152 * ch(c.greenF()) + 0.0722 * ch(c.blueF());
        };
        const double x = lum(a), y = lum(b);
        return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
    };
    // The dark theme's tooltip and window, and white: WCAG AA for text.
    for (const QColor &dark : {QColor(0x2b, 0x2d, 0x30), QColor(0x1e, 0x1f, 0x22)}) {
        CHECK(contrast(messagecolors::error(true), dark) >= 4.5);
        CHECK(contrast(messagecolors::warning(true), dark) >= 4.5);
    }
    CHECK(contrast(messagecolors::error(false), Qt::white) >= 4.5);
    CHECK(contrast(messagecolors::warning(false), Qt::white) >= 4.5);
}

#ifdef Q_OS_WIN
TEST(the_default_fixed_font_on_windows_is_not_courier_new) {
    if (!QFontDatabase::families().contains("Consolas")) return;
    CHECK(AppSettings::defaultFixedFont().family() == "Consolas");
}
#endif

TEST(the_app_icon_is_in_the_binary) {
    for (const int n : {16, 24, 32, 48, 64, 128, 256})
        CHECK_EQ(QPixmap(QStringLiteral(":/icon/pybenchide-%1.png").arg(n)).width(), n);
}

// PYBENCHIDE_SHOT=/tmp/shot writes /tmp/shot-lint.png and /tmp/shot-lint-tip.png.
TEST(lint_shot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    LintProject p;
    put(p.r + "/main.py",
        "\nimport sys\nimport os\n\ndef main():\n    msg = \"hi from pybench\"\n    print(msg)\n"
        "    prnt(test)\n\n\nif __name__ == \"__main__\":\n    main()\n");
    p.w->resize(1000, 620);
    p.w->setAppearance(appearance::Mode::Dark);
    p.open();
    EditorWidget *ed = p.w->openPath(p.r + "/main.py");
    p.ready();
    waitFor([&] { return p.w->squiggles(ed).size() == 4; }, 15000);
    p.w->bottomPanel()->setCurrentWidget(p.w->problemsView());
    pump(300);
    p.w->grab().save(shot + "-lint.png");
    const QPoint at(ed->viewport()->mapFrom(ed, QPoint(0, 0)) + QPoint(190, ed->lineHeight() * 7 + 8));
    QHelpEvent tip(QEvent::ToolTip, at, ed->viewport()->mapToGlobal(at));
    QCoreApplication::sendEvent(ed->viewport(), &tip);
    waitFor([&] { return QToolTip::isVisible(); }, 5000);
    pump(300);
    for (QWidget *t : QApplication::topLevelWidgets())
        if (t->isVisible() && t->inherits("QTipLabel")) t->grab().save(shot + "-lint-tip.png");
    p.w->setAppearance(appearance::Mode::System);
}
