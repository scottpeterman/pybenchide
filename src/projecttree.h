// src/projecttree.h
//
// The Project tool window: the project folder's files and folders, folders
// first, in natural order, with an exclusion list from project.json.
//
// ADAPTED FROM anyfileqt's app/navpane.{h,cpp} (same author, GPLv3), copied
// rather than linked because anyfileqt is an application, not a library. What
// is kept is the hard part:
//
//   - Listing off the UI thread, in two passes: the names at once, then one
//     level of look-ahead so a folder with nothing visible in it loses its
//     arrow. A slow folder (a network mount, a macOS privacy prompt) shows one
//     "Loading..." row instead of freezing the window.
//   - Results delivered through the application object and a QPointer, so a
//     listing that finishes after the tree is gone does nothing.
//   - Expanded folders watched with QFileSystemWatcher, and changes merged
//     into the existing rows without collapsing anything.
//   - revealPath(): expand down to a path and select it. The window calls it
//     whenever the active tab changes, as PyCharm's "Always Select Opened
//     File" does.
//
// What changed: files as well as folders; one root, the project, instead of
// Quick access and volumes; an exclusion list; hidden files shown (a project's
// .env or .gitignore is worth seeing) with the exclusions doing the hiding;
// a context menu for opening, debugging and file operations.
//
// Cut, copy, paste and drag and drop (Ctrl+X/C/V, Delete and F2 with the
// focus in the tree) go through fileops, which is anyfileqt's copy/move
// engine and clipboard formats: off the UI thread, Replace / Skip / Keep both
// on a conflict, and the system clipboard both ways, so files copied in the
// desktop's file manager paste here and the reverse. Drag and drop:
//
//   inside the tree      move; Ctrl (Option on a Mac) copies
//   from outside         copy; Shift (Command on a Mac) moves
//   out of the tree      always offered as a copy, so a file manager never
//                        deletes the original behind the window's back
//
// A move that relocates something is reported through pathRenamed(), the
// same signal Rename uses, so open tabs, breakpoints and run configurations
// follow it.
#pragma once

#include <QSet>
#include <QStringList>
#include <QTreeWidget>
#include <QVector>

#include <functional>

#include "fileops.h"

class QFileSystemWatcher;

class ProjectTree : public QTreeWidget {
    Q_OBJECT
public:
    explicit ProjectTree(QWidget *parent = nullptr);

    // Shows `root` with `exclude` (names or wildcards, matched against each
    // entry's name). Folders in `expanded` are opened again as they are
    // listed. An empty root clears the tree.
    void setRoot(const QString &root, const QStringList &exclude = {},
                 const QStringList &expanded = {});
    QString root() const { return m_root; }

    // Expands down to path and selects it; asynchronous when folders on the
    // way are not listed yet. A path outside the project, or excluded, clears
    // the selection.
    void revealPath(const QString &path);

    // Folders currently open, root excluded. For workspace.json.
    QStringList expandedPaths() const;

    // File operations. Each returns the new path, or an empty string with the
    // reason in *error. The tree refreshes the folder involved.
    QString createFile(const QString &dir, const QString &name, QString *error = nullptr);
    QString createFolder(const QString &dir, const QString &name, QString *error = nullptr);
    QString renamePath(const QString &path, const QString &newName, QString *error = nullptr);
    bool trashPath(const QString &path, QString *error = nullptr);

    static bool isPython(const QString &path);

    // The selected paths in tree order, top-most only: a file inside a
    // selected folder is left out, since the folder carries it.
    QStringList selectedPaths() const;
    // Puts the selection on the system clipboard as files.
    void copySelection(bool cut);
    bool canPaste() const;
    // Paste, as Ctrl+V and the menu do it: PasteDialog first (new name for
    // one item, prefilled with its own; the destination folder), then
    // pasteTo(). dir empty means the folder of the current item (the item
    // itself when it is a folder), or the root.
    void paste(const QString &dir = QString());
    // The clipboard's files into dir, without the dialog; newName for a
    // single item only. Null when there is nothing to paste.
    fileops::FileJob *pasteTo(const QString &dir, const QString &newName = QString());
    // A copy beside the original, named as the file manager would ("x - Copy.py"),
    // selected when it is done. Null for the root.
    fileops::FileJob *duplicatePath(const QString &path);
    // Queues a copy or move into destDir. Null when it would do nothing
    // (isPointlessDrop) or there is no project.
    fileops::FileJob *transfer(fileops::OpKind kind, const QStringList &sources,
                               const QString &destDir, const QString &newName = QString());
    // A drop of paths onto dir: internal is a drag that started in this tree.
    // The modifiers decide copy or move, as described at the top.
    fileops::FileJob *dropPaths(const QStringList &paths, const QString &dir, bool internal,
                                Qt::KeyboardModifiers mods);
    // Where a drop at pos (viewport coordinates) lands: a folder, the folder
    // of a file, or the root below the last row.
    QString dropDirAt(const QPoint &pos) const;
    bool isTransferring() const { return m_queue->isBusy(); }
    // Which of paths (or files under them) are open with unsaved changes.
    // The window answers; Delete names them in its confirmation.
    // Whether Open hands the file to another program: the menu then has Open in
    // Editor too.
    void setOpensElsewhere(std::function<bool(const QString &path)> f) {
        m_opensElsewhere = std::move(f);
    }
    // Adds what else a file can be opened in: plugins that say they can.
    void setOpenIn(std::function<void(QMenu *menu, const QString &path)> f) { m_openIn = std::move(f); }
    void setUnsavedQuery(std::function<QStringList(const QStringList &)> query) {
        m_unsavedQuery = std::move(query);
    }
    // Delete's confirmation without the dialog, and the text it would show.
    // For the tests.
    void setConfirmForTests(std::function<bool()> answer) { m_confirmForTests = std::move(answer); }
    QString lastConfirmText() const { return m_lastConfirmText; }
    void trashSelectionForTests(const QStringList &paths) { askTrash(paths); }
    // Answers conflicts instead of the dialog. For the tests.
    void setConflictHandler(
        std::function<fileops::ConflictChoice(const fileops::ConflictInfo &)> handler) {
        m_conflictHandler = std::move(handler);
    }

    // For the tests.
    QString currentPath() const;
    QTreeWidgetItem *itemForPath(const QString &path) const;
    QStringList childNames(QTreeWidgetItem *item) const;
    bool isIdle() const { return m_inFlight.isEmpty(); }
    // Stalls every look-ahead pass, as a pending macOS privacy prompt does.
    static void setLookAheadDelayForTests(int ms);
    // The context menu that a right-click on item would show, not executed.
    QMenu *buildContextMenu(QTreeWidgetItem *item);

signals:
    void fileOpenRequested(const QString &path);
    void editorRequested(const QString &path);  // here, whatever is set for its kind
    void debugRequested(const QString &path);
    void runRequested(const QString &path);
    void pathRenamed(const QString &from, const QString &to);
    void pathRemoved(const QString &path);
    void errorOccurred(const QString &message);
    void transferFinished(const fileops::JobResult &result);
    // Progress and completion of a copy or move, for the status bar.
    void statusMessage(const QString &message);

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    void startDrag(Qt::DropActions supportedActions) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct Entry {
        QString name;
        bool dir = false;
        bool hasKids = true;  // folders: until the look-ahead says otherwise
    };
    struct Listing {
        QString path;
        bool ok = false;
        bool complete = false;  // false: names only, folders not looked into yet
        QVector<Entry> entries;
    };
    static Listing list(const QString &path, const QStringList &exclude);
    static void lookAhead(Listing &l, const QStringList &exclude);

    QTreeWidgetItem *makeItem(const QString &path, const QString &name, bool dir, bool hasKids);
    void onExpanded(QTreeWidgetItem *item);
    void onCollapsed(QTreeWidgetItem *item);
    void load(QTreeWidgetItem *item);
    void refresh(const QString &dir);
    void applyListing(const Listing &l);
    void merge(QTreeWidgetItem *item, const Listing &l);
    void continueReveal();
    void syncWatches();
    QString targetDir(QTreeWidgetItem *item) const;
    void askNewFile(const QString &dir);
    void askNewFolder(const QString &dir);
    void askRename(const QString &path);
    void askTrash(const QStringList &paths);
    void setDropHighlight(const QString &dir);
    void onJobFinished(fileops::FileJob *job, const fileops::JobResult &result);
    void onConflict(fileops::FileJob *job, const fileops::ConflictInfo &info);

    QString m_root;
    QStringList m_exclude;
    QSet<QString> m_restoreExpanded;  // from workspace.json, opened as they appear
    QFileSystemWatcher *m_watcher = nullptr;
    bool m_syncing = false;           // selection changes made by revealPath()
    QString m_revealTarget;
    QSet<QString> m_inFlight;         // paths being listed
    QSet<QString> m_reloadAgain;      // changed again while being listed
    fileops::OperationQueue *m_queue = nullptr;
    QString m_dropHighlight;          // the folder shaded under a drag
    QSet<fileops::FileJob *> m_cutJobs;  // pastes of a cut: clear the clipboard after
    std::function<fileops::ConflictChoice(const fileops::ConflictInfo &)> m_conflictHandler;
    std::function<QStringList(const QStringList &)> m_unsavedQuery;
    std::function<bool()> m_confirmForTests;
    QString m_lastConfirmText;
    std::function<bool(const QString &)> m_opensElsewhere;
    std::function<void(QMenu *, const QString &)> m_openIn;
};
