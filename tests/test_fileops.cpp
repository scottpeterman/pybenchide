// tests/test_fileops.cpp
//
// The project tree's file management: the clipboard formats shared with the
// desktop's file managers, the copy/move engine (from anyfileqt), paste with
// its dialog, drag and drop, and open tabs following a move.
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScreen>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTreeWidget>
#include <QUrl>
#include <QtEndian>

#include "aced/document.h"
#include "fileops.h"
#include "mainwindow.h"
#include "pastedialog.h"
#include "projecttree.h"
#include "testutil.h"

#include <ostream>

inline std::ostream &operator<<(std::ostream &os, const QString &s) {
    return os << '"' << s.toStdString() << '"';
}
inline std::ostream &operator<<(std::ostream &os, const QByteArray &b) {
    return os << '"' << b.toStdString() << '"';
}
inline std::ostream &operator<<(std::ostream &os, const QStringList &l) {
    os << '[';
    for (int i = 0; i < l.size(); ++i) os << (i ? ", " : "") << l.at(i);
    return os << ']';
}

using namespace fileops;
using acedqt::EditorWidget;

namespace {

void put(const QString &path, const QByteArray &data = "x = 1\n") {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(data);
}

QByteArray slurp(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QString rootOf(const QTemporaryDir &t) { return QFileInfo(t.path()).canonicalFilePath(); }

// Runs one job to completion on this thread, as anyfileqt's tests do.
JobResult runJob(OpKind kind, const QStringList &src, const QString &dest,
                 const QString &name = QString(),
                 ConflictChoice onConflict = ConflictChoice::Skip) {
    FileJob job(kind, src, dest);
    job.setTargetName(name);
    job.setDefaultConflictChoice(onConflict);
    job.run();
    return job.result();
}

ProjectTree *treeOn(const QString &root) {
    auto *tree = new ProjectTree;
    tree->setRoot(root, {});
    waitFor([&] { return tree->isIdle(); });
    return tree;
}

bool waitIdle(ProjectTree *tree) {
    return waitFor([&] { return !tree->isTransferring(); }, 10000);
}

}  // namespace

// --- clipboard ----------------------------------------------------------------

TEST(fileops_clipboard_round_trips_copy_and_cut) {
    const QStringList paths{"/tmp/a b.py", "/tmp/pkg"};
    for (bool cut : {false, true}) {
        std::unique_ptr<QMimeData> md(makeClipboardData(paths, cut));
        const ClipboardFiles f = readClipboardData(md.get());
        CHECK_EQ(f.paths, paths);
        CHECK_EQ(f.cut, cut);
        CHECK_EQ(isOurCut(md.get()), cut);
        CHECK(md->data("x-special/gnome-copied-files").startsWith(cut ? "cut\nfile://" : "copy\nfile://"));
        CHECK_EQ(md->data("application/x-kde-cutselection"), QByteArray(cut ? "1" : "0"));
        CHECK_EQ(md->text(), QDir::toNativeSeparators("/tmp/a b.py") + "\n" +
                                 QDir::toNativeSeparators("/tmp/pkg"));
    }
}

TEST(fileops_clipboard_reads_other_file_managers) {
    // Nautilus, with only its own format.
    QMimeData gnome;
    gnome.setData("x-special/gnome-copied-files", "cut\nfile:///home/u/a%20b.txt\nfile:///home/u/c");
    ClipboardFiles f = readClipboardData(&gnome);
    CHECK_EQ(f.paths, (QStringList{"/home/u/a b.txt", "/home/u/c"}));
    CHECK(f.cut);
    CHECK(!isOurCut(&gnome));

    // Dolphin: uri-list plus its cut marker.
    QMimeData kde;
    kde.setUrls({QUrl::fromLocalFile("/home/u/x.py")});
    kde.setData("application/x-kde-cutselection", "1");
    f = readClipboardData(&kde);
    CHECK_EQ(f.paths, QStringList{"/home/u/x.py"});
    CHECK(f.cut);

    // Explorer: the DropEffect DWORD.
    QMimeData win;
    win.setUrls({QUrl::fromLocalFile("/c/x.py")});
    QByteArray e(4, '\0');
    qToLittleEndian<quint32>(5, e.data());
    win.setData("application/x-qt-windows-mime;value=\"Preferred DropEffect\"", e);
    CHECK(!readClipboardData(&win).cut);

    // anyfileqt's cut is a cut here too.
    QMimeData any;
    any.setUrls({QUrl::fromLocalFile("/home/u/y")});
    any.setData("application/x-anyfileqt-cut", "1");
    CHECK(readClipboardData(&any).cut);
    CHECK(isOurCut(&any));

    // Text that is not files pastes nothing.
    QMimeData text;
    text.setText("print('hi')");
    CHECK(readClipboardData(&text).paths.isEmpty());
    // Remote URLs are not local files.
    QMimeData web;
    web.setUrls({QUrl("https://example.com/x.py")});
    CHECK(readClipboardData(&web).paths.isEmpty());
}

// --- naming ---------------------------------------------------------------------

TEST(fileops_names_for_copies) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/mod.py");
    CHECK_EQ(copyName(r, "mod.py", false), QString("mod - Copy.py"));
    put(r + "/mod - Copy.py");
    CHECK_EQ(copyName(r, "mod - Copy.py", false), QString("mod - Copy - Copy.py"));
    CHECK_EQ(copyName(r, "mod.py", false), QString("mod - Copy (2).py"));
    CHECK_EQ(keepBothName(r, "mod.py", false), QString("mod (2).py"));
    CHECK_EQ(copyName(r, ".env", false), QString(".env - Copy"));
    CHECK_EQ(copyName(r, "v1.2", true), QString("v1.2 - Copy"));

    CHECK(isPointlessDrop({r + "/a/x.py"}, r + "/a"));         // already there
    CHECK(isPointlessDrop({r + "/a"}, r + "/a/b"));            // into itself
    CHECK(!isPointlessDrop({r + "/a/x.py", r + "/b.py"}, r + "/a"));
    CHECK(!isPointlessDrop({r + "/a/x.py"}, r + "/b"));
}

// --- engine -----------------------------------------------------------------------

TEST(fileops_copy_and_move_on_disk) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py", "A");
    put(r + "/pkg/sub/deep.py", "B");
    QDir().mkpath(r + "/dest");

    // A folder, with everything in it.
    JobResult res = runJob(OpKind::Copy, {r + "/pkg"}, r + "/dest");
    CHECK(res.errors.isEmpty());
    CHECK_EQ(res.created, QStringList{r + "/dest/pkg"});
    CHECK_EQ(slurp(r + "/dest/pkg/sub/deep.py"), QByteArray("B"));
    CHECK(res.moved.isEmpty());

    // Into its own folder: " - Copy".
    res = runJob(OpKind::Copy, {r + "/pkg/mod.py"}, r + "/pkg");
    CHECK_EQ(res.created, QStringList{r + "/pkg/mod - Copy.py"});

    // Into its own folder under a new name: Paste's "New name".
    res = runJob(OpKind::Copy, {r + "/pkg/mod.py"}, r + "/pkg", "mod_v2.py");
    CHECK_EQ(res.created, QStringList{r + "/pkg/mod_v2.py"});
    CHECK_EQ(slurp(r + "/pkg/mod_v2.py"), QByteArray("A"));

    // A move is reported as (from, to).
    res = runJob(OpKind::Move, {r + "/pkg/sub"}, r + "/dest");
    CHECK(!QFileInfo::exists(r + "/pkg/sub"));
    CHECK_EQ(res.moved.size(), 1);
    CHECK_EQ(res.moved.value(0).first, r + "/pkg/sub");
    CHECK_EQ(res.moved.value(0).second, r + "/dest/sub");

    // A move into its own folder with a new name is a rename.
    res = runJob(OpKind::Move, {r + "/pkg/mod_v2.py"}, r + "/pkg", "mod3.py");
    CHECK(QFileInfo::exists(r + "/pkg/mod3.py"));
    CHECK(!QFileInfo::exists(r + "/pkg/mod_v2.py"));
    CHECK_EQ(res.moved.value(0).second, r + "/pkg/mod3.py");

    // ... and without one, nothing at all.
    res = runJob(OpKind::Move, {r + "/pkg/mod3.py"}, r + "/pkg");
    CHECK(res.moved.isEmpty());
    CHECK(QFileInfo::exists(r + "/pkg/mod3.py"));

    // A folder into itself is refused.
    res = runJob(OpKind::Copy, {r + "/dest"}, r + "/dest/pkg");
    CHECK(!res.errors.isEmpty());
    CHECK(!QFileInfo::exists(r + "/dest/pkg/dest"));
}

TEST(fileops_conflicts) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a/x.py", "new");
    put(r + "/b/x.py", "old");

    JobResult res = runJob(OpKind::Copy, {r + "/a/x.py"}, r + "/b", {}, ConflictChoice::Skip);
    CHECK_EQ(slurp(r + "/b/x.py"), QByteArray("old"));
    CHECK(res.created.isEmpty());

    res = runJob(OpKind::Copy, {r + "/a/x.py"}, r + "/b", {}, ConflictChoice::KeepBoth);
    CHECK_EQ(res.created, QStringList{r + "/b/x (2).py"});
    CHECK_EQ(slurp(r + "/b/x (2).py"), QByteArray("new"));

    // A skipped move leaves its source, and is not reported as moved: an
    // open tab on it must not be renamed.
    res = runJob(OpKind::Move, {r + "/a/x.py"}, r + "/b", {}, ConflictChoice::Skip);
    CHECK(QFileInfo::exists(r + "/a/x.py"));
    CHECK(res.moved.isEmpty());

    res = runJob(OpKind::Move, {r + "/a/x.py"}, r + "/b", {}, ConflictChoice::Replace);
    CHECK_EQ(slurp(r + "/b/x.py"), QByteArray("new"));
    CHECK(!QFileInfo::exists(r + "/a/x.py"));
    CHECK_EQ(res.moved.size(), 1);
    // No temporary file left behind.
    CHECK_EQ(QDir(r + "/b").entryList(QDir::Files | QDir::Hidden).filter("part").size(), 0);
}

#ifndef Q_OS_WIN
TEST(fileops_symlinks_are_copied_as_links) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/src/real.py");
    QFile::link("real.py", r + "/src/link.py");  // relative, as a venv's are
    QDir().mkpath(r + "/dest");
    const JobResult res = runJob(OpKind::Copy, {r + "/src"}, r + "/dest");
    CHECK(res.errors.isEmpty());
    const QFileInfo l(r + "/dest/src/link.py");
    CHECK(l.isSymLink());
    // Still relative: it points into the copy, not back at the original.
    CHECK_EQ(l.symLinkTarget(), r + "/dest/src/real.py");
}
#endif

// --- the tree ---------------------------------------------------------------------

TEST(tree_selection_is_top_most_and_in_order) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py");
    put(r + "/z.py");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    tree->revealPath(r + "/pkg/mod.py");
    CHECK(waitFor([&] { return tree->itemForPath(r + "/pkg/mod.py") != nullptr; }));
    tree->itemForPath(r + "/z.py")->setSelected(true);
    tree->itemForPath(r + "/pkg/mod.py")->setSelected(true);
    tree->itemForPath(r + "/pkg")->setSelected(true);
    // mod.py rides along with pkg.
    CHECK_EQ(tree->selectedPaths(), (QStringList{r + "/pkg", r + "/z.py"}));
}

TEST(tree_copy_and_paste_through_the_system_clipboard) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py", "M");
    QDir().mkpath(r + "/other");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    CHECK(waitFor([&] { return tree->itemForPath(r + "/pkg") != nullptr; }));

    tree->revealPath(r + "/pkg/mod.py");
    CHECK(waitFor([&] { return tree->currentPath() == r + "/pkg/mod.py"; }));
    tree->copySelection(false);
    // What another application would see.
    const ClipboardFiles f = readClipboardData(QApplication::clipboard()->mimeData());
    CHECK_EQ(f.paths, QStringList{r + "/pkg/mod.py"});
    CHECK(!f.cut);
    CHECK(tree->canPaste());

    CHECK(tree->pasteTo(r + "/other") != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK_EQ(slurp(r + "/other/mod.py"), QByteArray("M"));
    CHECK(QFileInfo::exists(r + "/pkg/mod.py"));
    // A copy stays on the clipboard for another paste.
    CHECK(tree->canPaste());

    // With a new name.
    CHECK(tree->pasteTo(r + "/pkg", "mod_copy.py") != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK_EQ(slurp(r + "/pkg/mod_copy.py"), QByteArray("M"));
}

TEST(tree_cut_and_paste_moves_and_spends_the_cut) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py");
    QDir().mkpath(r + "/lib");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    CHECK(waitFor([&] { return tree->itemForPath(r + "/pkg") != nullptr; }));
    QList<QPair<QString, QString>> renamed;
    QObject::connect(tree.get(), &ProjectTree::pathRenamed,
                     [&](const QString &a, const QString &b) { renamed.append({a, b}); });

    tree->setCurrentItem(tree->itemForPath(r + "/pkg"));
    tree->copySelection(true);
    CHECK(isOurCut(QApplication::clipboard()->mimeData()));
    CHECK(tree->pasteTo(r + "/lib") != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK(QFileInfo::exists(r + "/lib/pkg/mod.py"));
    CHECK(!QFileInfo::exists(r + "/pkg"));
    CHECK_EQ(renamed.size(), 1);
    CHECK_EQ(renamed.value(0).second, r + "/lib/pkg");
    // Spent: a second paste would fail on every file.
    CHECK(!tree->canPaste());
}

TEST(tree_pastes_files_cut_in_a_file_manager) {
    QTemporaryDir t, outside;
    const QString r = rootOf(t);
    const QString o = rootOf(outside);
    put(o + "/notes.md", "N");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    auto *md = new QMimeData;
    md->setData("x-special/gnome-copied-files",
                "cut\n" + QUrl::fromLocalFile(o + "/notes.md").toEncoded());
    QApplication::clipboard()->setMimeData(md);
    CHECK(tree->canPaste());
    CHECK(tree->pasteTo(r) != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK_EQ(slurp(r + "/notes.md"), QByteArray("N"));
    CHECK(!QFileInfo::exists(o + "/notes.md"));
}

TEST(tree_never_moves_the_project_folder) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a.py");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    QApplication::clipboard()->clear();
    tree->setCurrentItem(tree->topLevelItem(0));
    tree->copySelection(true);  // the root alone: nothing to cut
    CHECK(!tree->canPaste());
    QString err;
    QObject::connect(tree.get(), &ProjectTree::errorOccurred, [&](const QString &m) { err = m; });
    QDir().mkpath(r + "/sub");
    CHECK(tree->transfer(OpKind::Move, {r}, r + "/sub") == nullptr);
    CHECK(!err.isEmpty());
}

TEST(tree_drops_move_inside_and_copy_from_outside) {
    QTemporaryDir t, outside;
    const QString r = rootOf(t);
    const QString o = rootOf(outside);
    put(r + "/a.py", "A");
    put(r + "/b.py", "B");
    QDir().mkpath(r + "/pkg");
    put(o + "/ext.py", "E");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    CHECK(waitFor([&] { return tree->itemForPath(r + "/pkg") != nullptr; }));

    // Inside the tree: a move, or a copy with the copy key.
    CHECK(tree->dropPaths({r + "/a.py"}, r + "/pkg", true, Qt::NoModifier) != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK(QFileInfo::exists(r + "/pkg/a.py"));
    CHECK(!QFileInfo::exists(r + "/a.py"));
#ifdef Q_OS_MACOS
    const Qt::KeyboardModifiers copyKey = Qt::AltModifier, moveKey = Qt::ControlModifier;
#else
    const Qt::KeyboardModifiers copyKey = Qt::ControlModifier, moveKey = Qt::ShiftModifier;
#endif
    CHECK(tree->dropPaths({r + "/b.py"}, r + "/pkg", true, copyKey) != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK(QFileInfo::exists(r + "/pkg/b.py"));
    CHECK(QFileInfo::exists(r + "/b.py"));

    // From a file manager: a copy, or a move with the move key.
    CHECK(tree->dropPaths({o + "/ext.py"}, r, false, Qt::NoModifier) != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK(QFileInfo::exists(r + "/ext.py"));
    CHECK(QFileInfo::exists(o + "/ext.py"));
    CHECK(tree->dropPaths({o + "/ext.py"}, r + "/pkg", false, moveKey) != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK(QFileInfo::exists(r + "/pkg/ext.py"));
    CHECK(!QFileInfo::exists(o + "/ext.py"));

    // Onto the folder it is already in, or into itself: nothing.
    CHECK(tree->dropPaths({r + "/pkg/a.py"}, r + "/pkg", true, Qt::NoModifier) == nullptr);
    CHECK(tree->dropPaths({r + "/pkg"}, r + "/pkg", true, Qt::NoModifier) == nullptr);
}

TEST(tree_drop_target_is_the_folder_under_the_cursor) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py");
    put(r + "/top.py");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    tree->resize(300, 400);
    tree->revealPath(r + "/pkg/mod.py");
    CHECK(waitFor([&] { return tree->itemForPath(r + "/pkg/mod.py") != nullptr; }));
    const auto at = [&](const QString &p) {
        return tree->visualItemRect(tree->itemForPath(p)).center();
    };
    CHECK_EQ(tree->dropDirAt(at(r + "/pkg")), r + "/pkg");
    CHECK_EQ(tree->dropDirAt(at(r + "/pkg/mod.py")), r + "/pkg");  // a file: its folder
    CHECK_EQ(tree->dropDirAt(at(r + "/top.py")), r);
    CHECK_EQ(tree->dropDirAt(QPoint(5, 390)), r);                   // below the rows
}

TEST(tree_context_menu_offers_cut_copy_paste) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a.py");
    put(r + "/b.py");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    CHECK(waitFor([&] { return tree->itemForPath(r + "/b.py") != nullptr; }));
    QApplication::clipboard()->clear();

    tree->setCurrentItem(tree->itemForPath(r + "/a.py"));
    std::unique_ptr<QMenu> m(tree->buildContextMenu(tree->itemForPath(r + "/a.py")));
    const auto act = [&](const char *n) { return m->findChild<QAction *>(n); };
    CHECK(act("treeCut") && act("treeCut")->isEnabled());
    CHECK(act("treeCopy") && act("treeCopy")->isEnabled());
    CHECK(act("treePaste") && !act("treePaste")->isEnabled());  // nothing on the clipboard
    CHECK(act("treeRename") != nullptr);

    // Two selected: the menu acts on both, and Rename goes.
    tree->itemForPath(r + "/b.py")->setSelected(true);
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/b.py")));
    CHECK(act("treeRename") == nullptr);
    CHECK_EQ(act("treeDelete")->text(), QString("Delete 2 Items"));
    act("treeCopy")->trigger();
    CHECK_EQ(readClipboardData(QApplication::clipboard()->mimeData()).paths,
             (QStringList{r + "/a.py", r + "/b.py"}));
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/b.py")));
    CHECK(act("treePaste") == nullptr);  // two items: no one folder to paste into
    tree->setCurrentItem(tree->itemForPath(r + "/b.py"));
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/b.py")));
    CHECK(act("treePaste") && act("treePaste")->isEnabled());

    // The root: no Cut.
    m.reset(tree->buildContextMenu(tree->topLevelItem(0)));
    CHECK(!act("treeCut")->isEnabled());
}

TEST(tree_keys_cut_copy_paste_with_the_focus_in_the_tree) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a.py");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    CHECK(waitFor([&] { return tree->itemForPath(r + "/a.py") != nullptr; }));
    QApplication::clipboard()->clear();
    tree->setCurrentItem(tree->itemForPath(r + "/a.py"));
    QAction *copy = tree->findChild<QAction *>("treeKeyCopy");
    CHECK(copy && copy->shortcut() == QKeySequence(QKeySequence::Copy));
    CHECK_EQ(copy->shortcutContext(), Qt::WidgetShortcut);
    copy->trigger();
    CHECK_EQ(readClipboardData(QApplication::clipboard()->mimeData()).paths, QStringList{r + "/a.py"});
    CHECK(tree->findChild<QAction *>("treeKeyCut") != nullptr);
    CHECK(tree->findChild<QAction *>("treeKeyPaste") != nullptr);
    CHECK(tree->findChild<QAction *>("treeKeyDelete") != nullptr);
    CHECK(tree->findChild<QAction *>("treeKeyRename") != nullptr);
}

TEST(tree_conflicts_go_to_the_handler) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a/x.py", "new");
    put(r + "/b/x.py", "old");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    int asked = 0;
    tree->setConflictHandler([&](const ConflictInfo &ci) {
        ++asked;
        CHECK_EQ(ci.target, r + "/b/x.py");
        return ConflictChoice::KeepBoth;
    });
    CHECK(tree->transfer(OpKind::Copy, {r + "/a/x.py"}, r + "/b") != nullptr);
    CHECK(waitIdle(tree.get()));
    CHECK_EQ(asked, 1);
    CHECK_EQ(slurp(r + "/b/x (2).py"), QByteArray("new"));
    CHECK_EQ(slurp(r + "/b/x.py"), QByteArray("old"));
}

TEST(tree_drop_events_from_a_file_manager_copy_into_the_folder) {
    QTemporaryDir t, outside;
    const QString r = rootOf(t);
    const QString o = rootOf(outside);
    QDir().mkpath(r + "/pkg");
    put(r + "/z.py");
    put(o + "/ext.py", "E");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    tree->resize(300, 400);
    CHECK(waitFor([&] { return tree->itemForPath(r + "/pkg") != nullptr; }));
    const QPoint pos = tree->visualItemRect(tree->itemForPath(r + "/pkg")).center();

    QMimeData md;
    md.setUrls({QUrl::fromLocalFile(o + "/ext.py")});
    QDragEnterEvent enter(pos, Qt::CopyAction | Qt::MoveAction, &md, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &enter);
    CHECK(enter.isAccepted());
    QDragMoveEvent move(pos, Qt::CopyAction | Qt::MoveAction, &md, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &move);
    CHECK(move.isAccepted());
    CHECK_EQ(move.dropAction(), Qt::CopyAction);
    // The target folder is shaded.
    CHECK(tree->itemForPath(r + "/pkg")->data(0, Qt::BackgroundRole).isValid());

    QDropEvent drop(QPointF(pos), Qt::CopyAction | Qt::MoveAction, &md, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &drop);
    CHECK(drop.isAccepted());
    // Reported back as a copy, so the file manager keeps its original.
    CHECK_EQ(drop.dropAction(), Qt::CopyAction);
    CHECK(!tree->itemForPath(r + "/pkg")->data(0, Qt::BackgroundRole).isValid());
    CHECK(waitIdle(tree.get()));
    CHECK_EQ(slurp(r + "/pkg/ext.py"), QByteArray("E"));
    CHECK(QFileInfo::exists(o + "/ext.py"));

    // Text that is not files is refused.
    QMimeData text;
    text.setText("hello");
    QDragEnterEvent no(pos, Qt::CopyAction, &text, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &no);
    CHECK(!no.isAccepted());
}

// --- the paste dialog -------------------------------------------------------------

TEST(paste_dialog_prefills_and_validates) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/helpers.py");
    QDir().mkpath(r + "/lib");

    // One item: its own name, the stem selected.
    PasteDialog d({r + "/pkg/helpers.py"}, r + "/lib", false);
    CHECK(d.nameEdit() != nullptr);
    CHECK_EQ(d.nameEdit()->text(), QString("helpers.py"));
    CHECK_EQ(d.nameEdit()->selectedText(), QString("helpers"));
    CHECK_EQ(d.destDir(), r + "/lib");
    CHECK(d.problem().isEmpty());

    // Onto itself: refused until renamed.
    d.dirEdit()->setText(QDir::toNativeSeparators(r + "/pkg"));
    CHECK(!d.problem().isEmpty());
    d.nameEdit()->setText("helpers_v2.py");
    CHECK(d.problem().isEmpty());
    CHECK_EQ(d.newName(), QString("helpers_v2.py"));

    d.nameEdit()->setText("a/b.py");
    CHECK(!d.problem().isEmpty());
    d.nameEdit()->setText("ok.py");
    d.dirEdit()->setText(r + "/nope");
    CHECK(!d.problem().isEmpty());

    // Several: no name field, just the folder.
    PasteDialog many({r + "/pkg/helpers.py", r + "/lib"}, r, true);
    CHECK(many.nameEdit() == nullptr);
    CHECK(many.newName().isEmpty());
    CHECK_EQ(many.windowTitle(), QString("Move"));
}

// --- the window -------------------------------------------------------------------

TEST(window_a_move_in_the_tree_carries_the_open_tab) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py");
    QDir().mkpath(r + "/lib");
    MainWindow w;
    CHECK(w.openProject(r));
    EditorWidget *ed = w.openPath(r + "/pkg/mod.py");
    CHECK(ed != nullptr);
    ProjectTree *tree = w.projectTree();
    CHECK(waitFor([&] { return tree->itemForPath(r + "/lib") != nullptr; }));
    CHECK(tree->dropPaths({r + "/pkg"}, r + "/lib", true, Qt::NoModifier) != nullptr);
    CHECK(waitIdle(tree));
    CHECK(w.editorForPath(r + "/lib/pkg/mod.py") == ed);
    CHECK(w.editorForPath(r + "/pkg/mod.py") == nullptr);
    CHECK_EQ(w.pathOf(ed), r + "/lib/pkg/mod.py");
    CHECK_EQ(w.findChild<QTabWidget *>()->count(), 1);
}

// --- edge cases: several selected, open files ----------------------------------

TEST(tree_menu_for_several_items_offers_only_what_applies_to_all) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a/x.py");
    put(r + "/b/y.py");
    put(r + "/run.py");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    CHECK(waitFor([&] { return tree->itemForPath(r + "/run.py") != nullptr; }));
    const auto sel = [&](const QStringList &ps) {
        tree->clearSelection();
        for (const QString &p : ps) tree->itemForPath(p)->setSelected(true);
    };
    std::unique_ptr<QMenu> m;
    const auto act = [&](const char *n) { return m->findChild<QAction *>(n); };

    // One file: everything, Rename included.
    sel({r + "/run.py"});
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/run.py")));
    for (const char *n : {"treeRun", "treeDebug", "treeOpen", "treeNewFile", "treeNewFolder",
                          "treeCut", "treeCopy", "treePaste", "treeRename", "treeDelete",
                          "treeCopyPath", "treeReveal"})
        CHECK(act(n) != nullptr);
    // One folder: Rename too, no Run.
    sel({r + "/a"});
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/a")));
    CHECK(act("treeRename") != nullptr);
    CHECK(act("treeRun") == nullptr);

    // Two folders: no one folder for New or Paste, nothing to run, nothing
    // to rename.
    sel({r + "/a", r + "/b"});
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/b")));
    for (const char *n : {"treeRun", "treeDebug", "treeOpen", "treeNewFile", "treeNewFolder",
                          "treePaste", "treeRename", "treeReveal"})
        CHECK(act(n) == nullptr);
    CHECK(act("treeCut") && act("treeCopy") && act("treeDelete") && act("treeCopyPath"));
    CHECK_EQ(act("treeDelete")->text(), QString("Delete 2 Items"));
    CHECK_EQ(act("treeCopyPath")->text(), QString("Copy Paths"));
    act("treeCopyPath")->trigger();
    CHECK_EQ(QApplication::clipboard()->text(),
             QDir::toNativeSeparators(r + "/a") + "\n" + QDir::toNativeSeparators(r + "/b"));

    // A folder and a file: Open opens the file.
    sel({r + "/a", r + "/run.py"});
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/a")));
    CHECK(act("treeOpen") && act("treeOpen")->text() == QString("Open"));
    QStringList opened;
    QObject::connect(tree.get(), &ProjectTree::fileOpenRequested, [&](const QString &p) { opened << p; });
    act("treeOpen")->trigger();
    CHECK_EQ(opened, QStringList{r + "/run.py"});

    // A right-click outside the selection is about that row alone.
    sel({r + "/a", r + "/b"});
    m.reset(tree->buildContextMenu(tree->itemForPath(r + "/run.py")));
    CHECK(act("treeRename") != nullptr);
}

TEST(tree_keys_refuse_rename_and_paste_with_several_selected) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/a.py");
    put(r + "/b.py");
    std::unique_ptr<ProjectTree> tree(treeOn(r));
    CHECK(waitFor([&] { return tree->itemForPath(r + "/b.py") != nullptr; }));
    tree->itemForPath(r + "/a.py")->setSelected(true);
    tree->itemForPath(r + "/b.py")->setSelected(true);
    QStringList said;
    QObject::connect(tree.get(), &ProjectTree::statusMessage, [&](const QString &m) { said << m; });
    tree->findChild<QAction *>("treeKeyRename")->trigger();  // would block on a dialog if not refused
    tree->findChild<QAction *>("treeKeyPaste")->trigger();
    CHECK_EQ(said.size(), 2);
}

TEST(window_rename_of_an_open_unsaved_file_keeps_the_edits) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/notes.txt", "saved\n");
    MainWindow w;
    CHECK(w.openProject(r));
    EditorWidget *ed = w.openPath(r + "/notes.txt");
    CHECK(ed != nullptr);
    CHECK(ed->mode() != QString("python"));
    ed->document()->insert({0, 0}, "x = 1\n");
    CHECK(ed->isModified());

    QString err;
    CHECK(!w.projectTree()->renamePath(r + "/notes.txt", "notes.py", &err).isEmpty());
    CHECK(w.editorForPath(r + "/notes.py") == ed);
    CHECK(ed->isModified());                          // the edits are still there
    CHECK_EQ(slurp(r + "/notes.py"), QByteArray("saved\n"));  // and not yet on disk
    CHECK_EQ(ed->mode(), QString("python"));         // highlighting follows the extension
    pump(300);
    CHECK(ed->isModified());                          // the watcher took the rename as no change

    // Save writes the new name, and nothing comes back under the old one.
    QAction *save = nullptr;
    for (QAction *a : w.findChildren<QAction *>())
        if (a->text() == QLatin1String("&Save")) save = a;
    CHECK(save != nullptr);
    save->trigger();
    CHECK_EQ(slurp(r + "/notes.py"), QByteArray("x = 1\nsaved\n"));
    CHECK(!QFileInfo::exists(r + "/notes.txt"));
}

TEST(window_a_move_of_an_open_unsaved_file_keeps_the_edits) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/mod.py", "a = 1\n");
    QDir().mkpath(r + "/lib");
    MainWindow w;
    CHECK(w.openProject(r));
    EditorWidget *ed = w.openPath(r + "/pkg/mod.py");
    ed->document()->insert({0, 0}, "# mine\n");
    ProjectTree *tree = w.projectTree();
    CHECK(tree->dropPaths({r + "/pkg/mod.py"}, r + "/lib", true, Qt::NoModifier) != nullptr);
    CHECK(waitIdle(tree));
    CHECK(w.editorForPath(r + "/lib/mod.py") == ed);
    CHECK(ed->isModified());
    CHECK(QString::fromStdString(ed->document()->text()).startsWith("# mine\n"));
}

#ifdef Q_OS_LINUX
TEST(window_delete_names_open_files_with_unsaved_changes) {
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/pkg/dirty.py");
    put(r + "/pkg/clean.py");
    MainWindow w;
    CHECK(w.openProject(r));
    EditorWidget *dirty = w.openPath(r + "/pkg/dirty.py");
    w.openPath(r + "/pkg/clean.py");
    dirty->document()->insert({0, 0}, "# unsaved\n");
    ProjectTree *tree = w.projectTree();

    // Cancelled: nothing happens.
    tree->setConfirmForTests([] { return false; });
    tree->trashSelectionForTests({r + "/pkg"});
    CHECK(tree->lastConfirmText().contains("unsaved"));
    CHECK(tree->lastConfirmText().contains("dirty.py"));
    CHECK(!tree->lastConfirmText().contains("clean.py"));
    CHECK(QFileInfo::exists(r + "/pkg/dirty.py"));
    CHECK(w.editorForPath(r + "/pkg/dirty.py") == dirty);

    // A clean file alone: no warning.
    tree->trashSelectionForTests({r + "/pkg/clean.py"});
    CHECK(!tree->lastConfirmText().contains("unsaved"));

    // Confirmed: gone, tabs closed.
    tree->setConfirmForTests([] { return true; });
    tree->trashSelectionForTests({r + "/pkg"});
    CHECK(!QFileInfo::exists(r + "/pkg"));
    CHECK(w.editorForPath(r + "/pkg/dirty.py") == nullptr);
    CHECK_EQ(w.findChild<QTabWidget *>()->count(), 0);
}
#endif

// PYBENCHIDE_SHOT=/tmp/shot, under Xvfb with QT_QPA_PLATFORM=xcb, writes
// /tmp/shot-tree-menu.png (two files selected, the context menu open) and
// /tmp/shot-paste-dialog.png (Paste of one file into its own folder).
TEST(fileops_screenshot) {
    const QString shot = qEnvironmentVariable("PYBENCHIDE_SHOT");
    if (shot.isEmpty() || QGuiApplication::platformName() != QLatin1String("xcb")) return;
    QTemporaryDir t;
    const QString r = rootOf(t);
    put(r + "/netdemo/inventory.py");
    put(r + "/netdemo/helpers.py");
    put(r + "/netdemo/collect.py");
    put(r + "/README.md");
    MainWindow w;
    w.resize(1100, 700);
    w.show();
    CHECK(w.openProject(r));
    ProjectTree *tree = w.projectTree();
    tree->revealPath(r + "/netdemo/inventory.py");
    CHECK(waitFor([&] { return tree->itemForPath(r + "/netdemo/inventory.py") != nullptr; }));
    tree->itemForPath(r + "/netdemo/helpers.py")->setSelected(true);
    tree->setFocus();
    pump(300);
    QTreeWidgetItem *it = tree->itemForPath(r + "/netdemo/helpers.py");
    const QPoint vp = tree->visualItemRect(it).center();
    std::unique_ptr<QMenu> m(tree->buildContextMenu(it));
    m->popup(tree->viewport()->mapToGlobal(vp));
    pump(500);
    QGuiApplication::primaryScreen()->grabWindow(0).save(shot + "-tree-menu.png");
    m->close();

    PasteDialog d({r + "/netdemo/helpers.py"}, r + "/netdemo", false, &w);
    d.show();
    pump(500);
    QGuiApplication::primaryScreen()->grabWindow(0).save(shot + "-paste-dialog.png");
    d.close();
}
