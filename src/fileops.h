// src/fileops.h
//
// Copy and move of files and folders for the project tree, plus the system
// clipboard formats that let a cut or copy here paste in the desktop's file
// manager and the reverse.
//
// ADAPTED FROM anyfileqt (same author, GPLv3), copied rather than linked
// because anyfile::core also carries the archive engine and libarchive:
//
//   core/src/fileop.cpp          FileJob, cut down to Copy and Move. Trash
//                                stays in ProjectTree (one QFile::moveToTrash
//                                per item); Delete, Compress and Extract
//                                are not offered here.
//   core/src/operationqueue.cpp  OperationQueue, unchanged.
//   core/src/clipboard.cpp       makeClipboardData / readClipboardData. The
//                                application's own cut marker is renamed, and
//                                anyfileqt's is read too, so a cut in one
//                                pastes as a move in the other.
//   core/src/naming.cpp          splitName, pathExists, copyName, keepBothName.
//   app/dropaction.cpp           isPointlessDrop.
//
// What a job does, unchanged from anyfileqt: it runs on its own worker thread;
// a move on one volume is a rename; anything else is copied under a temporary
// name beside the target and renamed into place, so a cancelled or failed
// copy leaves nothing half-written and Replace never destroys the existing
// file before the new one is complete; symlinks are copied as links with
// their text as written; pipes and sockets are reported, never opened; a
// conflict asks through conflict() and the worker waits on a condition
// variable that cancel() always wakes.
//
// Added here: JobResult::moved, the (from, to) of every top-level item a move
// actually relocated, so the window can carry open tabs, breakpoints and run
// configurations across with the existing rename handling.
#pragma once

#include <QDateTime>
#include <QList>
#include <QMetaType>
#include <QMutex>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QWaitCondition>

#include <atomic>
#include <optional>

class QMimeData;
class QThread;

namespace fileops {

// --- naming -----------------------------------------------------------------

struct NameParts {
    QString base;
    QString ext;  // including the dot, or empty
};

// Split at the last dot; a folder or a leading-dot-only name (.env) has no
// extension.
NameParts splitName(const QString &fileName, bool isDir);

// True for a path that exists OR is a dangling symlink. QFileInfo::exists()
// follows links, so it says false for a broken one.
bool pathExists(const QString &path);

// "<base> - Copy<ext>", then "<base> - Copy (2)<ext>", ... -- the first that
// does not exist in dir. A paste into the folder the files came from.
QString copyName(const QString &dir, const QString &fileName, bool isDir);

// "<base> (2)<ext>", "<base> (3)<ext>", ... -- Keep both on a conflict.
QString keepBothName(const QString &dir, const QString &fileName, bool isDir);

// True when moving or copying sources into destDir by a drop would do
// nothing or make no sense: every source is already in destDir, or destDir is
// one of the sources or inside one.
bool isPointlessDrop(const QStringList &sources, const QString &destDir);

// --- clipboard --------------------------------------------------------------
//
//   every platform   text/uri-list (the files), text/plain (their paths)
//   Windows          "Preferred DropEffect": 2 for a cut, 5 for a copy
//   KDE / Dolphin    application/x-kde-cutselection: "1" for a cut
//   GNOME / Nautilus x-special/gnome-copied-files: "cut\n<url>..." or "copy\n..."
//   macOS            Finder has no cut. A cut here pastes as a move here and
//                    as a copy in Finder.
// All are written on every platform. The Windows format is NOT VERIFIED ON
// WINDOWS (carried over from anyfileqt, where it is not verified either).

struct ClipboardFiles {
    QStringList paths;  // absolute, local files only
    bool cut = false;
};

// The caller owns the result; QClipboard::setMimeData takes ownership.
QMimeData *makeClipboardData(const QStringList &paths, bool cut);
ClipboardFiles readClipboardData(const QMimeData *data);
// A cut written by this application (or anyfileqt). After the move completes
// the clipboard is cleared if it still holds that cut, as Explorer does.
bool isOurCut(const QMimeData *data);

// --- jobs -------------------------------------------------------------------

enum class OpKind { Copy, Move };
enum class ConflictChoice { Replace, Skip, KeepBoth, Cancel };

struct ConflictInfo {
    QString source;
    QString target;
    qint64 sourceSize = 0;
    qint64 targetSize = 0;
    QDateTime sourceModified;
    QDateTime targetModified;
};

struct JobProgress {
    enum Phase { Scanning, Working, Done } phase = Scanning;
    qint64 bytesDone = 0;
    qint64 bytesTotal = 0;
    int itemsDone = 0;
    int itemsTotal = 0;
    QString current;  // the file being worked on, absolute path
};

struct JobError {
    QString path;
    QString message;
};

struct JobResult {
    bool cancelled = false;
    int itemsDone = 0;
    QList<JobError> errors;
    QStringList created;                   // top-level paths created in the destination
    QList<QPair<QString, QString>> moved;  // Move: (source, target) of each item now gone from its source
};

class FileJob : public QObject {
    Q_OBJECT
public:
    // dest is the destination DIRECTORY.
    FileJob(OpKind kind, const QStringList &sources, const QString &dest,
            QObject *parent = nullptr);

    OpKind kind() const { return m_kind; }
    const QStringList &sources() const { return m_sources; }
    const QString &destination() const { return m_dest; }
    QString description() const;

    // Blocking. Call it once.
    void run();
    const JobResult &result() const { return m_result; }

    void cancel();
    bool isCancelled() const { return m_cancel.load(); }

    // One source only: the name it gets in the destination, instead of its
    // own. Paste's "New name". A move into its own folder under a new name is
    // a rename.
    void setTargetName(const QString &name) { m_targetName = name; }
    const QString &targetName() const { return m_targetName; }

    void answerConflict(ConflictChoice choice, bool applyToAll);
    // What a conflict gets when nothing is connected to conflict().
    void setDefaultConflictChoice(ConflictChoice choice) { m_defaultChoice = choice; }

    // For the tests: a small read buffer, and every chunk reported.
    void setChunkSize(qint64 bytes) { m_chunk = bytes; }
    void setProgressInterval(int ms) { m_progressIntervalMs = ms; }

signals:
    void progress(const fileops::JobProgress &p);
    void conflict(const fileops::ConflictInfo &info);

private:
    struct Entry {
        QString source;   // absolute
        QString rel;      // relative to the top item, '/'-separated; empty for the top
        bool isDir = false;
        bool isLink = false;
        bool isSpecial = false;  // a pipe, socket or device: reported, never opened
        qint64 size = 0;
    };
    struct Top {
        QString source;
        QList<Entry> entries;  // pre-order: a directory comes before its contents
        qint64 bytes = 0;
    };

    bool scan();
    void scanInto(Top &top, const QString &root);
    Entry classify(const QString &path, const QString &rel) const;
    void runCopyOrMove();

    bool copyTop(const Top &top, const QString &target, QStringList *movedOk);
    enum class FileOutcome { Done, Skipped, Failed, Cancelled };
    FileOutcome copyOneFile(const Entry &e, const QString &target, QString *written);
    FileOutcome writeFile(const QString &src, const QString &tmp, qint64 size);
    FileOutcome copyLink(const Entry &e, const QString &target, QString *written);
    ConflictChoice askConflict(const QString &src, const QString &dst);

    bool checkpoint();
    void addError(const QString &path, const QString &msg);
    void emitProgress(bool force);
    void skipBytes(qint64 n) { m_progress.bytesDone += n; }

    OpKind m_kind;
    QStringList m_sources;
    QString m_dest;
    QString m_targetName;
    QList<Top> m_tops;
    JobResult m_result;
    JobProgress m_progress;
    qint64 m_chunk = 1 << 20;
    qint64 m_lastEmitMs = -1;
    int m_progressIntervalMs = 100;

    std::atomic<bool> m_cancel{false};
    QMutex m_mutex;
    QWaitCondition m_cond;
    bool m_answered = false;
    ConflictChoice m_answer = ConflictChoice::Skip;
    bool m_applyAll = false;
    std::optional<ConflictChoice> m_sticky;
    ConflictChoice m_defaultChoice = ConflictChoice::Skip;
};

// Runs FileJobs one at a time, each on its own worker thread, in the order
// they were queued. Lives in the UI thread. A job is deleted (deleteLater)
// after jobFinished() has been emitted for it. Destroying the queue cancels
// everything and waits for the running worker; that cannot deadlock, since
// the conflict wait wakes on cancel().
class OperationQueue : public QObject {
    Q_OBJECT
public:
    explicit OperationQueue(QObject *parent = nullptr);
    ~OperationQueue() override;

    // Returns the job, already queued. It starts on the next turn of the
    // event loop at the earliest, so connecting right after cannot miss a
    // signal.
    FileJob *enqueue(OpKind kind, const QStringList &sources, const QString &dest,
                     const QString &targetName = QString());

    FileJob *current() const { return m_current; }
    bool isBusy() const { return m_current || !m_waiting.isEmpty(); }
    void cancelAll();

signals:
    void jobStarted(fileops::FileJob *job);
    void jobFinished(fileops::FileJob *job, const fileops::JobResult &result);
    void idle();

private:
    void startNext();
    void onThreadFinished();

    QList<FileJob *> m_waiting;
    FileJob *m_current = nullptr;
    QThread *m_thread = nullptr;
    bool m_shuttingDown = false;
};

}  // namespace fileops

Q_DECLARE_METATYPE(fileops::JobProgress)
Q_DECLARE_METATYPE(fileops::ConflictInfo)
Q_DECLARE_METATYPE(fileops::JobResult)
