// tests/test_packages.cpp
//
// The Packages tab: what the interpreter's own list says, the commands for
// pip and for uv, and the window end to end against a real venv, with wheels
// made here so that nothing is fetched.
#include <QAction>
#include <QClipboard>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <memory>

#include "mainwindow.h"
#include "packages.h"
#include "packagesview.h"
#include "projectsetup.h"
#include "terminaltab.h"
#include "testutil.h"

using namespace packages;

namespace {

QString basePython() {
    const QString p = testPython();
    return QFileInfo(p).isAbsolute() ? p : QStandardPaths::findExecutable(p);
}

bool python(const QStringList &args, const QString &dir) {
    QProcess p;
    p.setWorkingDirectory(dir);
    p.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    p.start(basePython(), args);
    return p.waitForFinished(180000) && p.exitCode() == 0;
}

// pb_demo_NAME-VERSION-py3-none-any.whl
bool makeWheel(const QString &dir, const QString &name, const QString &version, const QString &needs = {}) {
    return python({"-c",
                   "import sys, zipfile\n"
                   "n, v, needs = sys.argv[1:4]\n"
                   "i = f'{n}-{v}.dist-info/'\n"
                   "z = zipfile.ZipFile(f'{n}-{v}-py3-none-any.whl', 'w')\n"
                   "z.writestr(n + '.py', 'x = 1\\n')\n"
                   "z.writestr(i + 'METADATA', f'Metadata-Version: 2.1\\nName: {n}\\nVersion: {v}\\n'\n"
                   "           'Summary: Made <b>here</b>\\n' + (f'Requires-Dist: {needs}\\n' if needs else ''))\n"
                   "z.writestr(i + 'WHEEL', 'Wheel-Version: 1.0\\nGenerator: t\\nRoot-Is-Purelib: true\\nTag: py3-none-any\\n')\n"
                   "z.writestr(i + 'RECORD', f'{n}.py,,\\n{i}METADATA,,\\n{i}WHEEL,,\\n{i}RECORD,,\\n')\n"
                   "z.close()\n",
                   name, version, needs}, dir);
}

QTreeWidgetItem *row(PackagesView *v, const QString &name) {
    for (int i = 0; i < v->list()->topLevelItemCount(); ++i)
        if (v->list()->topLevelItem(i)->text(0) == name) return v->list()->topLevelItem(i);
    return nullptr;
}

}  // namespace

TEST(packages_commands) {
    Listing l;
    l.hasPip = true;
    const Tool pip = toolFor(l, "/v/python", "/bin/uv");
    CHECK(pip.kind == Tool::Pip);
    CHECK(installCommand(pip, {"a", "b>=2"}) == QStringList({"/v/python", "-m", "pip", "install", "a", "b>=2"}));
    CHECK(installCommand(pip, {"a"}, true).contains("--upgrade"));
    CHECK(uninstallCommand(pip, {"a"}) == QStringList({"/v/python", "-m", "pip", "uninstall", "-y", "a"}));
    l.hasPip = false;
    const Tool uv = toolFor(l, "/v/python", "/bin/uv");
    CHECK(installCommand(uv, {"a"}) == QStringList({"/bin/uv", "pip", "install", "--python", "/v/python", "a"}));
    CHECK(uninstallCommand(uv, {"a"}) == QStringList({"/bin/uv", "pip", "uninstall", "--python", "/v/python", "a"}));
    const Tool none = toolFor(l, "/v/python", QString());
    CHECK(installCommand(none, {"a"}).isEmpty() && outdatedCommand(none).isEmpty());
    CHECK(installCommand(pip, {}).isEmpty() && uninstallCommand(pip, {}).isEmpty());
}

TEST(packages_what_is_typed) {
    CHECK(installArguments("httpx 'rich >= 13' \"x[y]\"") == QStringList({"httpx", "rich >= 13", "x[y]"}));
    CHECK(installArguments("-r requirements.txt") == QStringList({"-r", "requirements.txt"}));
    for (const char *pasted : {"pip install httpx", "$ pip3 install httpx", "python -m pip install httpx",
                               "python3.12 -m pip install httpx", "uv pip install httpx"})
        CHECK(installArguments(pasted) == QStringList{"httpx"});
    CHECK(installArguments("pip") == QStringList{"pip"});
    CHECK(installArguments("pip-tools") == QStringList{"pip-tools"});
    CHECK(installArguments("pip install").isEmpty());
}

TEST(packages_outdated_answers) {
    bool ok = false;
    const auto got = parseOutdated(R"([{"name": "Ruamel.Yaml", "version": "1", "latest_version": "2"}])", &ok);
    CHECK(ok && got.value("ruamel-yaml") == "2");
    CHECK(parseOutdated("[]", &ok).isEmpty() && ok);
    parseOutdated("WARNING: x", &ok);
    CHECK(!ok);
}

TEST(packages_listing_from_an_interpreter) {
    QTemporaryDir tmp;
    // Neither a module of the project's nor something printed at the start
    // gets in the way.
    QFile bad(tmp.filePath("json.py"));
    CHECK(bad.open(QIODevice::WriteOnly) && bad.write("raise SystemExit('the wrong json')\n") > 0);
    bad.close();
    QProcess p;
    p.setWorkingDirectory(tmp.path());
    p.start(basePython(), {"-c", listScript()});
    CHECK(p.waitForFinished(30000));
    const Listing l = parseListing("noise\n" + p.readAllStandardOutput() + "more\n");
    CHECK(l.error.isEmpty());
    CHECK(!l.version.isEmpty() && !l.all.isEmpty());
    CHECK(l.find("DEBUGPY") != nullptr);
    CHECK(!parseListing("Traceback\n").error.isEmpty());
}

TEST(packages_window_installs_and_uninstalls) {
    QTemporaryDir tmp;
    const QString root = QFileInfo(tmp.path()).canonicalFilePath();
    CHECK(python({"-m", "venv", "venv"}, root));
    CHECK(makeWheel(root, "pb_demo_a", "1.0"));
    CHECK(makeWheel(root, "pb_demo_a", "2.0"));
    CHECK(makeWheel(root, "pb_demo_b", "1.0", "pb-demo.a>=1"));

    auto w = std::make_unique<MainWindow>();
    w->resize(1200, 800);
    w->show();
    CHECK(w->openProject(root));
    int ended = -99;
    QObject::connect(w.get(), &MainWindow::projectSetupFinished, [&](int c) { ended = c; });
    w->findChild<QAction *>("viewPackages")->trigger();
    PackagesView *v = w->packagesView();
    CHECK(v != nullptr);
    if (!v) return;
    QTabWidget *panel = nullptr;
    for (QTabWidget *t : w->findChildren<QTabWidget *>())
        if (t->indexOf(v) >= 0) panel = t;
    CHECK(panel != nullptr);
    if (!panel) return;
    CHECK(waitFor([&] { return !v->isListing() && !v->listing().version.isEmpty(); }, 30000));
    CHECK(v->interpreter() == projectsetup::venvPython(root, "venv"));
    CHECK(v->listing().environment && !v->listing().managed && v->listing().hasPip);
    CHECK(row(v, "pip") != nullptr);
    CHECK(!v->button("packagesInstall")->isEnabled() && !v->button("packagesUninstall")->isEnabled());

    // Typed, run in the Setup tab, and back to a list that has it.
    const auto run = [&](const auto &start) {
        ended = -99;
        start();
        CHECK(panel->currentWidget() == w->setupTerminal());
        CHECK(!v->button("packagesInstall")->isEnabled());
        return waitFor([&] { return ended != -99 && !v->isListing(); }, 120000) && ended == 0;
    };
    v->installField()->setText("--no-index ./pb_demo_a-1.0-py3-none-any.whl './pb_demo_b-1.0-py3-none-any.whl'");
    CHECK(run([&] { Q_EMIT v->installField()->returnPressed(); }));
    CHECK(panel->currentWidget() == v);
    CHECK(v->installField()->text().isEmpty());
    CHECK(waitFor([&] { return row(v, "pb_demo_a") && row(v, "pb_demo_b"); }, 30000));
    if (!row(v, "pb_demo_a")) return;
    CHECK(row(v, "pb_demo_a")->text(PackagesView::Version) == "1.0");
    CHECK(row(v, "pb_demo_a")->toolTip(0).contains("Needed by pb_demo_b"));

    // One that fails: its message stays in front, and so does what was typed.
    v->installField()->setText("--no-index pb-demo-none");
    ended = -99;
    v->button("packagesInstall")->click();
    CHECK(waitFor([&] { return ended != -99; }, 60000));
    CHECK(ended != 0 && panel->currentWidget() == w->setupTerminal());
    CHECK(v->installField()->text() == "--no-index pb-demo-none");
    v->installField()->clear();
    w->showPackages();
    CHECK(waitFor([&] { return !v->isListing() && row(v, "pb_demo_a"); }, 30000));

    // A filter takes what it hides out of the selection.
    v->list()->selectAll();
    v->filterField()->setText("PB_DEMO");
    CHECK(v->selectedNames() == QStringList({"pb_demo_a", "pb_demo_b"}));
    const std::unique_ptr<QMenu> menu(v->buildMenu());
    menu->findChild<QAction *>("packagesCopy")->trigger();
    CHECK(QGuiApplication::clipboard()->text() == "pb_demo_a==1.0\npb_demo_b==1.0");

    // Uninstalling says who needs it, and does nothing when told not to.
    v->list()->clearSelection();
    row(v, "pb_demo_a")->setSelected(true);
    QString asked;
    bool answer = false;
    v->setConfirmHandler([&](const QString &t) { asked = t; return answer; });
    ended = -99;
    v->button("packagesUninstall")->click();
    CHECK(asked.contains("Uninstall pb_demo_a?") && asked.contains("needed by pb_demo_b"));
    pump(200);
    CHECK_EQ(ended, -99);
    // Both together: neither is left behind to need the other.
    row(v, "pb_demo_b")->setSelected(true);
    answer = true;
    CHECK(run([&] { v->button("packagesUninstall")->click(); }));
    CHECK(!asked.contains("needed by"));
    CHECK(waitFor([&] { return !v->isListing() && row(v, "pip") && !row(v, "pb_demo_a"); }, 30000));

    // Closing the Setup tab half way gives the buttons back.
    v->filterField()->clear();
    v->installField()->setText("--no-index --find-links . pb-demo-a");
    v->button("packagesInstall")->click();
    Q_EMIT panel->tabCloseRequested(panel->indexOf(w->setupTerminal()));
    w->showPackages();
    CHECK(waitFor([&] { return !v->isListing() && v->button("packagesRefresh")->isEnabled(); }, 60000));
}

TEST(packages_window_follows_the_interpreter) {
    MainWindow w;
    w.show();
    w.pythonField()->setText(testPython());
    PackagesView *v = w.showPackages();
    CHECK(waitFor([&] { return !v->isListing() && !v->listing().version.isEmpty(); }, 30000));
    w.pythonField()->setText("/no/such/python");
    Q_EMIT w.pythonField()->editingFinished();
    CHECK(waitFor([&] { return !v->isListing() && !v->listing().error.isEmpty(); }, 10000));
    CHECK(v->about()->text().contains("was not found"));
    CHECK_EQ(v->list()->topLevelItemCount(), 0);
    CHECK(!v->button("packagesUpdates")->isEnabled());
}

// PYBENCHIDE_SHOT=<prefix>: a project with a venv and a few real packages,
// from PyPI, after Check for Updates.
TEST(packages_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    QTemporaryDir tmp;
    const QString root = QFileInfo(tmp.path()).canonicalFilePath() + "/netinventory";
    QDir().mkpath(root);
    CHECK(python({"-m", "venv", "venv"}, root));
    QProcess p;
    p.start(projectsetup::venvPython(root, "venv"),
            {"-m", "pip", "install", "-q", "netmiko==4.4.0", "rich==13.7.0", "PyYAML", "httpx==0.27.0"});
    CHECK(p.waitForFinished(180000) && p.exitCode() == 0);
    auto w = std::make_unique<MainWindow>();
    w->resize(1300, 820);
    w->setAppearance(appearance::Mode::Dark);
    w->show();
    CHECK(w->openProject(root));
    PackagesView *v = w->showPackages();
    CHECK(waitFor([&] { return !v->isListing() && row(v, "netmiko"); }, 30000));
    v->button("packagesUpdates")->click();
    CHECK(waitFor([&] { return !v->isChecking(); }, 120000));
    row(v, "netmiko")->setSelected(true);
    CHECK(!v->list()->topLevelItem(0)->text(PackagesView::Latest).isEmpty());  // first in the list
    CHECK(v->list()->topLevelItem(v->list()->topLevelItemCount() - 1)->text(PackagesView::Latest).isEmpty());
    w->resizeDocks({w->findChild<QDockWidget *>("consoleDock")}, {420}, Qt::Vertical);
    pump(300);
    w->grab().save(shot + "-packages.png");
}
