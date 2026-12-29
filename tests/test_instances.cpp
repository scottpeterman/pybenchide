// tests/test_instances.cpp
//
// One project, one window: src/instances.*, and what the File menu does with
// a project while another is open. No second pybenchide is started; a second
// MainWindow stands in for it, as the socket cannot tell the difference.
#include <QAction>
#include <QTemporaryDir>
#include <atomic>
#include <thread>

#include "harness.h"
#include "instances.h"
#include "mainwindow.h"
#include "project.h"
#include "recents.h"
#include "testutil.h"

namespace {
QString real(const QTemporaryDir &d) { return QFileInfo(d.path()).canonicalFilePath(); }
}  // namespace

TEST(instances_command) {
    auto c = instances::commandFor("/Applications/PyBenchIDE.app/Contents/MacOS/pybenchide", "/x y");
    CHECK(c.program == "/usr/bin/open");
    CHECK(c.args == QStringList({"-n", "/Applications/PyBenchIDE.app", "--args", "--new-window", "/x y"}));
    c = instances::commandFor("/usr/bin/pybenchide", QString());
    CHECK(c.program == "/usr/bin/pybenchide" && c.args == QStringList{"--new-window"});
#ifndef Q_OS_WIN
    // A packaged Linux tree: through its launcher, if there is one.
    QTemporaryDir d;
    CHECK(instances::commandFor(d.filePath("pybenchide.bin"), "").program.endsWith(".bin"));
    QFile f(d.filePath("pybenchide"));
    CHECK(f.open(QIODevice::WriteOnly));
    f.close();
    f.setPermissions(QFile::ReadOwner | QFile::ExeOwner);
    CHECK(instances::commandFor(d.filePath("pybenchide.bin"), "").program == d.filePath("pybenchide"));
#endif
}

TEST(instances_claim) {
    QTemporaryDir d;
    const QString root = real(d);
    CHECK(!instances::isOpen(root) && !instances::raise(root));
    int raised = 0;
    {
        instances::Claim c;
        QObject::connect(&c, &instances::Claim::raiseRequested, [&] { ++raised; });
        c.take(root);
        CHECK(instances::isOpen(root));
        pump(100);
        CHECK_EQ(raised, 0);  // asking is not raising
        // From elsewhere, as it always is: this thread has to be free to read.
        std::atomic_bool said{false};
        std::thread other([&] { said = instances::raise(root); });
        CHECK(waitFor([&] { return raised == 1; }, 5000));
        other.join();
        CHECK(said);
        CHECK(!instances::isOpen(root + "/sub"));
        c.release();
        CHECK(!instances::isOpen(root));
        c.take(root);
    }
    CHECK(!instances::isOpen(root));
}

TEST(instances_a_project_is_open_in_one_window) {
    QTemporaryDir one, two;
    MainWindow a, b;
    CHECK(a.openProject(real(one)));
    CHECK(a.openProject(real(one)));  // its own
    CHECK(!b.openProject(real(one)));
    CHECK(b.project() == nullptr);
    CHECK(b.openProject(real(two)));
    CHECK(recents::lastProject() == real(two));
    // Closing one forgets its own as the last, and not the other window's.
    CHECK(a.closeProject());
    CHECK(recents::lastProject() == real(two));
    // And lets it go.
    CHECK(b.openProject(real(one)));
    CHECK(!a.reopenLastProject());  // b has it
    CHECK(a.project() == nullptr);
    CHECK(b.closeProject());
}

TEST(instances_where_a_project_opens) {
    QTemporaryDir one, two, three;
    MainWindow w;
    QStringList launched, asked;
    auto answer = MainWindow::Where::Nowhere;
    w.setWindowLauncher([&](const QString &f, QString *) {
        launched << f;
        return true;
    });
    w.setWhereToOpen([&](const QString &root, bool here) {
        CHECK(here);
        asked << root;
        return answer;
    });
    w.openProjectAsking(real(one));  // none open: here, unasked
    CHECK(w.project() && w.project()->root() == real(one));
    w.openProjectAsking(real(one));
    CHECK(asked.isEmpty());
    w.openProjectAsking(real(two));
    CHECK(asked == QStringList{real(two)} && launched.isEmpty());
    CHECK(w.project()->root() == real(one));
    answer = MainWindow::Where::NewWindow;
    w.openProjectAsking(real(two));
    CHECK(launched == QStringList{real(two)});
    CHECK(w.project()->root() == real(one));
    answer = MainWindow::Where::Here;
    w.openProjectAsking(real(two));
    CHECK(w.project()->root() == real(two));
    // Another window has it: brought forward, and nothing to ask.
    MainWindow other;
    CHECK(other.openProject(real(three)));
    asked.clear();
    w.openProjectAsking(real(three));
    CHECK(asked.isEmpty() && w.project()->root() == real(two));
    launched.clear();
    w.findChild<QAction *>("newWindow")->trigger();
    CHECK(launched == QStringList{QString()});
    CHECK(other.closeProject());
    CHECK(w.closeProject());
}
