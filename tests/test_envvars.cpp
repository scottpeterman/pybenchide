// tests/test_envvars.cpp
//
// Environment variables on run configurations: the env-file reader, the
// precedence between file and typed values, project.json, the dialog, and the
// variables reaching the script under Run, Debug and Run in Terminal, with
// names (never values) in the Output and a missing file stopping the start.
#include <QAction>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <ostream>

#include "envvars.h"
#include "mainwindow.h"
#include "project.h"
#include "runconfigdialog.h"
#include "terminaltab.h"
#include "testutil.h"
#include "venvutil.h"

inline std::ostream &operator<<(std::ostream &o, const QString &s) {
    return o << '"' << s.toStdString() << '"';
}
inline std::ostream &operator<<(std::ostream &o, const QStringList &l) {
    return o << '[' << l.join(", ").toStdString() << ']';
}

namespace {

void put(const QString &path, const QByteArray &data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(data);
}

QString valueOf(const envvars::Vars &vars, const QString &k) {
    for (const auto &p : vars)
        if (p.first == k) return p.second;
    return QStringLiteral("<unset>");
}

// A project with a script that prints the variables it was given.
struct Window {
    QTemporaryDir t;
    QString root, script;
    SettingsFile settings;
    MainWindow *w = nullptr;
    bool ok = false;
    Window() {
        root = QDir(t.path()).canonicalPath();
        script = root + "/envprobe.py";
        put(script,
            "import os\n"
            "for k in ('FROM_FILE', 'BOTH', 'TYPED', 'QUOTED', 'PYTHONIOENCODING'):\n"
            "    print('ENV', k, '=', os.environ.get(k, '<unset>'), flush=True)\n");
        put(root + "/.env",
            "# netlapse\n"
            "export FROM_FILE=file-value\n"
            "BOTH=from-file\n"
            "QUOTED=\"a b # not a comment\"\n");
        settings.write(toolsJson(testPython()));
        w = new MainWindow();
        w->resize(1200, 800);
        w->show();
        if (!w->openProject(root)) return;
        w->pythonField()->setText(testPython());
        Q_EMIT w->pythonField()->editingFinished();
        Project::RunConfig c;
        c.name = "envprobe";
        c.script = script;
        c.env = {"BOTH=typed-wins", "TYPED=typed-value"};
        c.envFile = root + "/.env";
        w->project()->runConfigs.append(c);
        w->selectRunConfig("envprobe");
        ok = true;
    }
    ~Window() {
        if (!w) return;
        w->stopAll();
        waitFor([&] { return !w->isRunning(); }, 15000);
        delete w;
    }
    QAction *action(const char *name) const { return w->findChild<QAction *>(name); }
    QString out() const {
        RunInstance *r = w->runFor("envprobe");
        return r && r->console ? r->console->toPlainText() : QString();
    }
    // The [pybenchide] env: line alone.
    QString envLine() const {
        for (const QString &l : out().split('\n'))
            if (l.startsWith("[pybenchide] env:")) return l;
        return {};
    }
};

void checkValues(const QString &text) {
    CHECK(text.contains("ENV FROM_FILE = file-value"));
    CHECK(text.contains("ENV BOTH = typed-wins"));       // typed beats the file
    CHECK(text.contains("ENV TYPED = typed-value"));
    CHECK(text.contains("ENV QUOTED = a b # not a comment"));
    CHECK(text.contains("ENV PYTHONIOENCODING = utf-8"));  // pybenchide's own still set
}

}  // namespace

// --- the reader ---------------------------------------------------------------

TEST(envvars_reads_dotenv_files_as_python_dotenv_does) {
    const envvars::Parsed p = envvars::parse(
        "\xef\xbb\xbf# a comment\r\n"
        "PLAIN=value\r\n"
        "export EXPORTED=yes\n"
        "  SPACED = padded  \n"
        "DQ=\"two words\"\n"
        "ESC=\"line\\nnext \\\"q\\\" back\\\\slash\"\n"
        "SQ='raw $HOME \\n'\n"
        "HASH=abc#123\n"
        "TRAIL=value # comment\n"
        "EMPTY=\n"
        "PLAIN=second wins\n"
        "\n"
        "not an assignment\n"
        "1BAD=x\n"
        "OPEN=\"never closed\n");
    CHECK_EQ(valueOf(p.vars, "PLAIN"), QString("second wins"));
    CHECK_EQ(valueOf(p.vars, "EXPORTED"), QString("yes"));
    CHECK_EQ(valueOf(p.vars, "SPACED"), QString("padded"));
    CHECK_EQ(valueOf(p.vars, "DQ"), QString("two words"));
    CHECK_EQ(valueOf(p.vars, "ESC"), QString("line\nnext \"q\" back\\slash"));
    CHECK_EQ(valueOf(p.vars, "SQ"), QString("raw $HOME \\n"));  // single quotes: as written
    CHECK_EQ(valueOf(p.vars, "HASH"), QString("abc#123"));       // a # inside a value stays
    CHECK_EQ(valueOf(p.vars, "TRAIL"), QString("value"));
    CHECK_EQ(valueOf(p.vars, "EMPTY"), QString(""));
    CHECK_EQ(p.vars.size(), 9);  // PLAIN once: a later duplicate replaces it
    // Three bad lines, by number; the rest still applies.
    CHECK_EQ(p.warnings, (QStringList{"line 13: not KEY=VALUE", "line 14: not KEY=VALUE",
                                      "line 15: not KEY=VALUE"}));
}

TEST(envvars_typed_values_win_over_the_file_and_sources_name_each) {
    QTemporaryDir t;
    put(t.filePath(".env"), "A=file\nB=file\n");
    envvars::Resolved r;
    QString err;
    CHECK(envvars::resolve({"B=typed", "C=typed"}, t.filePath(".env"), ".env", &r, &err));
    CHECK_EQ(valueOf(r.vars, "A"), QString("file"));
    CHECK_EQ(valueOf(r.vars, "B"), QString("typed"));
    CHECK_EQ(valueOf(r.vars, "C"), QString("typed"));
    CHECK_EQ(r.sources, (QStringList{"A (from .env)", "B", "C"}));
    CHECK(r.warnings.isEmpty());

    // A missing file is an error naming it, not an empty environment.
    CHECK(!envvars::resolve({}, t.filePath("nope.env"), "nope.env", &r, &err));
    CHECK(err.contains("nope.env"));
    CHECK(err.contains("no such file"));

    // No file and nothing typed: nothing, and fine.
    CHECK(envvars::resolve({}, QString(), QString(), &r, &err));
    CHECK(r.vars.isEmpty());
}

// --- project.json ---------------------------------------------------------------

TEST(envvars_round_trip_through_project_json) {
    QTemporaryDir t;
    const QString root = QDir(t.path()).canonicalPath();
    put(root + "/main.py", "pass\n");
    {
        Project p;
        CHECK(p.open(root));
        Project::RunConfig c;
        c.name = "main";
        c.script = root + "/main.py";
        c.env = {"NETLAPSE_HOST=0.0.0.0", "EMPTY=", "WITH_EQ=a=b"};
        c.envFile = root + "/config/.env";
        p.runConfigs.append(c);
        CHECK(p.save());
    }
    QFile f(root + "/.pybenchide/project.json");
    CHECK(f.open(QIODevice::ReadOnly));
    const QByteArray json = f.readAll();
    CHECK(json.contains("\"envFile\": \"config/.env\""));  // relative to the root
    CHECK(json.contains("\"NETLAPSE_HOST\": \"0.0.0.0\""));
    Project q;
    CHECK(q.open(root));
    CHECK_EQ(q.runConfigs.size(), 1);
    const Project::RunConfig &c = q.runConfigs.first();
    CHECK_EQ(c.envFile, root + "/config/.env");
    QStringList env = c.env;
    env.sort();
    CHECK_EQ(env, (QStringList{"EMPTY=", "NETLAPSE_HOST=0.0.0.0", "WITH_EQ=a=b"}));
}

// --- the dialog -------------------------------------------------------------------

TEST(envvars_dialog_edits_and_validates_the_environment) {
    QTemporaryDir t;
    const QString root = QDir(t.path()).canonicalPath();
    put(root + "/main.py", "pass\n");
    Project p;
    CHECK(p.open(root));
    Project::RunConfig c;
    c.name = "main";
    c.script = root + "/main.py";
    c.env = {"A=1"};
    c.envFile = root + "/.env";
    p.runConfigs.append(c);

    RunConfigDialog d(p, QString());
    d.select("main");
    CHECK_EQ(d.envField()->toPlainText(), QString("A=1"));
    CHECK_EQ(d.envFileField()->text(), QString(".env"));  // shown relative

    d.envField()->setPlainText("A=1\n\n  B=two words  \n");
    d.envFileField()->setText("secrets/prod.env");
    Q_EMIT d.envFileField()->textEdited(d.envFileField()->text());
    CHECK(d.validate());
    CHECK_EQ(d.configs().first().env, (QStringList{"A=1", "B=two words"}));
    CHECK_EQ(d.configs().first().envFile, root + "/secrets/prod.env");

    // A line that is not KEY=VALUE is refused with its line number.
    d.envField()->setPlainText("A=1\nnot a variable\n");
    CHECK(!d.validate());
    CHECK(d.errorLabel()->text().contains("line 2"));
}

// --- runs -------------------------------------------------------------------------

TEST(envvars_reach_a_run_with_only_names_in_the_output) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    win.action("run")->trigger();
    CHECK(waitFor([&] { return win.out().contains("exited with code"); }, 30000));
    checkValues(win.out());
    // The env line names each variable and its source, and shows no value.
    const QString line = win.envLine();
    CHECK(line.contains("FROM_FILE (from .env)"));
    CHECK(line.contains("BOTH"));
    CHECK(!line.contains("BOTH (from"));  // typed, so not the file's
    CHECK(line.contains("TYPED"));
    for (const char *v : {"file-value", "typed-wins", "typed-value", "a b"})
        CHECK(!line.contains(v));
}

TEST(envvars_reach_a_debug_run) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    win.action("start")->trigger();
    // To the end of the run, not to the line's first word: under debugpy a
    // print() with several arguments arrives as several output events.
    CHECK(waitFor([&] { return win.out().contains("exited with code"); }, 40000));
    checkValues(win.out());
    CHECK(win.envLine().contains("FROM_FILE (from .env)"));
}

// With Log Debugger Traffic on: the values reach the script and are not in
// the Debugger tab. They used to travel in the launch request's "env", so
// the tab had them in full (a vault password from an env file, in practice),
// and every child's startDebugging configuration repeated them. And debugpy
// writes no log files of its own: its launcher's log holds the script's
// whole environment, so that is a separate switch, off by default.
TEST(envvars_debug_values_stay_out_of_the_traffic_log) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    const QString logDir =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/debugpy-logs";
    QDir(logDir).removeRecursively();
    // Checks the values itself and prints only the verdict: a script's
    // stdout is DAP traffic too (output events), so printing them would put
    // them in the log by another way.
    const QString check = win.root + "/envcheck.py";
    put(check,
        "import os\n"
        "want = {'FROM_FILE': 'file-value', 'BOTH': 'typed-wins', 'TYPED': 'typed-value',\n"
        "        'QUOTED': 'a b # not a comment', 'PYTHONIOENCODING': 'utf-8'}\n"
        "bad = [k for k, v in want.items() if os.environ.get(k) != v]\n"
        "print('ENVCHECK', 'ok' if not bad else 'wrong: ' + ' '.join(bad), flush=True)\n");
    win.w->project()->runConfigs.last().script = check;
    CHECK(!win.action("debugpyLogs")->isChecked());  // off by default
    win.action("logTraffic")->setChecked(true);
    win.action("start")->trigger();
    // The whole verdict, not just its first word: debugpy can deliver one
    // printed line as two output events under load.
    CHECK(waitFor([&] {
        return win.out().contains("ENVCHECK ok") || win.out().contains("ENVCHECK wrong");
    }, 40000));
    CHECK(win.out().contains("ENVCHECK ok"));
    CHECK(waitFor([&] { return !win.w->isRunning(); }, 20000));
    const QString traffic = win.w->debugLogView()->toPlainText();
    CHECK(traffic.contains("\"command\":\"launch\""));  // the log did record the launch
    for (const char *v : {"file-value", "typed-wins", "typed-value", "not a comment"})
        CHECK(!traffic.contains(QLatin1String(v)));
    CHECK(QDir(logDir).entryList(QDir::Files).isEmpty());  // no debugpy files
    win.action("logTraffic")->setChecked(false);  // not left on for later cases
}

TEST(envvars_write_debugpy_log_files_is_its_own_switch) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    const QString logDir =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/debugpy-logs";
    QDir(logDir).removeRecursively();
    win.action("debugpyLogs")->setChecked(true);
    win.action("start")->trigger();
    CHECK(waitFor([&] { return win.out().contains("exited with code"); }, 40000));
    checkValues(win.out());
    CHECK(win.out().contains("[pybenchide] debugpy logs:"));
    const QStringList files = QDir(logDir).entryList({"debugpy.adapter-*.log"}, QDir::Files);
    CHECK(!files.isEmpty());
    CHECK(!win.w->debugLogView()->isVisibleTo(win.w));  // traffic logging stays off
    win.action("debugpyLogs")->setChecked(false);
}

#ifndef Q_OS_WIN
// Debug with Run in Terminal: the app starts debugpy's launcher itself, so
// it is the app that adds the variables there.
TEST(envvars_reach_a_debug_run_in_a_terminal_tab) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    qputenv("SHELL", "/bin/sh");
    win.action("runInTerminal")->setChecked(true);
    win.action("start")->trigger();
    RunInstance *r = win.w->runFor("envprobe");
    CHECK(r != nullptr);
    if (r) {
        CHECK(waitFor([&] { return r->terminal && r->terminal->text().contains("ENV PYTHONIOENCODING"); },
                      40000));
        if (r->terminal) checkValues(r->terminal->text());
    }
    win.action("runInTerminal")->setChecked(false);
}

TEST(envvars_reach_a_run_in_a_terminal_tab) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    qputenv("SHELL", "/bin/sh");
    win.action("runInTerminal")->setChecked(true);
    win.action("run")->trigger();
    RunInstance *r = win.w->runFor("envprobe");
    CHECK(r != nullptr);
    if (r) {
        CHECK(waitFor([&] { return r->terminal && r->terminal->text().contains("ENV PYTHONIOENCODING"); },
                      20000));
        if (r->terminal) checkValues(r->terminal->text());
    }
    win.action("runInTerminal")->setChecked(false);  // not left on for later cases
}
#endif

TEST(envvars_a_missing_env_file_stops_the_start) {
    Window win;
    CHECK(win.ok);
    if (!win.ok) return;
    win.w->project()->runConfigs.last().envFile = win.root + "/missing.env";
    win.action("run")->trigger();
    pump(300);
    CHECK(!win.w->isRunning());
    CHECK(win.w->runFor("envprobe") == nullptr);  // nothing started
    QString console;
    for (QPlainTextEdit *e : win.w->findChildren<QPlainTextEdit *>())
        console += e->toPlainText();
    CHECK(console.contains("envprobe: env file missing.env: no such file"));
}
