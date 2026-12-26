// tests/test_settings.cpp
//
// ~/.pybenchide/settings.json: written with the defaults when missing, its
// fonts applied at start and again when the file changes, and a broken file
// reported without being overwritten. Each case gets its own file through
// PYBENCHIDE_SETTINGS.
#include <QApplication>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTemporaryDir>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <sys/resource.h>
#endif

#include "fsutil.h"
#include "mainwindow.h"
#include "qtpyte/terminalwidget.h"
#include "terminaltab.h"
#include "testutil.h"

namespace {

// Points the window at a settings file of its own for one case, and puts
// the app font and the path back afterwards.
struct SettingsFile {
    QTemporaryDir dir;
    QString path = dir.filePath("pybenchide/settings.json");
    QByteArray oldEnv = qgetenv("PYBENCHIDE_SETTINGS");
    QFont oldFont = QApplication::font();
    SettingsFile() { qputenv("PYBENCHIDE_SETTINGS", path.toUtf8()); }
    ~SettingsFile() {
        qputenv("PYBENCHIDE_SETTINGS", oldEnv);
        QApplication::setFont(oldFont);
    }
    void write(const QByteArray &json) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(json);
    }
    QByteArray read() const {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
};

QByteArray fonts(double ui, double editor, double terminal) {
    return QStringLiteral("{\"fonts\": {\"ui\": {\"size\": %1}, \"editor\": {\"size\": %2},"
                          " \"terminal\": {\"family\": \"\", \"size\": %3}}}")
        .arg(ui).arg(editor).arg(terminal).toUtf8();
}

MainWindow *makeWindow() {
    qputenv("SHELL", "/bin/sh");
    auto *w = new MainWindow();
    w->resize(1280, 820);
    w->show();
    return w;
}

}  // namespace

TEST(settings_json_is_written_with_the_defaults_when_missing) {
    SettingsFile sf;
    auto *w = makeWindow();
    CHECK(QFile::exists(sf.path));
    const QByteArray text = sf.read();
    CHECK(text.contains("\"fonts\""));
    CHECK(text.contains("\"editor\""));
    CHECK(text.contains("\"terminal\""));
    CHECK(text.contains("\"ui\""));
    CHECK(w->appSettings()->path() == sf.path);
    delete w;
}

TEST(settings_json_fonts_apply_to_the_app_editor_terminals_and_console) {
    SettingsFile sf;
    sf.write(fonts(15, 21, 17));
    auto *w = makeWindow();
    CHECK(QApplication::font().pointSizeF() == 15);
    QTemporaryDir dir;
    QFile::copy(fixture("sample.py"), dir.filePath("sample.py"));
    acedqt::EditorWidget *ed = w->openPath(dir.filePath("sample.py"));
    CHECK(ed && ed->editorFont().pointSizeF() == 21);
    CHECK(w->consoleView()->font().pointSizeF() == 17);
    CHECK(w->debugLogView()->font().pointSizeF() == 17);
    CHECK(w->terminalFont().pointSizeF() == 17);
    TerminalTab *t = w->newTerminal();
    CHECK(t != nullptr);
    delete w;
}

TEST(saving_settings_json_applies_the_change_at_once) {
    SettingsFile sf;
    sf.write(fonts(0, 12, 10));
    auto *w = makeWindow();
    QTemporaryDir dir;
    QFile::copy(fixture("sample.py"), dir.filePath("sample.py"));
    acedqt::EditorWidget *ed = w->openPath(dir.filePath("sample.py"));
    TerminalTab *t = w->newTerminal();
    if (!ed || !t) { CHECK(false); delete w; return; }
    const int smallCell = t->terminal()->cellHeight();
    sf.write(fonts(0, 24, 20));
    CHECK(waitFor([&] { return ed->editorFont().pointSizeF() == 24; }, 5000));
    CHECK(w->consoleView()->font().pointSizeF() == 20);
    CHECK(t->terminal()->cellHeight() > smallCell);
    delete w;
}

TEST(a_broken_settings_json_is_reported_and_left_alone) {
    SettingsFile sf;
    sf.write(fonts(0, 18, 0));
    auto *w = makeWindow();
    QTemporaryDir dir;
    QFile::copy(fixture("sample.py"), dir.filePath("sample.py"));
    acedqt::EditorWidget *ed = w->openPath(dir.filePath("sample.py"));
    if (!ed) { CHECK(false); delete w; return; }
    const QByteArray broken = "{\"fonts\": {\"editor\": {\"size\": 30,}}";
    sf.write(broken);
    CHECK(waitFor([&] { return w->consoleView()->toPlainText().contains("settings not applied"); },
                  5000));
    CHECK(ed->editorFont().pointSizeF() == 18);  // the last good value stays
    CHECK(sf.read() == broken);                  // and the file is not rewritten
    sf.write("{\"fonts\": {\"editor\": {\"size\": \"big\"}}}");
    CHECK(waitFor([&] { return w->consoleView()->toPlainText().contains("fonts.editor.size"); },
                  5000));
    delete w;
}

#ifdef Q_OS_UNIX
// A limit on the size of a file stands in for a full disk: writes fail the
// same way. The first size stays in QFile's buffer until the flush.
TEST(a_settings_file_survives_a_full_disk) {
    QTemporaryDir dir;
    const QString path = dir.filePath("settings.json");
    const auto put = [&](const QByteArray &b) { return fsutil::saveFileAtomically(path, b, nullptr); };
    for (int size : {2000, 100000}) {
        CHECK(put("old"));
        rlimit was{};
        getrlimit(RLIMIT_FSIZE, &was);
        rlimit now = was;
        now.rlim_cur = 1000;
        auto handler = signal(SIGXFSZ, SIG_IGN);
        setrlimit(RLIMIT_FSIZE, &now);
        QString why;
        const bool ok = fsutil::saveFileAtomically(path, QByteArray(size, 'b'), &why);
        setrlimit(RLIMIT_FSIZE, &was);
        signal(SIGXFSZ, handler);
        CHECK(!ok);
        CHECK(!why.isEmpty());
        QFile f(path);
        CHECK(f.open(QIODevice::ReadOnly) && f.readAll() == "old");
    }
}
#endif
