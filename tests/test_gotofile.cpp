// tests/test_gotofile.cpp
//
// Go to File: how names are matched and ordered, what is listed, and the
// panel in the window, driven with real key events.
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QTemporaryDir>

#include <ostream>

#include "acedqt/editorwidget.h"
#include "appstate.h"
#include "fsutil.h"
#include "gotofile.h"
#include "mainwindow.h"
#include "recents.h"
#include "testutil.h"

namespace {

void put(const QString &path, const QByteArray &text = "x = 1\n") {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(text);
}

void key(QWidget *w, int k, Qt::KeyboardModifiers m = Qt::NoModifier) {
    QKeyEvent press(QEvent::KeyPress, k, m);
    QApplication::sendEvent(w, &press);
}

std::string first(const QString &pattern, const QStringList &files,
                  const QStringList &recent = {}) {
    return gotofile::rank(pattern, files, recent, 50).value(0).toStdString();
}

}  // namespace

TEST(gotofile_scores_the_name_before_the_path) {
    using gotofile::score;
    CHECK(score("ssh", "net/ssh.py") > score("ssh", "net/ssh_client.py"));
    CHECK(score("ssh.py", "net/ssh.py") > score("ssh", "net/ssh.py"));
    CHECK(score("ssh", "ssh_client.py") > score("ssh", "my_ssh.py"));
    CHECK(score("ssh", "my_ssh.py") > score("ssh", "mossh.py"));
    CHECK(score("ssh", "mossh.py") > score("ssh", "ssh/other.py"));
    CHECK(score("ssh", "ssh/other.py") > 0);
    CHECK(score("mwed", "src/mainwindow_editors.cpp") > 0);
    CHECK(score("SSH", "ssh.py") == score("ssh", "ssh.py"));
    CHECK_EQ(score("zzz", "ssh.py"), 0);
    CHECK_EQ(score("yss", "ssh.py"), 0);  // the letters, but not in order
    // A slash means the path, either way round.
    CHECK(score("net/ss", "src/net/ssh.py") > 0);
    CHECK(score("net\\ss", "src/net/ssh.py") > 0);
    CHECK_EQ(score("ssh/net", "src/net/ssh.py"), 0);
}

TEST(gotofile_ranks_by_score_then_recency_then_length) {
    const QStringList files{"a/config_loader.py", "b/config.py", "c/config.json", "test_config.py"};
    CHECK_EQ(first("config", files), std::string("b/config.py"));
    CHECK_EQ(first("config", files, {"c/config.json"}), std::string("c/config.json"));
    CHECK_EQ(first("cl", files), std::string("a/config_loader.py"));
    CHECK_EQ(gotofile::rank("config", files, {}, 2).size(), 2);
    // Nothing typed: recent files, then the tree's order; one no longer
    // there is not offered.
    const QStringList all = gotofile::rank("", files, {"test_config.py", "gone.py"}, 50);
    CHECK_EQ(all.size(), 4);
    CHECK_EQ(all.value(0).toStdString(), std::string("test_config.py"));
    CHECK_EQ(all.value(1).toStdString(), std::string("a/config_loader.py"));
}

TEST(gotofile_parses_a_line_and_column) {
    CHECK_EQ(gotofile::parse("ssh.py").row, -1);
    CHECK_EQ(gotofile::parse("ssh.py:42").row, 41);
    CHECK_EQ(gotofile::parse("ssh.py:42").pattern.toStdString(), std::string("ssh.py"));
    CHECK_EQ(gotofile::parse("ssh.py:42:7").column, 6);
    CHECK_EQ(gotofile::parse("ssh.py:").row, -1);  // still being typed
    CHECK_EQ(gotofile::parse("ssh.py:").pattern.toStdString(), std::string("ssh.py"));
}

TEST(gotofile_window_lists_filters_and_opens) {
    QTemporaryDir tmp;
    const QString r = QFileInfo(tmp.path()).canonicalFilePath();
    put(r + "/main.py");
    put(r + "/net/ssh.py", "a = 1\nb = 2\nc = 3\n");
    put(r + "/net/ssh_client.py");
    put(r + "/env/pyvenv.cfg");
    put(r + "/env/lib/ssh_in_venv.py");
    put(r + "/__pycache__/ssh.pyc");
    recents::clear();
    MainWindow w;
    w.resize(1000, 700);
    w.show();
    CHECK(w.openProject(r));
    w.openPath(r + "/main.py");
    w.openPath(r + "/net/ssh_client.py");
    w.findChild<QAction *>("goToFileAction")->trigger();
    GoToFile *g = w.goToFile();
    CHECK(g != nullptr);
    if (!g) return;
    CHECK(g->isVisible());
    CHECK(waitFor([&] { return !g->isListing(); }));
    // The venv and the excluded folder are left out; the file before the one
    // in front comes first.
    CHECK_EQ(g->shown().value(0).toStdString(), std::string("main.py"));
    CHECK(!g->shown().join(' ').contains("venv"));
    CHECK(!g->shown().join(' ').contains("pyc"));

    g->field()->setText("ssh");
    CHECK_EQ(g->shown().value(0).toStdString(), std::string("net/ssh.py"));
    CHECK_EQ(g->shown().size(), 2);
    key(g->field(), Qt::Key_Down);
    CHECK_EQ(g->list()->currentRow(), 1);
    key(g->field(), Qt::Key_Down);  // round to the top
    CHECK_EQ(g->list()->currentRow(), 0);

    g->field()->setText("ssh.py:3");
    key(g->field(), Qt::Key_Return);
    CHECK(!g->isVisible());
    CHECK_EQ(w.pathOf(w.currentEditor()).toStdString(), (r + "/net/ssh.py").toStdString());
    CHECK_EQ(w.currentEditor()->cursor().row, 2);
    // With a line it was a jump: Back returns.
    CHECK(w.navigateBack());
    CHECK_EQ(w.pathOf(w.currentEditor()).toStdString(), (r + "/net/ssh_client.py").toStdString());

    // Esc closes it and opens nothing; no match says so.
    const auto tabs = w.findChildren<acedqt::EditorWidget *>().size();
    w.showGoToFile();
    CHECK(g->field()->text().isEmpty());
    CHECK(waitFor([&] { return !g->isListing(); }));
    g->field()->setText("no such thing");
    CHECK_EQ(g->list()->count(), 0);
    key(g->field(), Qt::Key_Return);
    CHECK(g->isVisible());
    key(g->field(), Qt::Key_Escape);
    CHECK(!g->isVisible());
    CHECK_EQ(w.findChildren<acedqt::EditorWidget *>().size(), tabs);
}

TEST(gotofile_a_window_closed_while_listing_is_safe) {
    QTemporaryDir tmp;
    for (int i = 0; i < 300; ++i) put(tmp.filePath(QString("d%1/f%2.py").arg(i % 20).arg(i)));
    for (int i = 0; i < 5; ++i) {
        MainWindow w;
        w.openProject(tmp.path());
        w.showGoToFile();
    }
    pump(100);
}

// PYBENCHIDE_SHOT=/tmp/shot: -gotofile.png over this repo's own files.
TEST(gotofile_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty()) return;
    MainWindow w;
    w.resize(1280, 820);
    w.show();
    QTemporaryDir tmp;
    for (const char *n : {"inventory.py", "poller.py", "net/ssh_client.py", "net/snmp_poller.py",
                          "net/session.py", "tests/test_poller.py", "tests/test_ssh_client.py",
                          "docs/notes.md", "parsers/lldp_parser.py"})
        put(tmp.filePath(QString::fromLatin1(n)), "import os\n\n\ndef main():\n    return 0\n");
    w.openProject(tmp.path());
    w.openPath(tmp.filePath("inventory.py"));
    w.showGoToFile();
    waitFor([&] { return !w.goToFile()->isListing(); });
    w.goToFile()->field()->setText("po");
    pump(200);
    w.grab().save(shot + "-gotofile.png");
}
