// tests/test_pluginclient.cpp
//
// plugin.json's checks, and PluginClient against real plugin processes: the
// example from docs/PLUGINS.md, and small ones that behave badly. The Python
// module's own tests (tests/python) run from here too, so CI needs no step of
// its own for them.
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

#include "debugsession.h"
#include "pluginclient.h"
#include "pluginmanifest.h"
#include "testutil.h"

namespace {

using State = JsonRpcProcess::State;

void writeFile(const QString &path, const QByteArray &text) {
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

QJsonObject goodManifest() {
    return QJsonObject{{"id", "demo"},    {"name", "Demo"},  {"version", "0.1.0"},
                       {"protocol", 1},   {"main", "main.py"}};
}

// A plugin folder in a temporary directory, with its data beside it.
struct Folder {
    QTemporaryDir tmp;
    QString app = tmp.filePath("app"), data = tmp.filePath("data");

    explicit Folder(const QByteArray &main = "pass\n") {
        QDir().mkpath(app);
        writeFile(app + "/main.py", main);
        manifest(goodManifest());
    }
    void manifest(const QJsonObject &o) {
        writeFile(app + "/plugin.json", QJsonDocument(o).toJson());
    }
    // The error for the good manifest with one thing changed.
    QString errorWith(const char *key, const QJsonValue &value) {
        QJsonObject o = goodManifest();
        o.insert(QLatin1String(key), value);
        manifest(o);
        QString error;
        const bool valid = PluginManifest::load(app, &error).isValid();
        if (valid != error.isEmpty()) return QStringLiteral("valid and error disagree");
        return error;
    }
};

struct Client : PluginClient {
    QVector<QPair<QString, QJsonObject>> notes;
    QString log, traffics;

    Client() {
        connect(this, &JsonRpcProcess::notificationReceived, this,
                [this](const QString &m, const QJsonObject &p) { notes.append({m, p}); });
        connect(this, &JsonRpcProcess::logMessage, this, [this](const QString &t) { log += t; });
    }
    void logTraffic() {
        connect(this, &JsonRpcProcess::traffic, this,
                [this](bool, const QByteArray &json) { traffics += QString::fromUtf8(json) + "\n"; });
    }
    void run(const QString &app, const QString &data) {
        QString error;
        const PluginManifest m = PluginManifest::load(app, &error);
        if (!m.isValid()) std::fprintf(stderr, "manifest: %s\n", qUtf8Printable(error));
        start(m, DebugSession::interpreterPath(testPython()), data, QString(), true);
    }
    bool has(const QString &method) const {
        for (const auto &n : notes)
            if (n.first == method) return true;
        return false;
    }
    QJsonObject last(const QString &method) const {
        for (int i = notes.size() - 1; i >= 0; --i)
            if (notes[i].first == method) return notes[i].second;
        return {};
    }
    bool shown() {
        const bool ok = waitFor([this] { return has("ui/set") || state() == State::Failed; }, 30000) &&
                        state() == State::Ready;
        dumpOnFail(!ok, "plugin", lastError() + "\n" + log);
        return ok;
    }
    bool ended() { return waitFor([this] { return state() == State::Failed; }, 30000); }
};

const char *kHead =
    "from pybenchide_plugin import *\n"
    "plugin = Plugin()\n"
    "@plugin.on_start\n"
    "def start(ctx):\n"
    "    ctx.show(column(button('go', 'Go'), label('', id='said'),\n"
    "                    form('login', field('user'), field('pw', kind='password', value='stored-pw'))))\n";

}  // namespace

TEST(plugin_manifest_reads_the_example) {
    QString error;
    const PluginManifest m = PluginManifest::load(fixture("plugins/scratchdb"), &error);
    CHECK(error.isEmpty());
    CHECK(m.isValid());
    CHECK(m.id == "scratchdb" && m.name == "Scratch DB" && m.version == "0.1.0");
    CHECK(QFile::exists(m.mainPath()));
    CHECK(m.requires_.isEmpty());
    CHECK(m.allowsPython("3.10.0") && m.allowsPython("3.13.1"));
    CHECK(!m.allowsPython("3.9.18"));
}

TEST(plugin_manifest_refuses_what_it_cannot_trust) {
    Folder f;
    CHECK(f.errorWith("version", "1.0").isEmpty());
    CHECK(f.errorWith("something-new", 1).isEmpty());
    for (const char *id : {"", "../up", "a/b", "Demo", "con", "com1", ".hidden", "-rf", "a b", "ok\n"})
        CHECK(!f.errorWith("id", id).isEmpty());
    CHECK(f.errorWith("id", "sql_bench-2").isEmpty());

    CHECK(f.errorWith("protocol", 2).contains("newer pybenchide"));
    CHECK(!f.errorWith("protocol", QJsonValue()).isEmpty());
    CHECK(!f.errorWith("protocol", "1").isEmpty());

    CHECK(f.errorWith("pybenchide", ">=0.9").isEmpty());
    CHECK(f.errorWith("pybenchide", " >= 0.9.4 ").isEmpty());
    const QString old = f.errorWith("pybenchide", ">=99.1");
    CHECK(old.contains("needs pybenchide 99.1 or newer") && old.contains(PYBENCHIDE_VERSION));
    for (const QJsonValue &v : {QJsonValue("0.9.4"), QJsonValue("<2"), QJsonValue(">=0.9.4,<2"),
                                QJsonValue(1), QJsonValue(">=x"), QJsonValue()})
        CHECK(f.errorWith("pybenchide", v).contains("has to be like"));

    writeFile(f.tmp.filePath("outside.py"), "pass\n");
    CHECK(f.errorWith("main", "../outside.py").contains("outside"));
    CHECK(!f.errorWith("main", f.app + "/main.py").isEmpty());
    CHECK(!f.errorWith("main", "missing.py").isEmpty());
#ifndef Q_OS_WIN
    QFile::link(f.tmp.filePath("outside.py"), f.app + "/link.py");
    CHECK(f.errorWith("main", "link.py").contains("outside"));
#endif

    CHECK(f.errorWith("opens", QJsonArray{"*.md", "README"}).isEmpty());
    const PluginManifest opens = PluginManifest::load(f.app, nullptr);
    CHECK(opens.canOpen("/x/a.MD") && opens.canOpen("/x/README") && !opens.canOpen("/x.md/a.txt"));
    CHECK(!f.errorWith("opens", "*.md").isEmpty());
    for (const QJsonValue &v : {QJsonValue(""), QJsonValue("docs/*.md"), QJsonValue(3)})
        CHECK(!f.errorWith("opens", QJsonArray{v}).isEmpty());

    CHECK(f.errorWith("requires", QJsonArray{"psycopg[binary]>=3.2"}).isEmpty());
    CHECK(!f.errorWith("requires", QJsonArray{"--index-url https://x.example"}).isEmpty());
    CHECK(!f.errorWith("requires", QJsonArray{"a", 3}).isEmpty());
    CHECK(!f.errorWith("requires", "psycopg").isEmpty());
    CHECK(f.errorWith("python", ">=3.10, <3.14").isEmpty());
    CHECK(!f.errorWith("python", "~=3.10").isEmpty());
    CHECK(!f.errorWith("name", "two\nlines").isEmpty());

    writeFile(f.app + "/plugin.json", "{\"id\": ");
    QString error;
    CHECK(!PluginManifest::load(f.app, &error).isValid());
    CHECK(!error.isEmpty());
}

TEST(plugin_client_runs_the_example_and_stops_a_long_query) {
    Folder f;
    Client c;
    c.run(fixture("plugins/scratchdb"), f.data);
    if (!c.shown()) { CHECK(false); return; }
    CHECK(c.pythonVersion().startsWith("3."));
    CHECK(QFile::exists(f.data + "/scratch.db"));  // dataDir reached it, and was made

    bool done = false;
    QString error;
    const auto finished = [&](const QJsonValue &, const QJsonObject &e) {
        done = true;
        error = e.value("message").toString();
    };
    c.sendEvent("query", "run", {{"text", "select 'denver1' as device, 9192 as mtu"}}, finished);
    CHECK(waitFor([&] { return done; }, 10000));
    CHECK(error.isEmpty());
    CHECK_EQ(static_cast<int>(c.last("ui/update").value("columns").toArray().size()), 2);
    QJsonArray rows;
    c.request("table/rows", {{"id", "result"}, {"version", c.last("ui/update").value("version")},
                             {"offset", 0}, {"limit", 200}},
              [&](const QJsonValue &r, const QJsonObject &) { rows = r.toObject().value("rows").toArray(); });
    CHECK(waitFor([&] { return !rows.isEmpty(); }, 10000));
    CHECK_EQ(rows.at(0).toArray().at(1).toInt(), 9192);

    done = false;
    int code = 0;
    const int id = c.sendEvent(
        "query", "run",
        {{"text", "with recursive n(i) as (select 1 union all select i+1 from n) select max(i) from n"}},
        [&](const QJsonValue &, const QJsonObject &e) { code = e.value("code").toInt(); });
    pump(300);
    CHECK_EQ(code, 0);
    c.cancel(id);
    CHECK(waitFor([&] { return code != 0; }, 5000));
    CHECK_EQ(code, -32800);

    c.stop();
    CHECK(waitFor([&] { return c.state() == State::Stopped; }, 10000));
    CHECK(c.lastError().isEmpty());
}

TEST(plugin_client_says_why_one_did_not_start) {
    Folder f("import no_such_driver\n");
    Client c;
    c.run(f.app, f.data);
    CHECK(c.ended());
    CHECK(c.lastError().startsWith("Demo ended: ModuleNotFoundError"));
    // One that said what it needs: what to do about it.
    QJsonObject needs = goodManifest();
    needs.insert("requires", QJsonArray{"no-such-driver==1.0"});
    f.manifest(needs);
    c.run(f.app, f.data);
    CHECK(c.ended());
    CHECK(c.lastError().contains("no_such_driver"));
    CHECK(c.lastError().contains("Rebuild Packages"));
    f.manifest(goodManifest());

    writeFile(f.app + "/main.py", "import time\ntime.sleep(60)\n");
    c.setStartTimeoutMs(1500);
    c.run(f.app, f.data);
    CHECK(c.ended());
    CHECK(c.lastError().contains("did not answer within 1.5 seconds"));

    // The next start is not held to the last one's clock or its error.
    c.setStartTimeoutMs(15000);
    writeFile(f.app + "/main.py", QByteArray(kHead) + "plugin.run()\n");
    c.run(f.app, f.data);
    CHECK(c.shown());
    CHECK(c.lastError().isEmpty());
}

TEST(plugin_client_ends_one_that_breaks_the_protocol) {
    Folder f(QByteArray(kHead) +
             "@plugin.on('go', 'click')\n"
             "def go(ctx, event):\n"
             "    w = plugin._wire._writer\n"
             "    w.write(b'hello there\\r\\n\\r\\n'); w.flush()\n"
             "plugin.run()\n");
    Client c;
    c.run(f.app, f.data);
    if (!c.shown()) { CHECK(false); return; }
    QString error;
    c.sendEvent("go", "click", {}, [&](const QJsonValue &, const QJsonObject &e) {
        error = e.value("message").toString();
    });
    CHECK(c.ended());
    CHECK(c.lastError().contains("not the plugin protocol"));
    CHECK(waitFor([&] { return !error.isEmpty(); }, 1000));
}

TEST(plugin_client_passes_on_questions) {
    Folder f(QByteArray(kHead) +
             "@plugin.on('go', 'click')\n"
             "def go(ctx, event):\n"
             "    ctx.update('said', text=str(ctx.confirm('Sure?')))\n"
             "plugin.run()\n");
    Client c;
    c.run(f.app, f.data);
    if (!c.shown()) { CHECK(false); return; }
    // Nobody is listening: refused, not left waiting.
    QString error;
    c.sendEvent("go", "click", {}, [&](const QJsonValue &, const QJsonObject &e) {
        error = e.value("message").toString();
    });
    CHECK(waitFor([&] { return !error.isEmpty(); }, 10000));
    CHECK(error.contains("host/confirm"));

    QJsonValue asked;
    QObject::connect(&c, &PluginClient::hostRequest, &c,
                     [&](const QJsonValue &id, const QString &, const QJsonObject &) { asked = id; });
    bool done = false;
    c.sendEvent("go", "click", {}, [&](const QJsonValue &, const QJsonObject &) { done = true; });
    CHECK(waitFor([&] { return !asked.isNull(); }, 10000));
    pump(100);
    CHECK(!done);
    c.answer(asked, true);
    CHECK(waitFor([&] { return done; }, 10000));
    CHECK(c.last("ui/update").value("text").toString() == "True");
}

TEST(plugin_client_keeps_passwords_out_of_the_log) {
    Folder f(QByteArray(kHead) +
             "@plugin.on('login', 'submit')\n"
             "def login(ctx, event):\n"
             "    ctx.update('said', text='len %d' % len(event.values['pw']))\n"
             "@plugin.on('login', 'change')\n"
             "def change(ctx, event):\n"
             "    pass\n"
             "plugin.run()\n");
    Client c;
    c.logTraffic();
    c.run(f.app, f.data);
    if (!c.shown()) { CHECK(false); return; }
    bool done = false;
    c.sendEvent("login", "change", {{"name", "pw"}, {"value", "typed-pw"}}, {});
    c.sendEvent("login", "submit",
                {{"values", QJsonObject{{"user", "scott"}, {"pw", "typed-pw"}}}},
                [&](const QJsonValue &, const QJsonObject &) { done = true; });
    CHECK(waitFor([&] { return done; }, 10000));
    CHECK(c.last("ui/update").value("text").toString() == "len 8");  // it got the real one
    CHECK(c.traffics.contains("scott"));
    CHECK(c.traffics.contains("***"));
    CHECK(!c.traffics.contains("typed-pw"));
    CHECK(!c.traffics.contains("stored-pw"));
    c.notify("terminal/input", {{"id", "t"}, {"data", "c2VjcmV0"}});
    CHECK(c.traffics.contains("terminal/input"));
    CHECK(!c.traffics.contains("c2VjcmV0"));
}

TEST(plugin_module_is_unpacked_again_when_it_has_gone) {
    QString error;
    const QString dir = PluginClient::moduleDir(&error);
    CHECK(!dir.isEmpty());
    CHECK(PluginClient::moduleDir(&error) == dir);
    // The same files as the source tree's, but for the tests' helper: one
    // added there and not to resources.qrc would be missing from the app.
    const QDir source(QStringLiteral(PYBENCHIDE_FIXTURES "/../../resources/python/pybenchide_plugin"));
    QStringList want = source.entryList({"*.py"}, QDir::Files);
    want.removeAll("testing.py");
    CHECK(QDir(dir + "/pybenchide_plugin").entryList({"*.py"}, QDir::Files) == want);
    QDir(dir).removeRecursively();
    const QString again = PluginClient::moduleDir(&error);
    CHECK(QFile::exists(again + "/pybenchide_plugin/__main__.py"));
}

TEST(plugin_module_python_tests) {
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONDONTWRITEBYTECODE", "1");
    p.setProcessEnvironment(env);
    p.start(DebugSession::interpreterPath(testPython()),
            {"-m", "unittest", "discover", "-s", QStringLiteral(PYBENCHIDE_PYTHON_TESTS)});
    const bool ok = p.waitForFinished(180000) && p.exitStatus() == QProcess::NormalExit &&
                    p.exitCode() == 0;
    CHECK(!dumpOnFail(!ok, "python tests", QString::fromUtf8(p.readAll())));
}
