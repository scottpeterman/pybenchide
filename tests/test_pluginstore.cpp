// tests/test_pluginstore.cpp
//
// Adding plugins from folders and zips, their venvs, updating, linking and
// removing: the store by itself, and end to end in the window with real venvs
// and real pip, offline, from made-up wheels.
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "mainwindow.h"
#include "pluginmanager.h"
#include "pluginsetupdialog.h"
#include "pluginstore.h"
#include "plugintab.h"
#include "projectsetup.h"
#include "terminaltab.h"
#include "testutil.h"
#include "venvutil.h"

using Env = PluginStore::Env;
using State = JsonRpcProcess::State;

namespace {

QString absolutePython() {
    const QString p = testPython();
    return QFileInfo(p).isAbsolute() ? p : QStandardPaths::findExecutable(p);
}

void put(const QString &path, const QByteArray &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

QByteArray get(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QByteArray manifest(const char *version, const char *requires_ = "",
                    const char *python = ">=3.8") {
    return QByteArray("{\"id\": \"demo\", \"name\": \"Demo\", \"protocol\": 1, \"main\": \"main.py\", "
                      "\"version\": \"") + version + "\", \"python\": \"" + python +
           "\", \"requires\": [" + requires_ + "]}";
}

// Runs under whichever demo_pkg it has, and says which.
const char *kMain =
    "from pybenchide_plugin import Plugin, label\n"
    "try:\n    from demo_pkg import VERSION\nexcept ImportError:\n    VERSION = 'none'\n"
    "plugin = Plugin()\n"
    "@plugin.on_start\n"
    "def start(ctx):\n"
    "    with open(ctx.data_dir / 'seen', 'a') as f: f.write(VERSION + ' ')\n"
    "    ctx.show(label('demo_pkg ' + VERSION, id='which'))\n"
    "plugin.run()\n";

bool python(const QString &script, const QStringList &args) {
    QProcess p;
    p.start(absolutePython(), QStringList{"-c", script} + args);
    const bool ok = p.waitForFinished(60000) && p.exitCode() == 0;
    if (!ok) std::fprintf(stderr, "%s\n", p.readAllStandardError().constData());
    return ok;
}

// demo_pkg 1.0 and 2.0, and pip told to look nowhere else.
struct Wheels {
    QTemporaryDir dir;
    bool ok = false;
    Wheels() {
        ok = python("import sys, zipfile\n"
                    "for v in ('1.0', '2.0'):\n"
                    "    i = 'demo_pkg-%s.dist-info/' % v\n"
                    "    with zipfile.ZipFile(sys.argv[1] + '/demo_pkg-%s-py3-none-any.whl' % v, 'w') as z:\n"
                    "        z.writestr('demo_pkg.py', 'VERSION = %r' % v)\n"
                    "        z.writestr(i + 'METADATA', 'Metadata-Version: 2.1\\nName: demo_pkg\\nVersion: %s\\n' % v)\n"
                    "        z.writestr(i + 'WHEEL', 'Wheel-Version: 1.0\\nGenerator: t\\nRoot-Is-Purelib: true\\nTag: py3-none-any\\n')\n"
                    "        z.writestr(i + 'RECORD', 'demo_pkg.py,,\\n')\n",
                    {dir.path()});
        qputenv("PIP_NO_INDEX", "1");
        qputenv("PIP_FIND_LINKS", dir.path().toUtf8());
    }
    ~Wheels() {
        qunsetenv("PIP_NO_INDEX");
        qunsetenv("PIP_FIND_LINKS");
    }
};

// A zip with these names, each holding its own name; plugin.json is one.
bool zip(const QString &path, const QStringList &names) {
    return python("import sys, zipfile\n"
                  "m = sys.argv[2]\n"
                  "with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED) as z:\n"
                  "    for n in sys.argv[3:]:\n"
                  "        i = zipfile.ZipInfo('x')\n"
                  "        i.filename = i.orig_filename = n.lstrip('@!')\n"
                  "        if n[0] == '@': i.external_attr = 0o120777 << 16\n"
                  "        z.writestr(i, m if n.endswith('plugin.json') else b'\\0' * 2**20 * 201 if n[0] == '!' else n)\n",
                  QStringList{path, QString::fromUtf8(manifest("1.0"))} + names);
}

bool gone(PluginClient *c) {
    return c->state() != State::Starting && c->state() != State::Ready;
}

struct Window {
    SettingsFile sf;  // plugins/ is beside it
    Wheels wheels;
    QTemporaryDir src;
    MainWindow w;

    Window() {
        w.resize(1000, 700);
        w.show();
        w.pythonField()->setText(absolutePython());
        for (const QString &d : w.linkedPlugins()) w.unlinkPlugin(d);
        w.setPluginCloseConfirmation([](const QStringList &) { return true; });
        write("1.0", "\"demo_pkg==1.0\"");
    }
    ~Window() {
        for (const QString &d : w.linkedPlugins()) w.unlinkPlugin(d);
    }
    void write(const char *version, const char *requires_, const char *py = ">=3.8") {
        put(src.filePath("plugin.json"), manifest(version, requires_, py));
        put(src.filePath("main.py"), kMain);
    }
    // Presses the button, once it can be, and waits for the dialog to be done.
    bool finish(PluginSetupDialog *dialog) {
        QPointer<PluginSetupDialog> d = dialog;
        if (!d || !waitFor([&] { return d->goButton()->isEnabled(); }, 30000)) return false;
        d->goButton()->click();
        return waitFor([&] { return !d || !d->isVisible() || !d->isInstalling(); }, 120000);
    }
    PluginTab *tab() { return w.pluginTabs().value(w.pluginTabs().size() - 1); }
    bool shows(const char *version) {
        const bool ok = waitFor([&] {
            auto *l = tab() ? qobject_cast<QLabel *>(tab()->part("which")) : nullptr;
            return l && tab()->client()->state() == State::Ready &&
                   l->text() == QStringLiteral("demo_pkg ") + version;
        }, 30000);
        dumpOnFail(!ok, "plugin", tab() ? tab()->client()->lastError() + tab()->logView()->toPlainText()
                                        : QStringLiteral("no tab"));
        return ok;
    }
    void closeTabs() {
        for (PluginTab *t : w.pluginTabs()) {
            auto *c = t->client();
            c->stop();
            CHECK(waitFor([&] { return gone(c); }, 10000));
            delete t;
        }
    }
};

}  // namespace

TEST(pluginstore_adds_a_copy_and_updates_it) {
    QTemporaryDir src, home;
    PluginStore store(home.filePath("plugins"));
    put(src.filePath("plugin.json"), manifest("1.0"));
    put(src.filePath("main.py"), "one");
    put(src.filePath("lib/deep/part.py"), "part");
    put(src.filePath(".venv/bin/thing"), "no");
    put(src.filePath("lib/__pycache__/part.pyc"), "no");
    QString error;
    {
        const auto s = store.stage(src.path(), absolutePython(), &error);
        CHECK(s.isValid());
        CHECK(store.installed().isEmpty());  // nothing until it is agreed to
        CHECK(store.commit(s, &error));
    }
    const QString app = store.appDir("demo");
    CHECK_EQ(store.installed().size(), 1);
    CHECK(get(app + "/lib/deep/part.py") == "part");
    CHECK(!QFileInfo::exists(app + "/.venv") && !QFileInfo::exists(app + "/lib/__pycache__"));
    CHECK(store.env(store.installed().value(0)).state == Env::NotNeeded);

    // An update replaces the files, and leaves the data.
    put(store.dataDir("demo") + "/settings.json", "mine");
    QDir(src.filePath("lib")).removeRecursively();
    put(src.filePath("plugin.json"), manifest("1.1"));
    CHECK(store.commit(store.stage(src.path(), absolutePython(), &error), &error));
    CHECK_EQ(store.installed().value(0).version.toStdString(), std::string("1.1"));
    CHECK(!QFileInfo::exists(app + "/lib") && !QFileInfo::exists(app + ".old"));
    CHECK(get(store.dataDir("demo") + "/settings.json") == "mine");
    // Nothing is left of what was only looked at.
    CHECK_EQ(QDir(store.root()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).size(), 1);

    CHECK(store.remove("demo", false, &error));
    CHECK(store.installed().isEmpty());
    CHECK(get(store.dataDir("demo") + "/settings.json") == "mine");
    CHECK(store.remove("demo", true, &error));
    CHECK(!QFileInfo::exists(store.root() + "/demo"));
    CHECK(!store.remove("..", true, &error));
    CHECK(!store.remove("", true, &error));
    CHECK(QFileInfo::exists(store.root()));

#ifndef Q_OS_WIN
    QFile::link("/etc/hostname", src.filePath("host"));
    CHECK(!store.stage(src.path(), absolutePython(), &error).isValid());
    CHECK(error.contains("link"));
#endif
    CHECK(!store.stage(home.path(), absolutePython(), &error).isValid());
    CHECK(error.contains("plugin.json"));
}

TEST(pluginstore_zips) {
    QTemporaryDir home;
    PluginStore store(home.filePath("plugins"));
    const QString z = home.filePath("p.zip");
    QString error;
    const auto stage = [&](const QStringList &names) {
        CHECK(zip(z, names));
        return store.stage(z, absolutePython(), &error);
    };
    auto s = stage({"plugin.json", "main.py", "lib/a.py", "__MACOSX/._main.py"});
    CHECK(s.isValid());
    CHECK(get(s.plugin.dir + "/lib/a.py") == "lib/a.py");
    CHECK(!QFileInfo::exists(s.plugin.dir + "/__MACOSX"));
    // As GitHub makes them.
    s = stage({"demo-main/plugin.json", "demo-main/main.py", "demo-main/venv/x"});
    CHECK(s.isValid());
    CHECK(QFileInfo::exists(s.plugin.dir + "/main.py") && !QFileInfo::exists(s.plugin.dir + "/venv"));
    CHECK(store.commit(s, &error));
    CHECK_EQ(store.installed().size(), 1);

    for (const char *bad : {"../out.py", "/tmp/out.py", "lib/../../out.py", "C:/out.py",
                            "lib\\..\\out.py", "a//b.py", "@lib/link"}) {
        const auto r = stage({"plugin.json", "main.py", bad});
        dumpOnFail(r.isValid(), "accepted", QString::fromLatin1(bad));
        CHECK(!r.isValid());
        CHECK(error.contains("Nothing was added"));
    }
    CHECK(!QFileInfo::exists(home.filePath("out.py")) && !QFileInfo::exists("/tmp/out.py"));
    CHECK(!stage({"plugin.json", "main.py", "!big"}).isValid());
    CHECK(error.contains("more than a plugin should"));
    CHECK(!stage({"a/plugin.json", "a/main.py", "b/main.py"}).isValid());
    CHECK(error.contains("no plugin.json"));
    CHECK(!stage({"plugin.json"}).isValid());  // no main.py
    CHECK(error.contains("main"));
    put(z, "not a zip");
    CHECK(!store.stage(z, absolutePython(), &error).isValid());
    CHECK(error.contains("could not be unpacked"));
    CHECK_EQ(QDir(store.root()).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).size(),
             int(s.isValid() ? 2 : 1));  // the one still held, and demo
}

TEST(pluginstore_window_adds_updates_and_removes) {
    Window t;
    CHECK(t.wheels.ok);
    const PluginStore store = t.w.pluginStore();
    QString error;
    // From a zip: asked about, its venv made, opened.
    const QString z = t.sf.dir.filePath("demo.zip");
    CHECK(python("import shutil, sys\nshutil.make_archive(sys.argv[1][:-4], 'zip', sys.argv[2])",
                 {z, t.src.path()}));
    PluginSetupDialog *d = t.w.addPlugin(z, &error);
    CHECK(d != nullptr);
    if (!d) return;
    CHECK(t.w.addPlugin(z, &error) == nullptr);  // one at a time
    CHECK(d->heading()->text().contains("Add Demo 1.0"));
    CHECK(d->details()->text().contains("demo_pkg==1.0"));
    CHECK(d->details()->text().contains("anything you can"));
    CHECK(store.installed().isEmpty());
    CHECK(t.finish(d));
    CHECK(t.shows("1.0"));
    CHECK(store.env(store.installed().value(0)).state == Env::Ready);
    CHECK(t.tab()->client()->python().startsWith(store.venvDir("demo")));

    // The same packages: no install, but not under a running tab.
    t.write("1.1", "\"demo_pkg==1.0\"");
    d = t.w.addPlugin(t.src.path(), &error);
    CHECK(d && d->pythonField() == nullptr);
    CHECK(d && d->heading()->text().contains("Update Demo from 1.0 to 1.1"));
    if (!d) return;
    d->goButton()->click();
    CHECK(d->statusLabel()->text().contains("Close the Demo tab"));
    t.closeTabs();
    CHECK(t.finish(d));
    CHECK(t.shows("1.0"));
    CHECK_EQ(store.installed().value(0).version.toStdString(), std::string("1.1"));
    t.closeTabs();

    // Packages that don't install leave the old plugin and its venv working.
    t.write("2.0", "\"no_such_pkg\"");
    d = t.w.addPlugin(t.src.path(), &error);
    CHECK(t.finish(d));
    CHECK(d->isVisible() && d->statusLabel()->text().contains("Nothing was changed"));
    CHECK(d->output() && d->output()->text().contains("no_such_pkg"));
    CHECK_EQ(store.installed().value(0).version.toStdString(), std::string("1.1"));
    CHECK(store.env(store.installed().value(0)).state == Env::Ready);
    d->reject();
    CHECK(waitFor([&] { return t.w.pluginSetupDialog() == nullptr; }, 5000));

    // Stopping one does too.
    t.write("2.0", "\"demo_pkg==2.0\"");
    d = t.w.addPlugin(t.src.path(), &error);
    CHECK(d && waitFor([&] { return d->goButton()->isEnabled(); }, 30000));
    d->goButton()->click();
    CHECK(d->isInstalling());
    pump(300);
    d->reject();
    CHECK(!d->isInstalling() && d->isVisible());
    CHECK(store.env(store.installed().value(0)).state == Env::Ready);
    // And then it goes through.
    CHECK(t.finish(d));
    CHECK(t.shows("2.0"));
    CHECK(get(store.dataDir("demo") + "/seen") == "1.0 1.0 2.0 ");
    CHECK(!QFileInfo::exists(store.venvDir("demo") + ".old"));

    // The manager.
    PluginManager *m = t.w.showPluginManager();
    CHECK_EQ(m->list()->topLevelItemCount(), 1);
    CHECK_EQ(m->list()->topLevelItem(0)->text(1).toStdString(), std::string("2.0"));
    CHECK(m->button("pluginRebuild")->isEnabled());
    CHECK(!t.w.removePlugin("demo", false, &error));
    CHECK(error.contains("Close"));
    t.closeTabs();
    CHECK(t.w.removePlugin("demo", false, &error));
    CHECK(t.w.openPlugin("demo") == nullptr);
    m = t.w.showPluginManager();
    CHECK_EQ(m->list()->topLevelItemCount(), 0);
    CHECK(!m->button("pluginOpen")->isEnabled());
    CHECK(QFileInfo::exists(store.dataDir("demo") + "/seen"));
}

TEST(pluginstore_window_linked_plugin_packages) {
    Window t;
    CHECK(t.wheels.ok);
    const PluginStore store = t.w.pluginStore();
    QString error;
    CHECK(t.w.linkPlugin(t.src.path(), &error));
    // Opening it asks first, and nothing is put in its folder.
    CHECK(t.w.openPlugin("demo") == nullptr);
    CHECK(t.finish(t.w.pluginSetupDialog()));
    CHECK(t.shows("1.0"));
    CHECK_EQ(QDir(t.src.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 2);

    // plugin.json asks for something else by the next start.
    t.write("1.1", "\"demo_pkg==2.0\"");
    PluginTab *tab = t.tab();
    tab->start();
    CHECK(waitFor([&] { return t.w.pluginSetupDialog() != nullptr; }, 5000));
    CHECK(waitFor([&] { return gone(tab->client()); }, 10000));
    CHECK(t.finish(t.w.pluginSetupDialog()));
    CHECK(t.shows("2.0"));
    CHECK_EQ(int(t.w.pluginTabs().size()), 1);  // the same tab
    t.closeTabs();

    // The Python it was made from has gone.
    const PluginManifest m = PluginManifest::load(t.src.path(), nullptr);
    CHECK(store.env(m).state == Env::Ready);
    const QString cfg = store.venvDir("demo") + "/pyvenv.cfg";
    put(cfg, "home = /no/such/python/bin\n");
    CHECK(store.env(m).state == Env::Broken);

    // A Python it does not allow can't be used.
    t.write("1.2", "\"demo_pkg==2.0\"", ">=3.99");
    CHECK(t.w.openPlugin("demo") == nullptr);
    PluginSetupDialog *d = t.w.pluginSetupDialog();
    CHECK(d && waitFor([&] { return d->statusLabel()->text().contains("needs Python"); }, 30000));
    CHECK(d && !d->goButton()->isEnabled());
    if (d) d->reject();
    CHECK(waitFor([&] { return t.w.pluginSetupDialog() == nullptr; }, 5000));

    // Adding it takes the place of the link.
    t.write("1.3", "");
    d = t.w.addPlugin(t.src.path(), &error);
    CHECK(d && d->details()->text().contains("unlinked"));
    CHECK(t.finish(d));
    CHECK(t.w.linkedPlugins().isEmpty());
    CHECK(t.shows("none"));
    CHECK(t.tab()->plugin().dir == QFileInfo(store.appDir("demo")).absoluteFilePath());
    // And linking it again takes the place of the added one.
    CHECK(t.w.linkPlugin(t.src.path(), &error));
    PluginManager *pm = t.w.showPluginManager();
    CHECK_EQ(pm->list()->topLevelItemCount(), 2);
    CHECK(pm->list()->topLevelItem(1)->text(3).contains("linked one is used"));
    t.closeTabs();
}

// For looking at: PYBENCHIDE_SHOT=/tmp/shot.
TEST(pluginstore_screenshots) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    Window t;
    QString error;
    const QString dir = QStringLiteral(PYBENCHIDE_PLUGINS);
    qunsetenv("PIP_NO_INDEX");
    PluginSetupDialog *d = t.w.addPlugin(dir + "/ssh", &error);
    CHECK(d && waitFor([&] { return d->goButton()->isEnabled(); }, 30000));
    pump(200);
    d->grab().save(shot + "-plugin-add.png");
    d->goButton()->click();
    pump(4000);
    if (t.w.pluginSetupDialog()) d->grab().save(shot + "-plugin-installing.png");
    CHECK(waitFor([&] { return !t.w.pluginTabs().isEmpty(); }, 120000));
    CHECK(t.w.linkPlugin(dir + "/sqlbench", &error));
    PluginManager *m = t.w.showPluginManager();
    pump(500);
    m->grab().save(shot + "-plugin-manager.png");
    t.closeTabs();
}
