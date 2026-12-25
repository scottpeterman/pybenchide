// tests/test_plugintab.cpp
//
// Plugin tabs in the window: SQL Bench driven through its widgets, a big
// table scrolled, stopping, crashing and restarting, forms, and closing.
#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <memory>

#include "acedqt/editorwidget.h"
#include "debugsession.h"
#include "mainwindow.h"
#include "pluginsetupdialog.h"
#include "plugintab.h"
#include "plugintable.h"
#include "qtpyte/terminalwidget.h"
#include "testutil.h"
#include "valueviewer.h"

using acedqt::EditorWidget;
using State = JsonRpcProcess::State;

namespace {

void put(const QString &path, const QByteArray &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

// Seconds to make, so one for all the cases: a million rows, and a few.
QString sampleDb() {
    static QTemporaryDir dir;
    const QString path = dir.filePath("net.db");
    if (!QFile::exists(path)) {
        QProcess p;
        p.start(DebugSession::interpreterPath(testPython()),
                {"-c",
                 "import sqlite3, sys\n"
                 "c = sqlite3.connect(sys.argv[1])\n"
                 "c.execute('create table macs (id integer primary key, mac text, port text, vlan int)')\n"
                 "c.executemany('insert into macs values (?,?,?,?)', ((i, '%012x' % i, 'xe-0/0/%d' % (i % 48), i % 4094)"
                 " for i in range(1000000)))\n"
                 "c.execute('create table devices (name text, note text, mtu int)')\n"
                 "c.execute('insert into devices values (?,?,?)', ('denver1', None, 9192))\n"
                 "c.execute('insert into devices values (?,?,?)', ('a&b', 'x' * 5000, 1500))\n"
                 "c.commit()\n",
                 path});
        p.waitForFinished(120000);
    }
    return path;
}

struct Window {
    MainWindow w;
    PluginTab *tab = nullptr;
    QTabWidget *bar = nullptr;

    Window() {
        w.resize(1100, 750);
        w.show();
        w.pythonField()->setText(testPython());
        for (const QString &d : w.linkedPlugins()) w.unlinkPlugin(d);
        // No test may stop at a message box.
        w.setPluginCloseConfirmation([](const QStringList &) { return true; });
    }
    bool open(const QString &dir, const QString &id) {
        QString error;
        if (!w.linkPlugin(dir, &error)) {
            std::fprintf(stderr, "link: %s\n", qUtf8Printable(error));
            return false;
        }
        tab = w.openPlugin(id);
        if (!tab) return false;
        for (QTabWidget *t : w.findChildren<QTabWidget *>())
            if (t->indexOf(tab) >= 0) bar = t;
        return ready();
    }
    bool ready() {
        const bool ok = waitFor([&] { return tab->client()->state() != State::Starting &&
                                             (tab->client()->state() != State::Ready ||
                                              !tab->findChildren<QWidget *>(QRegularExpression("^part:")).isEmpty()); },
                                30000) &&
                        tab->client()->state() == State::Ready;
        dumpOnFail(!ok, "plugin", tab->client()->lastError() + "\n" + tab->logView()->toPlainText());
        return ok;
    }
    bool openSample() {
        const QString db = sampleDb();
        tab->setHostHandler([db](const QString &m, const QJsonObject &, QJsonValue *r) {
            if (m == "host/pickFile") *r = db;
            return m == "host/pickFile";
        });
        part<QPushButton>("open")->click();
        return waitFor([&] { return tab->status().startsWith("Opened"); }, 10000);
    }
    template <class T> T *part(const char *id) const {
        return qobject_cast<T *>(tab->part(QString::fromLatin1(id)));
    }
    PluginTable *table() const { return part<PluginTable>("result"); }
    QString cell(int row, int col) const {
        return table()->model()->index(row, col).data().toString();
    }
    void sql(const QString &text) {
        auto *ed = part<EditorWidget>("query");
        ed->setText(text);
        QKeyEvent k(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier);
        QCoreApplication::sendEvent(ed, &k);
    }
    bool rowsAre(int n) {
        return waitFor([&] { return table()->model()->rowCount() == n && !tab->isBusy(); }, 10000);
    }
};

// A plugin of the test's own.
struct Own {
    QTemporaryDir dir;
    explicit Own(const QByteArray &body) {
        put(dir.filePath("plugin.json"),
            "{\"id\": \"own\", \"name\": \"Own\", \"version\": \"1\", \"protocol\": 1, \"main\": \"main.py\"}");
        put(dir.filePath("main.py"),
            "from pybenchide_plugin import *\nplugin = Plugin()\n" + body + "\nplugin.run()\n");
    }
};

const QString kBench = QStringLiteral(PYBENCHIDE_PLUGINS "/sqlbench");

}  // namespace

TEST(plugintab_sql_bench_browses_and_queries) {
    Window t;
    if (!t.open(kBench, "sqlbench")) { CHECK(false); return; }
    CHECK(t.w.currentEditor() == nullptr);
    CHECK(t.w.currentPluginTab() == t.tab);
    CHECK(t.openSample());
    CHECK(waitFor([&] { return !t.tab->isBusy(); }, 5000));
    CHECK(t.bar->tabText(t.bar->indexOf(t.tab)) == "SQL Bench: net.db");  // and no busy dot left
    auto *tree = t.part<QTreeWidget>("schema");
    CHECK(waitFor([&] { return tree->topLevelItemCount() == 1; }, 10000));
    if (tree->topLevelItemCount() != 1) return;
    tree->topLevelItem(0)->setExpanded(true);
    CHECK(waitFor([&] { return tree->topLevelItem(0)->childCount() == 2; }, 10000));
    CHECK(tree->topLevelItem(0)->child(0)->text(0) == "devices");
    Q_EMIT tree->itemActivated(tree->topLevelItem(0)->child(0), 0);
    CHECK(t.rowsAre(2));
    CHECK(waitFor([&] { return t.cell(0, 0) == "denver1"; }, 5000));
    CHECK(t.cell(0, 1) == "NULL");
    CHECK(t.cell(0, 2) == "9192");
    CHECK(t.table()->model()->index(0, 2).data(Qt::TextAlignmentRole).toInt() & Qt::AlignRight);

    // An error is the status line, and the next query clears it.
    t.sql("select nope");
    CHECK(waitFor([&] { return t.tab->status().contains("no such column"); }, 10000));
    t.sql("select 1 as one; select 2 as two");
    CHECK(waitFor([&] { return t.table()->model()->headerData(0, Qt::Horizontal).toString() == "two" ||
                               t.table()->model()->headerData(0, Qt::Horizontal).toString() == "one"; }, 10000));
    CHECK(!t.tab->status().contains("no such column"));

    // The tree keeps what was open over a reload.
    // The item's own key: on Windows its path has backslashes.
    const QJsonValue key = tree->topLevelItem(0)->data(0, Qt::UserRole + 1).toJsonValue();
    CHECK(key.isArray());
    t.tab->client()->sendEvent("schema", "menu", {{"node", key}, {"item", "Make Read-Only"}}, {});
    pump(300);
    // And Recent Queries, by now.
    CHECK(waitFor([&] { return tree->topLevelItemCount() == 2 && tree->topLevelItem(0)->isExpanded() &&
                               tree->topLevelItem(0)->childCount() == 2; }, 10000));
}

TEST(plugintab_cells_open_whole_and_copy) {
    Window t;
    if (!t.open(kBench, "sqlbench") || !t.openSample()) { CHECK(false); return; }
    t.sql("select name, note, mtu from devices");
    CHECK(t.rowsAre(2));
    CHECK(waitFor([&] { return t.cell(1, 0) == "a&b"; }, 5000));
    Q_EMIT t.table()->cellOpened(1, 1);
    CHECK(waitFor([&] { return t.tab->findChild<ValueViewer *>() != nullptr; }, 5000));
    if (auto *v = t.tab->findChild<ValueViewer *>()) CHECK_EQ(int(v->text().size()), 5000);
    t.table()->selectAll();
    t.table()->copySelection();
    CHECK(waitFor([&] { return t.tab->status().startsWith("Copied 2 rows"); }, 5000));
    CHECK(t.tab->status().contains("cut"));
    CHECK(QGuiApplication::clipboard()->text().startsWith("denver1\t\t9192\na&b\txxx"));
    // Not setCurrentIndex(): Qt still holds the made-up Ctrl+Enter's Ctrl, and
    // would take it for a Ctrl+click.
    t.table()->selectionModel()->select(t.table()->model()->index(1, 1),
                                        QItemSelectionModel::ClearAndSelect);
    t.table()->copySelection();
    CHECK(waitFor([&] { return QGuiApplication::clipboard()->text().size() == 5000; }, 5000));
}

TEST(plugintab_values_are_edited_in_the_table) {
    Window t;
    if (!t.open(kBench, "sqlbench") || !t.openSample()) { CHECK(false); return; }
    const QString pick = "select name, note, mtu from devices order by rowid";
    t.sql(pick);
    CHECK(t.rowsAre(2));
    CHECK(waitFor([&] { return t.cell(0, 0) == "denver1"; }, 5000));
    auto *table = t.table();
    const auto editor = [&] { return table->findChild<QLineEdit *>("cellEditor"); };
    // Read-only: as before, a window to read it in.
    table->openCell(0, 0);
    CHECK(editor() == nullptr);
    CHECK(waitFor([&] { return t.tab->findChild<ValueViewer *>() != nullptr; }, 5000));
    if (auto *v = t.tab->findChild<ValueViewer *>()) {
        CHECK(v->view()->isReadOnly());
        CHECK(!v->saveButton()->isVisible());
        delete v;
    }
    t.tab->setHostHandler([](const QString &, const QJsonObject &, QJsonValue *r) {
        *r = true;
        return true;
    });
    t.part<QPushButton>("changes")->click();
    CHECK(waitFor([&] { return t.rowsAre(2) && table->tableModel()->canEdit(0, 2); }, 10000));

    const auto type = [&](int row, int column, const QString &text) {
        table->openCell(row, column);
        QLineEdit *e = editor();
        CHECK(e != nullptr);
        if (!e) return;
        e->setText(text);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QCoreApplication::sendEvent(e, &enter);
        CHECK(waitFor([&] { return editor() == nullptr; }, 5000));
    };
    type(0, 2, "1500");
    CHECK(waitFor([&] { return t.cell(0, 2) == "1500"; }, 5000));
    CHECK(waitFor([&] { return !t.tab->isBusy(); }, 5000));
    type(0, 2, "lots");
    CHECK(waitFor([&] { return t.tab->status().contains("needs a number"); }, 5000));
    CHECK(t.cell(0, 2) == "1500");
    // Opened, and left as it was: NULL is still NULL.
    CHECK(t.cell(0, 1) == "NULL");
    type(0, 1, "");
    pump(200);
    CHECK(t.cell(0, 1) == "NULL");
    // Escape changes nothing.
    table->openCell(0, 0);
    if (QLineEdit *e = editor()) {
        e->setText("no");
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QCoreApplication::sendEvent(e, &esc);
    }
    pump(200);
    CHECK(t.cell(0, 0) == "denver1");

    // More than a line has a window, and its line ends stay as they are.
    CHECK(waitFor([&] { return !t.tab->isBusy(); }, 5000));
    t.sql("update devices set note = 'one' || char(13, 10) || 'two' where rowid = 1");
    CHECK(waitFor([&] { return t.tab->status().contains("1 row changed"); }, 10000));
    t.sql(pick);
    CHECK(waitFor([&] { return t.cell(0, 1).startsWith("one"); }, 10000));
    table->openCell(0, 1);
    CHECK(editor() == nullptr);
    CHECK(waitFor([&] { return t.tab->findChild<ValueViewer *>() != nullptr; }, 5000));
    QPointer<ValueViewer> v = t.tab->findChild<ValueViewer *>();
    if (!v) return;
    CHECK(!v->view()->isReadOnly());
    CHECK(!v->saveButton()->isEnabled());
    v->view()->appendPlainText("three");
    CHECK(v->saveButton()->isEnabled());
    v->reject();  // the first time it only says that there are changes
    CHECK(v && v->isVisible());
    v->saveButton()->click();
    CHECK(waitFor([&] { return v.isNull() || !v->isVisible(); }, 5000));
    CHECK(waitFor([&] { return t.cell(0, 1).contains("three"); }, 5000));
    t.sql("select hex(note) from devices order by rowid");
    CHECK(waitFor([&] { return t.cell(0, 0) == "6F6E650D0A74776F0D0A7468726565"; }, 10000));
}

TEST(plugintab_a_million_rows_scroll) {
    Window t;
    if (!t.open(kBench, "sqlbench") || !t.openSample()) { CHECK(false); return; }
    t.sql("select * from macs");
    auto *m = t.table()->tableModel();
    CHECK(waitFor([&] { return m->rowCount() > 0 && t.cell(0, 0) == "0"; }, 10000));
    CHECK(m->rowCount() < 5000);  // not read to its end for nothing
    // To the end, as holding the scrollbar down does.
    QElapsedTimer clock;
    clock.start();
    QScrollBar *sb = t.table()->verticalScrollBar();
    CHECK(waitFor([&] {
        sb->setValue(sb->maximum());
        return m->rowCount() == 1000000 && !m->canFetchMore({});
    }, 120000));
    const qint64 toEnd = clock.elapsed();
    sb->setValue(sb->maximum());
    CHECK(waitFor([&] { return t.cell(999999, 0) == "999999"; }, 10000));
    // Then anywhere, with only the pages around it kept.
    clock.restart();
    qint64 worst = 0;
    for (int i = 0; i < 150; ++i) {
        const int row = (i * 7919LL * 131) % 999000;
        QElapsedTimer one;
        one.start();
        t.table()->scrollTo(m->index(row, 0), QAbstractItemView::PositionAtTop);
        CHECK(waitFor([&] { return t.cell(row, 0) == QString::number(row); }, 5000));
        worst = std::max(worst, one.elapsed());
    }
    if (!qEnvironmentVariableIsEmpty("PYBENCHIDE_TIMES"))
        std::fprintf(stderr, "  to the end of 1M rows %lld ms; 150 jumps %lld ms, worst %lld ms\n",
                     toEnd, clock.elapsed(), worst);
    CHECK(m->keptPages() <= PluginTableModel::kKeptPages);
    // Select All and Copy is a message, not a frozen window.
    t.table()->selectAll();
    clock.restart();
    t.table()->copySelection();
    CHECK(clock.elapsed() < 1000);
    CHECK(t.tab->status().startsWith("Not copied"));
}

TEST(plugintab_stop_ends_a_query_and_a_killed_plugin_leaves_the_window) {
    Window t;
    if (!t.open(kBench, "sqlbench") || !t.openSample()) { CHECK(false); return; }
    const QString endless =
        "with recursive n(i) as (select 1 union all select i+1 from n) select max(i) from n";
    t.sql(endless);
    auto *stop = t.tab->findChild<QPushButton *>("pluginStop");
    CHECK(waitFor([&] { return stop->isVisible(); }, 5000));
    CHECK(t.tab->isBusy());
    CHECK(t.bar->tabText(t.bar->indexOf(t.tab)).endsWith(QChar(0x25cf)));
    t.sql(endless);  // a second one is not queued behind it
    CHECK(t.tab->status().contains("Still working"));
    stop->click();
    CHECK(waitFor([&] { return !t.tab->isBusy(); }, 5000));
    CHECK(t.tab->status() == "Stopped");
    CHECK(!stop->isVisible());

    // Killed from outside, mid-query. The SQL typed is still there after.
    t.sql(endless);
    pump(200);
    const qint64 pid = t.tab->client()->processId();
#ifdef Q_OS_WIN
    QProcess::execute("taskkill", {"/F", "/PID", QString::number(pid)});
#else
    QProcess::execute("kill", {"-9", QString::number(pid)});
#endif
    CHECK(waitFor([&] { return t.tab->endedBar()->isVisible(); }, 5000));
    CHECK(!t.tab->isBusy());
    QTemporaryDir d;
    put(d.filePath("a.py"), "a = 1\n");
    CHECK(t.w.openPath(d.filePath("a.py")) != nullptr);
    t.tab->findChild<QPushButton *>("pluginRestart")->click();
    CHECK(waitFor([&] { return t.tab->client()->state() == State::Ready &&
                               !t.tab->endedBar()->isVisibleTo(t.tab); }, 30000));
    CHECK(waitFor([&] { return t.part<QTreeWidget>("schema") &&
                               t.part<QTreeWidget>("schema")->topLevelItemCount() == 2; }, 10000));
    CHECK(t.part<EditorWidget>("query")->text() == endless);
}

TEST(plugintab_closing_asks_when_busy_and_ends_the_process) {
    Window t;
    if (!t.open(kBench, "sqlbench") || !t.openSample()) { CHECK(false); return; }
    QTemporaryDir d;
    put(d.filePath("a.py"), "a = 1\n");
    t.w.openPath(d.filePath("a.py"));
    const int index = t.bar->indexOf(t.tab);
    t.sql("with recursive n(i) as (select 1 union all select i+1 from n) select max(i) from n");
    QStringList asked;
    bool yes = false;
    t.w.setPluginCloseConfirmation([&](const QStringList &n) { asked = n; return yes; });
    Q_EMIT t.bar->tabCloseRequested(index);
    CHECK_EQ(int(asked.size()), 1);
    CHECK_EQ(int(t.w.pluginTabs().size()), 1);
    // The menu's Close Others takes plugin tabs too, and has Restart.
    const std::unique_ptr<QMenu> own(t.w.buildTabMenu(index));
    CHECK(own && own->findChild<QAction *>("tabRestartPlugin"));
    yes = true;
    QPointer<PluginTab> gone(t.tab);
    const std::unique_ptr<QMenu> menu(t.w.buildTabMenu(1 - index));
    menu->findChild<QAction *>("tabCloseOthers")->trigger();
    CHECK(t.w.pluginTabs().isEmpty());
    CHECK_EQ(t.bar->count(), 1);
    CHECK(waitFor([&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return gone.isNull();
    }, 5000));
}

// A path and Go take one line. More fields than that, and the button is below.
TEST(plugintab_a_form_of_one_field_is_one_line) {
    Own own("@plugin.on_start\n"
            "def start(ctx):\n"
            "    ctx.show(column(form('go', field('path', 'Here'), submit='Go'),\n"
            "                    row(button('up', 'Up'), form('find', field('name', ''), submit='Filter')),\n"
            "                    form('two', field('a'), field('b'))))\n");
    Window t;
    if (!t.open(own.dir.path(), "own")) { CHECK(false); return; }
    pump(50);
    const auto beside = [&](const char *form, const char *field) {
        QWidget *w = t.tab->part(form);
        auto *edit = w->findChild<QLineEdit *>(QStringLiteral("field:") + field);
        auto *ok = w->findChild<QPushButton *>("formSubmit");
        const int middle = ok->mapTo(w, ok->rect().center()).y();
        return ok->x() > edit->x() && middle > edit->y() && middle < edit->geometry().bottom();
    };
    CHECK(beside("go", "path"));
    CHECK(beside("find", "name"));
    CHECK(!beside("two", "b"));
    // In a row it has the room that is left.
    CHECK(t.tab->part("find")->width() > t.tab->part("go")->width() / 2);
}

TEST(plugintab_forms_send_typed_values) {
    Own own("@plugin.on_start\n"
            "def start(ctx):\n"
            "    ctx.show(column(form('f', field('host', 'Host & port'), field('port', kind='number', value=22),\n"
            "        field('pw', kind='password'), field('how', kind='choice', choices=['key', 'password'], value='password'),\n"
            "        field('save', kind='check', value=True), submit='Connect'), label('<b>x</b>', id='said')))\n"
            "@plugin.on('f', 'submit')\n"
            "def submit(ctx, event):\n"
            "    ctx.update('said', text=repr(sorted(event.values.items())))\n"
            "    ctx.update('f', values={'host': 'seattle1'})\n"
            "    print('hello from the plugin')\n");
    Window t;
    if (!t.open(own.dir.path(), "own")) { CHECK(false); return; }
    auto *said = t.part<QLabel>("said");
    CHECK(said->textFormat() == Qt::PlainText);
    auto field = [&](const char *n) { return t.tab->findChild<QWidget *>(QStringLiteral("field:") + n); };
    static_cast<QLineEdit *>(field("host"))->setText("denver1");
    auto *pw = static_cast<QLineEdit *>(field("pw"));
    CHECK(pw->echoMode() == QLineEdit::Password);
    pw->setText("s3cret");
    t.w.findChild<QAction *>("logTraffic")->setChecked(true);
    t.tab->findChild<QPushButton *>("formSubmit")->click();
    CHECK(waitFor([&] { return said->text().startsWith("["); }, 10000));
    CHECK(said->text() == "[('host', 'denver1'), ('how', 'password'), ('port', 22), ('pw', 's3cret'), ('save', True)]");
    CHECK(waitFor([&] { return static_cast<QLineEdit *>(field("host"))->text() == "seattle1"; }, 5000));
    CHECK(waitFor([&] { return t.tab->logView()->toPlainText().contains("hello from the plugin"); }, 5000));
    // The traffic is in the Debugger Log, the password not.
    const QString log = t.w.debugLogView()->toPlainText();
    CHECK(log.contains("own >>>") && log.contains("denver1"));
    // The label's text is the plugin's own doing; what was sent is not shown.
    CHECK(!log.section("ui/event", 1, 1).section('\n', 0, 0).contains("s3cret"));
    t.w.findChild<QAction *>("logTraffic")->setChecked(false);
}

TEST(plugintab_open_file_and_unknown_parts) {
    QTemporaryDir d;
    put(d.filePath("x.py"), "a = 1\nb = 2\nc = 3\n");
    Own own("@plugin.on_start\n"
            "def start(ctx):\n"
            "    ctx.show(column(button('go', 'Go'), button('bad', 'Bad'), {'type': 'gauge', 'id': 'g'}))\n"
            "@plugin.on('go', 'click')\n"
            "def go(ctx, event):\n"
            "    ctx.open_file(" + QJsonDocument(QJsonArray{d.filePath("x.py")}).toJson(QJsonDocument::Compact) + "[0], line=3)\n"
            "@plugin.on('bad', 'click')\n"
            "def bad(ctx, event):\n"
            "    ctx.open_file('/no/such/file.py')\n");
    Window t;
    if (!t.open(own.dir.path(), "own")) { CHECK(false); return; }
    CHECK(t.tab->logView()->toPlainText().contains("gauge"));
    t.part<QPushButton>("bad")->click();
    CHECK(waitFor([&] { return t.tab->status().contains("not opened"); }, 10000));
    t.part<QPushButton>("go")->click();
    CHECK(waitFor([&] { return t.w.currentEditor() != nullptr; }, 10000));
    if (EditorWidget *ed = t.w.currentEditor()) CHECK_EQ(ed->cursor().row, 2);
}

TEST(plugintab_linking) {
    Window t;
    QString error;
    QTemporaryDir empty;
    CHECK(!t.w.linkPlugin(empty.path(), &error));
    CHECK(error.contains("plugin.json"));
    CHECK(t.w.linkPlugin(kBench, &error));
    CHECK(t.w.linkPlugin(kBench, &error));
    CHECK_EQ(int(t.w.linkedPlugins().size()), 1);
    QTemporaryDir copy;
    for (const char *f : {"plugin.json", "main.py"}) QFile::copy(kBench + "/" + f, copy.filePath(f));
    CHECK(!t.w.linkPlugin(copy.path(), &error));  // the same id
    CHECK(error.contains("same id"));
    auto *menu = t.w.findChild<QMenu *>("pluginMenu");
    Q_EMIT menu->aboutToShow();
    CHECK(t.w.findChild<QAction *>("plugin:sqlbench") != nullptr);
    CHECK(t.w.openPlugin("nothing") == nullptr);
    t.w.unlinkPlugin(t.w.linkedPlugins().value(0));
    CHECK(t.w.linkedPlugins().isEmpty());
}

// The SFTP plugin's picture, with a copy made in it by clicking.
// PYBENCHIDE_SHOT_SFTP is "[user@]host[:port] key-file here there": a server,
// a folder of this machine and one of the server's, with files to show.
TEST(sftp_plugin_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    const QStringList at = qEnvironmentVariable("PYBENCHIDE_SHOT_SFTP").split(' ');
    if (shot.isEmpty() || at.size() != 4) return;
    Window t;
    t.w.setAppearance(appearance::Mode::Dark);
    t.w.resize(1200, 700);
    for (QDockWidget *d : t.w.findChildren<QDockWidget *>()) d->hide();
    QString why;
    CHECK(t.w.linkPlugin(QStringLiteral(PYBENCHIDE_PLUGINS "/sftp"), &why));
    if (!t.w.openPlugin("sftp") && t.w.pluginSetupDialog()) {
        QPushButton *go = t.w.pluginSetupDialog()->goButton();
        CHECK(waitFor([&] { return go->isEnabled(); }, 30000));
        go->click();
        CHECK(waitFor([&] { return !t.w.pluginTabs().isEmpty(); }, 120000));
    }
    for (PluginTab *opened : t.w.pluginTabs()) delete opened;
    if (!t.open(QStringLiteral(PYBENCHIDE_PLUGINS "/sftp"), "sftp")) { CHECK(false); return; }
    t.tab->setHostHandler([](const QString &, const QJsonObject &, QJsonValue *r) {
        *r = true;
        return true;
    });
    const auto fill = [&](const char *form, const char *field, const QString &text) {
        t.tab->part(form)->findChild<QLineEdit *>(QStringLiteral("field:") + field)->setText(text);
    };
    const auto submit = [&](const char *form) {
        t.tab->part(form)->findChild<QPushButton *>("formSubmit")->click();
    };
    fill("local_go", "path", at[2]);
    submit("local_go");
    fill("connect", "host", at[0]);
    fill("connect", "key", at[1]);
    pump(400);
    t.w.grab().save(shot + "-plugin-sftp-connect.png");
    submit("connect");
    if (!waitFor([&] { return t.part<QPushButton>("upload")->isEnabled(); }, 20000)) {
        std::fprintf(stderr, "%s\n", qPrintable(t.part<qtpyte::TerminalWidget>("term")->screenText()));
        CHECK(false);
        return;
    }
    fill("remote_go", "path", at[3]);
    submit("remote_go");
    auto *here = t.part<QTreeWidget>("local"), *there = t.part<QTreeWidget>("remote");
    const auto item = [](QTreeWidget *tree, bool folder) {
        QTreeWidgetItem *found = nullptr;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            if (tree->topLevelItem(i)->text(0).contains(QStringLiteral(" \u00b7 ")) != folder)
                found = tree->topLevelItem(i);
        return found;
    };
    pump(500);
    CHECK(waitFor([&] { return item(here, false) && item(there, true); }, 10000));
    here->setCurrentItem(item(here, false));
    item(there, true)->setExpanded(true);
    there->setCurrentItem(item(there, true));
    CHECK(waitFor([&] { return t.part<QLabel>("up")->text().contains(" to "); }, 5000));
    t.part<QPushButton>("upload")->click();
    auto *term = t.part<qtpyte::TerminalWidget>("term");
    CHECK(waitFor([&] { return term->screenText().contains("Uploaded"); }, 20000));
    // To the folder that was selected, though that was still being read.
    CHECK(term->screenText().contains(at[3] + "/" + item(there, true)->text(0)));
    pump(600);
    t.w.grab().save(shot + "-plugin-sftp.png");
}

// The plugins' pictures for the docs. PYBENCHIDE_SHOT is where they go, and
// PYBENCHIDE_SHOT_DEVICE the address the made-up switch of
// tests/fixtures/demo_device.py listens on, port 22: an RFC 5737 one put on
// the loopback interface looks better than 127.0.0.1. Nothing in them is real.
TEST(readme_plugin_screenshots) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    const auto quiet = [](MainWindow &w) {
        w.setAppearance(appearance::Mode::Dark);
        w.resize(1200, 700);
        // Nothing is being debugged: as anyone would close them.
        for (QDockWidget *d : w.findChildren<QDockWidget *>())
            if (w.dockWidgetArea(d) == Qt::RightDockWidgetArea) d->hide();
        w.statusBar()->clearMessage();
    };
    {
        QTemporaryDir dir;
        const QString db = dir.filePath("network.db");
        QProcess p;
        p.start(DebugSession::interpreterPath(testPython()),
                {"-c",
                 "import sqlite3, sys\n"
                 "c = sqlite3.connect(sys.argv[1])\n"
                 "c.execute('create table devices (name text primary key, site text, address text, role text, mtu int, notes text)')\n"
                 "c.execute('create table interfaces (device text, name text, status text, mtu int)')\n"
                 "n = 0\n"
                 "for site in ('Denver', 'Miami', 'Seattle', 'Tampa'):\n"
                 "    for i in range(1, 9):\n"
                 "        n += 1\n"
                 "        c.execute('insert into devices values (?,?,?,?,?,?)', (f'{site.lower()}{i}', site,\n"
                 "            f'192.0.2.{10 + n}', 'router' if i < 3 else 'switch', 9214 if i < 7 else 1500,\n"
                 "            'Replace in spring' if i == 8 else None))\n"
                 "        for j in range(1, 5):\n"
                 "            c.execute('insert into interfaces values (?,?,?,?)', (f'{site.lower()}{i}', f'Ethernet{j}', 'up' if j < 4 else 'down', 9214))\n"
                 "c.commit()\n",
                 db});
        p.waitForFinished(30000);
        Window t;
        quiet(t.w);
        if (!t.open(kBench, "sqlbench")) { CHECK(false); return; }
        t.tab->setHostHandler([db](const QString &m, const QJsonObject &, QJsonValue *r) {
            *r = m == "host/pickFile" ? QJsonValue(db) : QJsonValue(true);
            return true;
        });
        t.part<QPushButton>("open")->click();
        auto *tree = t.part<QTreeWidget>("schema");
        CHECK(waitFor([&] { return tree->topLevelItemCount() >= 1; }, 10000));
        QTreeWidgetItem *top = tree->topLevelItem(tree->topLevelItemCount() - 1);
        top->setExpanded(true);
        CHECK(waitFor([&] { return top->childCount() == 2; }, 10000));
        top->child(0)->setExpanded(true);
        t.part<QPushButton>("changes")->click();
        CHECK(waitFor([&] { return t.part<QPushButton>("changes")->text() == "Make Read-Only"; }, 5000));
        t.sql("-- What still has a small MTU?\nselect name, site, address, role, mtu, notes\n"
              "from devices\nwhere mtu < 9000\norder by site, name;\n");
        CHECK(t.rowsAre(8));
        CHECK(waitFor([&] { return t.cell(0, 0) == "denver7"; }, 5000));
        top = tree->topLevelItem(0);
        CHECK(waitFor([&] { return top->isExpanded() && top->childCount() == 2; }, 5000));
        if (top->childCount()) top->child(0)->setExpanded(true);
        CHECK(waitFor([&] { return !t.tab->isBusy(); }, 5000));
        t.table()->openCell(0, 4);
        if (auto *e = t.table()->findChild<QLineEdit *>("cellEditor")) {
            e->setText("9214");
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QCoreApplication::sendEvent(e, &enter);
        }
        CHECK(waitFor([&] { return t.cell(0, 4) == "9214"; }, 5000));
        t.table()->openCell(2, 4);
        pump(400);
        t.w.grab().save(shot + "-plugin-sqlbench.png");
    }
    const QString host = qEnvironmentVariable("PYBENCHIDE_SHOT_DEVICE", "127.0.0.1");
    QProcess device;
    device.start(DebugSession::interpreterPath(testPython()),
                 {fixture("demo_device.py"), host, host == "127.0.0.1" ? "0" : "22"});
    if (!device.waitForReadyRead(20000)) {
        std::fprintf(stderr, "%s\n", device.readAllStandardError().constData());
        CHECK(false);
        return;
    }
    const QByteArray port = device.readLine().trimmed().split(' ').value(1);
    QTemporaryDir dir;
    QByteArray yaml;
    const char *sites[] = {"Denver", "Miami", "Seattle", "Tampa"};
    int n = 10;
    for (const char *site : sites) {
        yaml += QByteArray("- folder_name: ") + site + "\n  sessions:\n";
        for (int i = 1; i <= 3; ++i) {
            const bool first = ++n == 11;
            yaml += "  - {display_name: " + QByteArray(site).toLower() + QByteArray::number(i) + ", host: " +
                    (first ? host.toLatin1() : "192.0.2." + QByteArray::number(n)) +
                    (first ? ", port: " + port : QByteArray()) + ", username: admin}\n";
        }
    }
    put(dir.filePath("sessions.yaml"), yaml);
    Window t;
    quiet(t.w);
    // Its packages first, from PyPI.
    QString why;
    CHECK(t.w.linkPlugin(QStringLiteral(PYBENCHIDE_PLUGINS "/ssh"), &why));
    if (!t.w.openPlugin("ssh") && t.w.pluginSetupDialog()) {
        QPushButton *go = t.w.pluginSetupDialog()->goButton();
        CHECK(waitFor([&] { return go->isEnabled(); }, 30000));
        go->click();
        CHECK(waitFor([&] { return !t.w.pluginTabs().isEmpty(); }, 120000));
    }
    for (PluginTab *opened : t.w.pluginTabs()) delete opened;
    if (!t.open(QStringLiteral(PYBENCHIDE_PLUGINS "/ssh"), "ssh")) { CHECK(false); return; }
    t.tab->setHostHandler([&](const QString &m, const QJsonObject &, QJsonValue *r) {
        *r = m == "host/pickFile" ? QJsonValue(dir.filePath("sessions.yaml")) : QJsonValue(true);
        return true;
    });
    t.part<QPushButton>("file")->click();
    auto *tree = t.part<QTreeWidget>("sessions");
    CHECK(waitFor([&] { return tree->topLevelItemCount() == 4; }, 10000));
    for (int i = 0; i < tree->topLevelItemCount(); ++i) tree->topLevelItem(i)->setExpanded(true);
    CHECK(waitFor([&] { return tree->topLevelItemCount() == 4 && tree->topLevelItem(0)->childCount() == 3; }, 10000));
    Q_EMIT tree->itemActivated(tree->topLevelItem(0)->child(0), 0);
    auto *term = t.part<qtpyte::TerminalWidget>("term");
    CHECK(waitFor([&] { return term->screenText().contains("password:"); }, 20000));
    term->send("demo\r");
    CHECK(waitFor([&] { return term->screenText().contains("denver1#"); }, 20000));
    // From the top, whatever the layout did before.
    CHECK(term->screenText().trimmed().startsWith("Connecting") && !term->screenText().startsWith("\n"));
    for (const char *c : {"show version", "show ip bgp summary", "show lldp neighbors"}) {
        term->send(QString::fromLatin1(c) + "\r");
        pump(300);
    }
    pump(400);
    t.w.grab().save(shot + "-plugin-ssh.png");
    t.part<QPushButton>("add")->click();
    CHECK(waitFor([&] { return t.tab->part("session")->isVisible(); }, 5000));
    CHECK(t.tab->part("session")->findChild<QLineEdit *>("field:folder")->text() == "Denver");
    pump(300);
    t.w.grab().save(shot + "-plugin-ssh-session.png");
    device.kill();
    device.waitForFinished(5000);
}
