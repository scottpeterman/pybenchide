// tests/test_toolssetup.cpp
//
// Set Up Python Tools: which Pythons it offers and prefers, the steps, and
// the dialog and window end to end. The installs are real venvs and real
// pip, offline: pip is pointed at a folder of made-up wheels with the real
// names.
#include <QAction>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTreeWidget>

#include "interpreterpicker.h"
#include "mainwindow.h"
#include "plugintab.h"
#include "projectsetup.h"
#include "settingsdialog.h"
#include "terminaltab.h"
#include "testutil.h"
#include "toolssetup.h"
#include "toolssetupdialog.h"
#include "venvutil.h"

using namespace toolssetup;

namespace {

QString absolutePython() {
    const QString p = testPython();
    return QFileInfo(p).isAbsolute() ? p : QStandardPaths::findExecutable(p);
}

// Minimal wheels, and pip told to look nowhere else.
struct OfflineWheels {
    QTemporaryDir dir;
    bool ok = false;
    explicit OfflineWheels(bool loadable = true) {
        const QString script = QStringLiteral(
            "import sys, zipfile\n"
            "d, body = sys.argv[1], sys.argv[2]\n"
            "def wheel(dist, files, v='1.0'):\n"
            "    i = dist + '-' + v + '.dist-info/'\n"
            "    with zipfile.ZipFile(d + '/' + dist + '-' + v + '-py3-none-any.whl', 'w') as z:\n"
            "        for n, t in files.items(): z.writestr(n, t)\n"
            "        z.writestr(i + 'METADATA', 'Metadata-Version: 2.1\\nName: %s\\nVersion: %s\\n' % (dist, v))\n"
            "        z.writestr(i + 'WHEEL', 'Wheel-Version: 1.0\\nGenerator: t\\nRoot-Is-Purelib: true\\nTag: py3-none-any\\n')\n"
            "        z.writestr(i + 'RECORD', ''.join(n + ',,\\n' for n in files))\n"
            "wheel('debugpy', {'debugpy/__init__.py': body})\n"
            "wheel('jedi_language_server', {'jedi_language_server/__init__.py': '',\n"
            "                               'jedi_language_server/cli.py': ''})\n"
            "wheel('ruff', {'ruff/__init__.py': ''})\n"
            // What plugins/ssh/plugin.json asks for.
            "wheel('paramiko', {'paramiko/__init__.py': ''}, '4.0.0')\n"
            "wheel('paramiko', {'paramiko/__init__.py': ''}, '5.0.0')\n"
            "wheel('cryptography', {'cryptography/__init__.py': ''}, '51.0.1')\n"
            "wheel('PyYAML', {'yaml/__init__.py': ''}, '6.0.3')\n");
        QProcess p;
        p.start(absolutePython(),
                {"-c", script, dir.path(), loadable ? "" : "raise ImportError('cannot load here')"});
        ok = p.waitForFinished(30000) && p.exitCode() == 0;
        qputenv("PIP_NO_INDEX", "1");
        qputenv("PIP_FIND_LINKS", dir.path().toUtf8());
    }
    ~OfflineWheels() {
        qunsetenv("PIP_NO_INDEX");
        qunsetenv("PIP_FIND_LINKS");
    }
};

// Nothing to find: the cases add the one Python they use.
InterpreterFinder::Roots emptyRoots(const QTemporaryDir &d) {
    InterpreterFinder::Roots r;
    r.home = d.path();
    return r;
}

bool pick(ToolsSetupDialog *d) {
    if (!waitFor([&] { return !d->isScanning(); }, 60000)) return false;
    d->addPython(absolutePython());
    return waitFor([&] { return d->installButton()->isEnabled(); }, 30000);
}

}  // namespace

TEST(tools_setup_sorts_pythons_into_tiers) {
    CHECK(tierFor("3.9.6") == Tier::TooOld);
    CHECK(tierFor("2.7.18") == Tier::TooOld);
    CHECK(tierFor("3.10.1") == Tier::Untested);
    CHECK(tierFor("3.11.0") == Tier::Tested);
    CHECK(tierFor("3.13.9") == Tier::Tested);
    CHECK(tierFor("3.14.0") == Tier::Untested);
    CHECK(tierFor("") == Tier::Unknown);
    CHECK(tierFor("...") == Tier::Unknown);
    CHECK(tierNote(Tier::TooOld, "3.9.6").contains("3.10"));
    CHECK(tierNote(Tier::Untested, "3.14.0").contains("newer"));
    CHECK(tierNote(Tier::Untested, "3.10.1").contains("older"));
    CHECK(tierNote(Tier::Tested, "3.12.0").isEmpty());
}

TEST(tools_setup_prefers_the_newest_tested_python) {
    CHECK_EQ(preferred({"3.9.6", "3.14.0", "3.11.2", "3.13.1", "3.12.9"}), 3);
    CHECK_EQ(preferred({"3.10.1", "3.14.0"}), 1);
    CHECK_EQ(preferred({"3.12.3", "3.12.3"}), 0);
    CHECK_EQ(preferred({"3.12.9", "3.12.10"}), 1);
    CHECK_EQ(preferred({"3.9.6", ""}), -1);
    CHECK_EQ(preferred({}), -1);
}

TEST(tools_setup_steps_clear_only_a_venv) {
    QTemporaryDir tmp;
    const QString dir = venvDir(tmp.filePath("settings.json"));
    CHECK_EQ(dir.toStdString(), tmp.filePath("tools").toStdString());
    const QString vpy = projectsetup::venvPython(tmp.path(), "tools");
    auto s = steps("/usr/bin/python3.12", dir);
    CHECK_EQ(s.size(), 3);
    CHECK(s.value(0) == QStringList({"/usr/bin/python3.12", "-m", "venv", dir}));
    CHECK(s.value(1) ==
          QStringList({vpy, "-m", "pip", "install", "debugpy", "jedi-language-server", "ruff"}));
    CHECK(s.value(2).value(0) == vpy);
    // Someone's own folder of that name: never emptied.
    QDir().mkpath(dir);
    CHECK(!steps("/usr/bin/python3.12", dir).value(0).contains("--clear"));
    QFile f(dir + "/pyvenv.cfg");
    CHECK(f.open(QIODevice::WriteOnly));
    f.close();
    CHECK(steps("/usr/bin/python3.12", dir).value(0).contains("--clear"));

    CHECK(pluginSteps(dir, {}).isEmpty());
    CHECK(pluginSteps(dir, {"paramiko==4.0.0"}).value(0) ==
          QStringList({vpy, "-m", "pip", "install", "--prefer-binary", "paramiko==4.0.0"}));
    // Read from the SSH plugin's own plugin.json, paramiko held at 4.0.0.
    CHECK(sshPluginRequires().contains("paramiko==4.0.0"));
    CHECK_EQ(packageNames(sshPluginRequires()).toStdString(),
             std::string("paramiko, cryptography, PyYAML"));
    CHECK_EQ(packageNames({"a", "b[x]>=1", "c", "d", "e", "f", "g"}).toStdString(),
             std::string("a, b, c, d, e and 2 more"));

    CHECK_EQ(homeRelative(QDir::homePath() + "/.pybenchide/tools/bin/python").toStdString(),
             std::string("~/.pybenchide/tools/bin/python"));
    CHECK_EQ(homeRelative("/opt/x/python").toStdString(), std::string("/opt/x/python"));
}

TEST(tools_setup_window_installs_and_sets_the_tools_interpreter) {
    SettingsFile sf;
    OfflineWheels wheels;
    CHECK(wheels.ok);
    QTemporaryDir home;
    InterpreterPicker::setRoots(emptyRoots(home));
    auto *w = new MainWindow();
    w->show();
    QAction *a = w->findChild<QAction *>("setUpTools");
    CHECK(a != nullptr);
    if (a) a->trigger();
    QPointer<ToolsSetupDialog> d = w->toolsSetupDialog();
    CHECK(d != nullptr);
    if (!d) { delete w; return; }
    CHECK(w->openToolsSetup() == d);  // one at a time
    CHECK(pick(d));
    // On the first run, with no plugin linked, the SSH plugin's are offered.
    CHECK(d->pluginsCheck()->isVisible());
    CHECK(d->pluginsCheck()->isChecked());
    CHECK(d->pluginsCheck()->text().contains("paramiko, cryptography, PyYAML"));
    // An open Settings dialog must not write the old value back.
    SettingsDialog *sd = w->openSettingsDialog();
    bool finished = false, ok = false;
    QObject::connect(d, &ToolsSetupDialog::installFinished, [&](bool r) { finished = true; ok = r; });
    d->installButton()->click();
    CHECK(d->isInstalling());
    CHECK(waitFor([&] { return finished; }, 180000));
    dumpOnFail(!ok, "setup output", d->output() ? d->output()->text() : QString());
    CHECK(ok);
    const QString want =
        projectsetup::venvPython(QFileInfo(sf.path).absolutePath(), QStringLiteral("tools"));
    CHECK(QFileInfo::exists(want));
    QProcess p;
    p.start(want, {"-c", "import paramiko, cryptography, yaml\n"
                         "from importlib.metadata import version\nprint(version('paramiko'))"});
    CHECK(p.waitForFinished(30000));
    CHECK_EQ(p.readAllStandardOutput().trimmed().toStdString(), std::string("4.0.0"));
    CHECK_EQ(QDir::cleanPath(w->appSettings()->toolsPython()).toStdString(),
             QDir::cleanPath(want).toStdString());
    CHECK(sf.read().contains("tools"));
    CHECK_EQ(sd->toolsField()->text().toStdString(),
             w->appSettings()->toolsPythonAsWritten().toStdString());
    // The button is Done now, and closes it.
    d->installButton()->click();
    CHECK(waitFor([&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return d.isNull();
    }, 5000));
    delete w;
    InterpreterPicker::setRoots({});
}

TEST(tools_setup_a_package_that_cannot_load_is_a_failure) {
    OfflineWheels wheels(false);
    CHECK(wheels.ok);
    QTemporaryDir tmp;
    ToolsSetupDialog d(tmp.filePath("tools"), emptyRoots(tmp));
    bool used = false, told = false, finished = false, ok = true;
    d.setInstalled([&](const QString &, QString *) { return used = true; });
    d.setNotInstalled([&] { told = true; });
    QObject::connect(&d, &ToolsSetupDialog::installFinished, [&](bool r) { finished = true; ok = r; });
    d.show();
    CHECK(pick(&d));
    d.install();
    CHECK(waitFor([&] { return finished; }, 180000));
    CHECK(!ok);
    CHECK(!used);
    CHECK(told);
    CHECK(d.isVisible());
    CHECK(d.statusLabel()->text().contains("failed"));
    CHECK(d.output() && waitFor([&] { return d.output()->text().contains("cannot load here"); }, 5000));
    CHECK(d.installButton()->isEnabled());
    d.reject();  // Back to the list, then away
    CHECK(d.isVisible());
    CHECK(!d.selectedPython().isEmpty());
    d.reject();
    CHECK(!d.isVisible());
}

TEST(tools_setup_plugin_packages_that_fail_leave_the_tools_set_up) {
    OfflineWheels wheels;
    CHECK(wheels.ok);
    QTemporaryDir tmp;
    for (const bool wanted : {true, false}) {
        ToolsSetupDialog d(tmp.filePath("tools"), emptyRoots(tmp));
        d.setPluginPackages({"no-such-driver==1.0"});
        bool used = false, told = false, finished = false, ok = false;
        d.setInstalled([&](const QString &, QString *) { return used = true; });
        d.setNotInstalled([&] { told = true; });
        QObject::connect(&d, &ToolsSetupDialog::installFinished,
                         [&](bool r) { finished = true; ok = r; });
        d.show();
        CHECK(pick(&d));
        d.pluginsCheck()->setChecked(wanted);
        d.install();
        CHECK(waitFor([&] { return finished; }, 180000));
        CHECK(ok);
        CHECK(used);
        CHECK(!told);
        CHECK_EQ(d.statusLabel()->text().contains("did not install"), wanted);
        CHECK(waitFor([&] { return d.output()->text().contains("setup"); }, 5000));
        CHECK_EQ(d.output()->text().contains("no-such-driver"), wanted);
        CHECK(d.installButton()->text().contains("Done"));
    }
}

TEST(tools_setup_offers_what_linked_plugins_need) {
    SettingsFile sf;
    QTemporaryDir home, plugin;
    InterpreterPicker::setRoots(emptyRoots(home));
    const auto put = [&](const QString &name, const QByteArray &text) {
        QFile f(plugin.filePath(name));
        CHECK(f.open(QIODevice::WriteOnly));
        f.write(text);
    };
    put("plugin.json", R"({"id": "needy", "name": "Needy", "version": "1", "protocol": 1,
                           "main": "main.py", "requires": ["psycopg>=3", "PyYAML>=6"]})");
    // Still starting for as long as the case looks.
    put("main.py", "import time\ntime.sleep(60)\n");
    MainWindow w;
    w.show();
    const QStringList linked = w.linkedPlugins();
    for (const QString &dir : linked) w.unlinkPlugin(dir);
    CHECK(w.toolsPluginPackages() == sshPluginRequires());
    QString error;
    CHECK(w.linkPlugin(plugin.path(), &error));
    CHECK(w.toolsPluginPackages() == sshPluginRequires() + QStringList{"psycopg>=3"});

    // One running in the tools venv has to be closed first.
    const QString tools = venvDir(sf.path);
    QProcess p;
    p.start(absolutePython(), {"-m", "venv", "--without-pip", tools});
    CHECK(p.waitForFinished(60000) && p.exitCode() == 0);
    const QString py = projectsetup::venvPython(QFileInfo(tools).absolutePath(), "tools");
    AppSettings::Values v = w.appSettings()->values();
    v.toolsPython = py;
    CHECK(w.appSettings()->write(v, &error));
    PluginTab *tab = w.openPlugin("needy");
    CHECK(tab != nullptr);
    CHECK(tab && waitFor([&] { return tab->client()->state() == JsonRpcProcess::State::Starting; }, 5000));
    ToolsSetupDialog *d = w.openToolsSetup();
    CHECK(pick(d));
    d->install();
    CHECK(!d->isInstalling());
    CHECK(d->statusLabel()->text().contains("Needy"));

    // One with a venv of its own needs nothing there.
    p.start(absolutePython(), {"-m", "venv", "--without-pip", plugin.filePath(".venv")});
    CHECK(p.waitForFinished(60000) && p.exitCode() == 0);
    CHECK(w.toolsPluginPackages() == sshPluginRequires());
    w.unlinkPlugin(QDir(plugin.path()).absolutePath());
    InterpreterPicker::setRoots({});
}

TEST(tools_setup_cancel_stops_it_and_a_refusal_starts_nothing) {
    QTemporaryDir tmp;
    ToolsSetupDialog d(tmp.filePath("tools"), emptyRoots(tmp));
    d.show();
    CHECK(waitFor([&] { return !d.isScanning(); }, 60000));
    bool used = false, refuse = true;
    d.setInstalled([&](const QString &, QString *) { return used = true; });
    d.setBeforeInstall([&](QString *e) { *e = "busy"; return !refuse; });
    CHECK(pick(&d));
    d.install();
    CHECK(!d.isInstalling());
    CHECK(d.output() == nullptr);
    CHECK_EQ(d.statusLabel()->text().toStdString(), std::string("busy"));
    refuse = false;
    d.install();
    CHECK(d.isInstalling());
    d.reject();
    CHECK(!d.isInstalling());
    CHECK(d.isVisible());
    CHECK(d.output() && !d.output()->running());
    pump(300);
    CHECK(!used);
}

// The dialog, for looking at: PYBENCHIDE_SHOT=/tmp/shot.
TEST(tools_setup_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    SettingsFile sf;
    auto *w = new MainWindow();
    w->resize(1100, 700);
    w->show();
    ToolsSetupDialog *d = w->openToolsSetup();
    waitFor([&] { return !d->isScanning(); }, 60000);
    pump(300);
    d->grab().save(shot + "-tools-list.png");
    bool finished = false;
    QObject::connect(d, &ToolsSetupDialog::installFinished, [&] { finished = true; });
    d->install();
    waitFor([&] { return finished; }, 180000);
    pump(300);
    d->grab().save(shot + "-tools-done.png");
    delete w;
}
