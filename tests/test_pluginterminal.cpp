// tests/test_pluginterminal.cpp
//
// The `terminal` part, against a small plugin that behaves like a shell, and
// the keys a terminal has to get before pybenchide's shortcuts do, in a
// plugin's tab and in the bottom panel.
#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>

#include "acedqt/editorwidget.h"
#include "mainwindow.h"
#include "plugintab.h"
#include "qtpyte/terminalwidget.h"
#include "terminaltab.h"
#include "testutil.h"

// What QTest::keyClick() calls: the shortcuts get the key first, after a
// ShortcutOverride to the widget. True when one took it.
QT_BEGIN_NAMESPACE
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k,
                                               Qt::KeyboardModifiers mods,
                                               const QString &text = QString(),
                                               bool autorep = false, ushort count = 1);
QT_END_NAMESPACE

using State = JsonRpcProcess::State;

namespace {

void put(const QString &path, const QByteArray &text) {
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

// Echoes what is typed as its codes, says its size, and floods on request.
const char *kShell =
    "from pybenchide_plugin import *\n"
    "import time\n"
    "plugin = Plugin()\n"
    "@plugin.on_start\n"
    "def start(ctx):\n"
    "    ctx.show(column(row(button('flood', 'Flood'), button('die', 'Die'), label('', id='said')), terminal('term')))\n"
    "    ctx.terminal('term').focus()\n"
    "@plugin.on_input('term')\n"
    "def typed(ctx, data):\n"
    "    if data == b'\\x03':\n"
    "        ctx.update('said', text='^C')\n"
    "    else:\n"
    "        ctx.terminal('term').write('<' + ' '.join('%02x' % b for b in data) + '>')\n"
    "@plugin.on_resize('term')\n"
    "def resized(ctx, cols, rows):\n"
    "    ctx.terminal('term').write(f'\\r\\nsize {cols}x{rows}\\r\\n')\n"
    "@plugin.on('flood', 'click')\n"
    "def flood(ctx, event):\n"
    "    line = b'interface xe-0/0/1 description \\x1b[32mup\\x1b[0m to a far device 0123456789\\r\\n'\n"
    "    while not ctx.cancelled:\n"
    "        ctx.terminal('term').write(line * 200)\n"
    "@plugin.on('die', 'click')\n"
    "def die(ctx, event):\n"
    "    import os\n"
    "    ctx.terminal('term').write('last words\\r\\n')\n"
    "    time.sleep(0.3)\n"
    "    os._exit(7)\n"
    "plugin.run()\n";

struct Shell {
    QTemporaryDir dir;
    MainWindow w;
    PluginTab *tab = nullptr;
    qtpyte::TerminalWidget *term = nullptr;

    Shell() {
        w.resize(1000, 700);
        w.show();
        w.activateWindow();
        w.pythonField()->setText(testPython());
        for (const QString &d : w.linkedPlugins()) w.unlinkPlugin(d);
        w.setPluginCloseConfirmation([](const QStringList &) { return true; });
        put(dir.filePath("main.py"), kShell);
        put(dir.filePath("plugin.json"),
            "{\"id\": \"shell\", \"name\": \"Shell\", \"version\": \"1\", \"protocol\": 1, \"main\": \"main.py\"}");
    }
    ~Shell() {
        for (const QString &d : w.linkedPlugins()) w.unlinkPlugin(d);
    }
    bool open() {
        QString error;
        if (!w.linkPlugin(dir.path(), &error)) return false;
        tab = w.openPlugin("shell");
        if (!tab) return false;
        const bool ok = waitFor([&] {
            term = qobject_cast<qtpyte::TerminalWidget *>(tab->part("term"));
            return (term && text().contains("size ")) || tab->client()->state() == State::Failed;
        }, 30000) && term;
        dumpOnFail(!ok, "plugin", tab->client()->lastError() + "\n" + tab->logView()->toPlainText());
        return ok;
    }
    QString text() const { return term->sessionText(); }
};

// As the window system delivers a key.
void press(QWidget *w, int key, Qt::KeyboardModifiers mods = Qt::NoModifier,
           const QString &text = QString()) {
    if (qt_sendShortcutOverrideEvent(w, 0, key, mods, text)) return;
    QKeyEvent k(QEvent::KeyPress, key, mods, text);
    QApplication::sendEvent(w, &k);
}

// The key marked Control.
#ifdef Q_OS_MACOS
const Qt::KeyboardModifier kControl = Qt::MetaModifier;
#else
const Qt::KeyboardModifier kControl = Qt::ControlModifier;
#endif

}  // namespace

TEST(pluginterm_types_and_knows_its_size) {
    Shell s;
    if (!s.open()) { CHECK(false); return; }
    const auto size = [&] {
        return QStringLiteral("size %1x%2").arg(s.term->columns()).arg(s.term->terminalRows());
    };
    CHECK(waitFor([&] { return s.text().contains(size()); }, 5000));
    const QString before = size();
    s.w.resize(700, 500);
    CHECK(waitFor([&] { return size() != before && s.text().contains(size()); }, 5000));
    CHECK(QApplication::focusWidget() == s.term);
    press(s.term, Qt::Key_A, Qt::NoModifier, "a");
    CHECK(waitFor([&] { return s.text().contains("<61>"); }, 5000));
    s.term->paste(QStringLiteral("\u00e9\n"));
    CHECK(waitFor([&] { return s.text().contains("<c3 a9 0d>"); }, 5000));
}

TEST(pluginterm_the_shell_gets_its_keys) {
    Shell s;
    // An editor open too: what Ctrl+D and the rest would act on otherwise.
    put(s.dir.filePath("a.py"), "a = 1\n");
    auto *ed = s.w.openPath(s.dir.filePath("a.py"));
    if (!s.open()) { CHECK(false); return; }
    s.term->setFocus();
    const struct { int key; const char *want; } keys[] = {
        {Qt::Key_D, "<04>"}, {Qt::Key_R, "<12>"}, {Qt::Key_F, "<06>"}, {Qt::Key_P, "<10>"},
        {Qt::Key_G, "<07>"}, {Qt::Key_S, "<13>"}, {Qt::Key_W, "<17>"}, {Qt::Key_O, "<0f>"},
        {Qt::Key_BracketRight, "<1d>"}};
    for (const auto &k : keys) {
        press(s.term, k.key, kControl);
        CHECK(!dumpOnFail(!waitFor([&] { return s.text().contains(k.want); }, 3000), k.want, s.text()));
    }
    press(s.term, Qt::Key_Tab, Qt::NoModifier, "\t");
    CHECK(waitFor([&] { return s.text().contains("<09>"); }, 3000));
    press(s.term, Qt::Key_Backtab, Qt::ShiftModifier);
    CHECK(waitFor([&] { return s.text().contains("<1b 5b 5a>"); }, 3000));
    CHECK(QApplication::focusWidget() == s.term);
    CHECK(!s.w.isRunning());
    CHECK(ed && !ed->isModified());
    // And the editor has them back when it is in front.
    s.w.openPath(s.dir.filePath("a.py"));
    ed->setFocus();
    press(ed, Qt::Key_D, Qt::ControlModifier);
    CHECK(ed->isModified());
    ed->setModified(false);
}

TEST(terminal_keys_in_the_bottom_panel) {
#ifndef Q_OS_WIN
    const QByteArray shell = qgetenv("SHELL");
    qputenv("SHELL", "/bin/sh");
    MainWindow w;
    w.show();
    w.activateWindow();
    TerminalTab *t = w.newTerminal();
    CHECK(t != nullptr);
    if (t) {
        t->terminal()->setFocus();
        t->send("stty -icanon -echo; dd bs=1 count=2 2>/dev/null | od -An -tx1; echo end\r");
        pump(500);
        press(t->terminal(), Qt::Key_Tab, Qt::NoModifier, "\t");
        press(t->terminal(), Qt::Key_D, kControl);
        CHECK(!dumpOnFail(!waitFor([&] { return t->text().contains("09 04"); }, 5000), "shell", t->text()));
        CHECK(QApplication::focusWidget() == t->terminal());
    }
    if (shell.isEmpty()) qunsetenv("SHELL");
    else qputenv("SHELL", shell);
#endif
}

TEST(pluginterm_a_flood_leaves_the_window_alive) {
    Shell s;
    if (!s.open()) { CHECK(false); return; }
    s.w.findChild<QAction *>("logTraffic")->setChecked(false);
    static_cast<QPushButton *>(s.tab->part("flood"))->click();
    CHECK(waitFor([&] { return s.text().contains("far device"); }, 5000));
    // The event loop's worst gap, and how long Ctrl+C takes to get there.
    QElapsedTimer all, gap;
    all.start();
    gap.start();
    qint64 worst = 0;
    while (all.elapsed() < 3000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        worst = std::max(worst, gap.restart());
    }
    all.restart();
    press(s.term, Qt::Key_C, kControl);
    CHECK(waitFor([&] { return static_cast<QLabel *>(s.tab->part("said"))->text() == "^C"; }, 5000));
    const qint64 typed = all.elapsed();
    s.tab->stopWork();
    CHECK(waitFor([&] { return !s.tab->isBusy(); }, 5000));
    if (!qEnvironmentVariableIsEmpty("PYBENCHIDE_TIMES"))
        std::fprintf(stderr, "  flood: event loop's worst gap %lld ms, Ctrl+C in %lld ms\n", worst, typed);
    CHECK(worst < 1000);
    CHECK(typed < 2000);
}

TEST(pluginterm_last_words_can_be_read_after_the_plugin_has_gone) {
    Shell s;
    if (!s.open()) { CHECK(false); return; }
    static_cast<QPushButton *>(s.tab->part("die"))->click();
    CHECK(waitFor([&] { return s.tab->client()->state() == State::Failed; }, 10000));
    CHECK(s.text().contains("last words"));
    CHECK(s.term->isEnabled());
    CHECK(!s.tab->part("flood")->isEnabled());
    s.term->selectAll();
    CHECK(s.term->selectedText().contains("last words"));
    press(s.term, Qt::Key_A, Qt::NoModifier, "a");  // nowhere to go, and no harm
}

TEST(pluginterm_traffic_log_has_neither_keys_nor_output) {
    Shell s;
    s.w.findChild<QAction *>("logTraffic")->setChecked(true);
    if (!s.open()) { CHECK(false); return; }
    s.term->paste("hunter2");
    CHECK(waitFor([&] { return s.text().contains("<68 75"); }, 5000));
    const QString log = s.w.debugLogView()->toPlainText();
    CHECK(log.contains("terminal/input"));
    CHECK(log.contains("terminal/output"));
    CHECK(!log.contains(QString::fromLatin1(QByteArray("hunter2").toBase64())));
    CHECK(!log.contains(QString::fromLatin1(QByteArray("<68 75 6e").toBase64())));
    s.w.findChild<QAction *>("logTraffic")->setChecked(false);
}
