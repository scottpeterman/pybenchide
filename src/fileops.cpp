// core/src/fileop.cpp
// src/fileops.cpp -- see fileops.h for where each part comes from.
#include "fileops.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMetaMethod>
#include <QMimeData>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QtEndian>
#include <QSet>

#include <functional>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <climits>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef Q_OS_MACOS
#include <copyfile.h>
#endif


namespace fileops {

namespace {

// Case-insensitive on the two platforms whose default filesystems are. Used
// only for "is this the same place" questions, never to build a path.
constexpr Qt::CaseSensitivity kPathCase =
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    Qt::CaseInsensitive;
#else
    Qt::CaseSensitive;
#endif

qint64 nowMs() {
    static const QElapsedTimer t = [] {
        QElapsedTimer e;
        e.start();
        return e;
    }();
    return t.elapsed();
}

QString cleanAbs(const QString &p) {
    return QDir::cleanPath(QFileInfo(p).absoluteFilePath());
}

// Canonical when the path exists, so a symlinked or differently-cased route to
// the same directory compares equal. Falls back to the cleaned path.
QString canon(const QString &p) {
    const QString c = QFileInfo(p).canonicalFilePath();
    return c.isEmpty() ? cleanAbs(p) : c;
}

bool samePath(const QString &a, const QString &b) {
    return a.compare(b, kPathCase) == 0;
}

bool isInside(const QString &child, const QString &parent) {
    if (samePath(child, parent)) return true;
    const QString p = parent.endsWith(QLatin1Char('/')) ? parent : parent + QLatin1Char('/');
    return child.startsWith(p, kPathCase);
}

QString childPath(const QString &base, const QString &rel) {
    return rel.isEmpty() ? base : base + QLatin1Char('/') + rel;
}

// QFile::remove fails on a read-only file on Windows, and a copied tree full
// of read-only files is common there (anything that came off a CD or out of a
// source-control checkout). Clear the bit and try once more.
bool removeFile(const QString &path) {
    if (QFile::remove(path)) return true;
    const QFileInfo fi(path);
    if (!fi.isSymLink()) {
        QFile::setPermissions(path, fi.permissions() | QFileDevice::WriteOwner |
                                        QFileDevice::WriteUser);
    }
    return QFile::remove(path);
}

// For removing the SOURCE side of a delete or a move. A folder the owner has
// made read-only (Go's module cache is a whole tree of 0555 folders) refuses
// to give up its entries, even to its owner. Retry once with the parent made
// owner-writable. Never used on the destination side: a copy does not change
// the permissions of folders it did not create.
bool withWritableParent(const QString &path, bool (*op)(const QString &)) {
    if (op(path)) return true;
#ifdef Q_OS_WIN
    return false;
#else
    const QString parent = QFileInfo(path).absolutePath();
    const QFileInfo pfi(parent);
    if (pfi.permissions() & QFileDevice::WriteOwner) return false;  // not the cause
    if (!QFile::setPermissions(parent, pfi.permissions() | QFileDevice::WriteOwner))
        return false;
    return op(path);
#endif
}

bool removeDirOnly(const QString &path) { return QDir().rmdir(path); }
bool removeLinkOnly(const QString &path) {
#ifdef Q_OS_WIN
    return QDir().rmdir(path);  // a junction or directory symlink
#else
    return QFile::remove(path);
#endif
}

}  // namespace

namespace {

// The temporary name a file is written under. Normally ".~name.pybenchide-part";
// for a name already near the 255-byte limit that would be too long to
// create, so a short hash of the name stands in for it.
QString partName(const QString &fileName) {
    const QString p = QStringLiteral(".~%1.pybenchide-part").arg(fileName);
    if (QFile::encodeName(p).size() <= 255) return p;
    const QByteArray h =
        QCryptographicHash::hash(fileName.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    return QStringLiteral(".~%1.pybenchide-part").arg(QString::fromLatin1(h));
}

// A folder's own metadata, applied after everything inside it has been
// written: creating an entry moves a folder's mtime, and a 0555 folder takes
// no new entries. Only for folders this job created.
void copyDirMetadata(const QString &src, const QString &dst) {
#ifdef Q_OS_WIN
    Q_UNUSED(src);
    Q_UNUSED(dst);
#else
    struct stat st;
    const QByteArray s = QFile::encodeName(src);
    const QByteArray d = QFile::encodeName(dst);
    if (::stat(s.constData(), &st) != 0) return;
#ifdef Q_OS_MACOS
    // Finder tags and comments on folders are xattrs. Before the mode, while
    // the folder is still writable.
    copyfile(s.constData(), d.constData(), nullptr, COPYFILE_ACL | COPYFILE_XATTR);
#endif
    ::chmod(d.constData(), st.st_mode & 07777);
#ifdef Q_OS_MACOS
    const struct timespec ts[2] = {st.st_atimespec, st.st_mtimespec};
#else
    const struct timespec ts[2] = {st.st_atim, st.st_mtim};
#endif
    ::utimensat(AT_FDCWD, d.constData(), ts, 0);
#endif
}

#ifdef Q_OS_WIN
// A directory that is a reparse point is a symlink or a junction. Recursing
// into one copies or deletes whatever it points at, which for a junction like
// "Application Data" is a loop back into the profile.
bool isReparseDir(const QString &path) {
    const DWORD a = GetFileAttributesW(
        reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()));
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
           (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

// CopyFileExW honours MAX_PATH unless the path carries the \\?\ prefix, and
// deep trees on Windows pass 260 characters routinely. The prefix also turns
// off path normalisation, so it is only ever applied to an absolute, cleaned,
// backslashed path.
std::wstring longPath(const QString &path) {
    QString n = QDir::toNativeSeparators(cleanAbs(path));
    if (n.size() >= 240 && !n.startsWith(QLatin1String("\\\\?\\"))) {
        if (n.startsWith(QLatin1String("\\\\")))
            n = QLatin1String("\\\\?\\UNC\\") + n.mid(2);
        else
            n = QLatin1String("\\\\?\\") + n;
    }
    return n.toStdWString();
}

DWORD CALLBACK copyProgressThunk(LARGE_INTEGER, LARGE_INTEGER transferred, LARGE_INTEGER,
                                 LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE,
                                 LPVOID data) {
    auto *fn = static_cast<std::function<bool(qint64)> *>(data);
    return (*fn)(transferred.QuadPart) ? PROGRESS_CONTINUE : PROGRESS_CANCEL;
}
#endif

QString plural(int n, const char *one, const char *many) {
    return n == 1 ? QString::fromLatin1(one) : QString::fromLatin1(many).arg(n);
}

}  // namespace

FileJob::FileJob(OpKind kind, const QStringList &sources, const QString &dest,
                 QObject *parent)
    : QObject(parent), m_kind(kind), m_sources(sources), m_dest(dest) {}

QString FileJob::description() const {
    const QString what =
        m_sources.size() == 1
            ? QStringLiteral("\"%1\"").arg(QFileInfo(m_sources.first()).fileName())
            : plural(int(m_sources.size()), "1 item", "%1 items");
    QString to = QFileInfo(m_dest).fileName();
    if (to.isEmpty()) to = QDir::toNativeSeparators(m_dest);
    return m_kind == OpKind::Copy ? QStringLiteral("Copying %1 to %2").arg(what, to)
                                  : QStringLiteral("Moving %1 to %2").arg(what, to);
}

// --- control, any thread ----------------------------------------------------

void FileJob::cancel() {
    m_cancel.store(true);
    QMutexLocker l(&m_mutex);
    m_cond.wakeAll();
}

void FileJob::answerConflict(ConflictChoice choice, bool applyToAll) {
    QMutexLocker l(&m_mutex);
    m_answer = choice;
    m_applyAll = applyToAll;
    m_answered = true;
    m_cond.wakeAll();
}

// --- worker side ------------------------------------------------------------

bool FileJob::checkpoint() { return !m_cancel.load(); }

void FileJob::addError(const QString &path, const QString &msg) {
    m_result.errors.append({path, msg});
}

void FileJob::emitProgress(bool force) {
    // Throttled to ten a second. A tree of small files otherwise posts one
    // queued event per file, and a hundred thousand of them queued faster
    // than the UI drains them is a progress bar that finishes a minute after
    // the copy did.
    const qint64 t = nowMs();
    if (!force && m_lastEmitMs >= 0 && t - m_lastEmitMs < m_progressIntervalMs) return;
    m_lastEmitMs = t;
    emit progress(m_progress);
}

ConflictChoice FileJob::askConflict(const QString &src, const QString &dst) {
    if (m_sticky) return *m_sticky;
    static const QMetaMethod sig = QMetaMethod::fromSignal(&FileJob::conflict);
    if (!isSignalConnected(sig)) return m_defaultChoice;

    const QFileInfo s(src), d(dst);
    ConflictInfo ci;
    ci.source = src;
    ci.target = dst;
    ci.sourceSize = s.size();
    ci.targetSize = d.size();
    ci.sourceModified = s.lastModified();
    ci.targetModified = d.lastModified();

    {
        QMutexLocker l(&m_mutex);
        m_answered = false;
    }
    // Emitted with the mutex NOT held. A direct connection answers inside
    // this call, on this thread, and answerConflict() takes the same mutex.
    emit conflict(ci);

    QMutexLocker l(&m_mutex);
    while (!m_answered && !m_cancel.load()) m_cond.wait(&m_mutex, 200);
    if (m_cancel.load()) return ConflictChoice::Cancel;
    if (m_applyAll && m_answer != ConflictChoice::Cancel) m_sticky = m_answer;
    return m_answer;
}

void FileJob::run() {
    m_result = {};
    m_progress = {};
    m_sticky.reset();

    m_progress.phase = JobProgress::Scanning;
    emitProgress(true);
    if (scan()) {
        m_progress.phase = JobProgress::Working;
        emitProgress(true);
        runCopyOrMove();
    }

    m_result.cancelled = m_cancel.load();
    m_result.itemsDone = m_progress.itemsDone;
    m_progress.phase = JobProgress::Done;
    m_progress.current.clear();
    emitProgress(true);
}

// --- scan -------------------------------------------------------------------

bool FileJob::scan() {
    m_tops.clear();
    for (const QString &raw : m_sources) {
        if (m_cancel.load()) return false;
        const QString src = cleanAbs(raw);
        if (!pathExists(src)) {
            addError(src, QStringLiteral("The item no longer exists"));
            continue;
        }
        Top top;
        top.source = src;
        scanInto(top, src);
        m_progress.bytesTotal += top.bytes;
        m_tops.append(top);
    }
    return !m_cancel.load();
}

FileJob::Entry FileJob::classify(const QString &path, const QString &rel) const {
    Entry e;
    e.source = path;
    e.rel = rel;
#ifdef Q_OS_WIN
    const QFileInfo fi(path);
    // .lnk shortcuts are ordinary files on Windows and are copied as bytes.
    // Directory symlinks and junctions are the links that matter.
    e.isLink = fi.isDir() && isReparseDir(path);
    e.isDir = !e.isLink && fi.isDir();
    if (!e.isDir && !e.isLink) e.size = fi.size();
#else
    // lstat rather than QFileInfo: a FIFO has to be recognised as one. Opened
    // for reading, it blocks until something writes to it, which for a pipe
    // left in a tree is forever.
    struct stat st;
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0) {
        e.isSpecial = true;  // vanished since its folder was listed
        return e;
    }
    e.isLink = S_ISLNK(st.st_mode);
    e.isDir = S_ISDIR(st.st_mode);
    e.isSpecial = !e.isLink && !e.isDir && !S_ISREG(st.st_mode);
    if (S_ISREG(st.st_mode)) e.size = qint64(st.st_size);
#endif
    return e;
}

void FileJob::scanInto(Top &top, const QString &root) {
    // Iterative, depth-first, pre-order: a folder comes before its contents
    // and siblings stay in name order. Not recursive, because this runs on a
    // worker thread and macOS gives those 512 KB of stack.
    struct Pending {
        QString path;
        QString rel;
    };
    QList<Pending> stack{{root, QString()}};
    while (!stack.isEmpty()) {
        if (m_cancel.load()) return;
        const Pending p = stack.takeLast();
        const Entry e = classify(p.path, p.rel);
        ++m_progress.itemsTotal;
        top.entries.append(e);
        top.bytes += e.size;
        if (!e.isDir) continue;

        if (!QFileInfo(p.path).isReadable()) {
            addError(p.path, QStringLiteral("The folder could not be read"));
            continue;
        }
        const QStringList kids = QDir(p.path).entryList(
            QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
        for (qsizetype i = kids.size() - 1; i >= 0; --i) {
            const QString &k = kids.at(i);
            stack.append({p.path + QLatin1Char('/') + k,
                          p.rel.isEmpty() ? k : p.rel + QLatin1Char('/') + k});
        }
        emitProgress(false);
    }
}

// --- copy and move ----------------------------------------------------------

void FileJob::runCopyOrMove() {
    const QString destDir = cleanAbs(m_dest);
    if (!QFileInfo(destDir).isDir()) {
        addError(destDir, QStringLiteral("The destination folder does not exist"));
        return;
    }
    const QString destCanon = canon(destDir);

    for (const Top &top : m_tops) {
        if (!checkpoint()) return;
        const QFileInfo sfi(top.source);
        const bool topIsDir = !top.entries.isEmpty() && top.entries.first().isDir;
        const bool renamed = m_tops.size() == 1 && !m_targetName.isEmpty() &&
                             m_targetName != sfi.fileName();
        const QString name = renamed ? m_targetName : sfi.fileName();
        const bool sameDir = samePath(canon(sfi.absolutePath()), destCanon);
        const int topItems = int(top.entries.size());

        // Moving something into the folder it is already in: Explorer does
        // nothing and says nothing, and so does this.
        if (m_kind == OpKind::Move && sameDir && !renamed) {
            m_progress.itemsDone += topItems;
            skipBytes(top.bytes);
            continue;
        }
        if (topIsDir && isInside(destCanon, canon(top.source))) {
            addError(top.source,
                     QStringLiteral("The destination folder is inside the source folder"));
            m_progress.itemsDone += topItems;
            skipBytes(top.bytes);
            continue;
        }

        QString target = QDir(destDir).filePath(name);
        if (sameDir && m_kind == OpKind::Copy && !renamed)
            target = QDir(destDir).filePath(copyName(destDir, name, topIsDir));

        // A move on one volume is a rename, whatever the size of the tree.
        // QDir::rename and NOT QFile::rename: when the rename fails, QFile
        // falls back to copying the file's contents itself, synchronously, with
        // no progress and no cancel -- so a cross-volume move of a 20GB file
        // would freeze inside this call. QDir::rename just fails, and the copy
        // below does it properly.
        if (m_kind == OpKind::Move && !pathExists(target) &&
            QDir().rename(top.source, target)) {
            m_progress.itemsDone += topItems;
            skipBytes(top.bytes);
            m_result.created.append(target);
            m_result.moved.append({top.source, target});
            emitProgress(false);
            continue;
        }

        QStringList movedOk;
        if (!copyTop(top, target, m_kind == OpKind::Move ? &movedOk : nullptr)) return;

        if (m_kind == OpKind::Move) {
            // Only what was actually copied is removed. A skipped conflict
            // leaves its source where it was, and so does every folder above
            // it -- rmdir fails on a folder that is not empty, which is the
            // behaviour wanted, so its failure is not reported.
            for (const QString &f : movedOk) {
                if (!withWritableParent(f, &removeFile))
                    addError(f, QStringLiteral(
                                    "Copied, but the original could not be removed"));
            }
            for (qsizetype i = top.entries.size() - 1; i >= 0; --i) {
                const Entry &e = top.entries.at(i);
                if (e.isDir) withWritableParent(e.source, &removeDirOnly);
            }
            // Only when nothing was left behind (a skipped conflict leaves the
            // source and its folders in place): the window then treats it
            // as a rename and carries open tabs across.
            if (!pathExists(top.source)) m_result.moved.append({top.source, target});
        }
    }
}

bool FileJob::copyTop(const Top &top, const QString &target, QStringList *movedOk) {
    const bool existed = pathExists(target);
    QString topWritten;
    QString skipRel;   // a folder that could not be created; its contents are skipped
    bool skipAll = false;
    QList<QPair<QString, QString>> madeDirs;  // (source, destination), pre-order

    for (const Entry &e : top.entries) {
        if (!checkpoint()) return false;

        if (skipAll || (!skipRel.isEmpty() &&
                        e.rel.startsWith(skipRel + QLatin1Char('/')))) {
            ++m_progress.itemsDone;
            skipBytes(e.size);
            continue;
        }

        const QString dst = childPath(target, e.rel);
        m_progress.current = e.source;

        if (e.isDir) {
            const QFileInfo dfi(dst);
            bool ok = true;
            if (dfi.isSymLink() || (dfi.exists() && !dfi.isDir())) {
                addError(e.source,
                         QStringLiteral("A file with this name already exists in the destination"));
                ok = false;
            } else if (!dfi.exists()) {
                if (QDir().mkpath(dst)) {
                    madeDirs.append({e.source, dst});
                } else {
                    addError(e.source, QStringLiteral("The folder could not be created"));
                    ok = false;
                }
            }
            if (!ok) {
                if (e.rel.isEmpty())
                    skipAll = true;
                else
                    skipRel = e.rel;
            }
            if (ok && e.rel.isEmpty()) topWritten = dst;
            ++m_progress.itemsDone;
            emitProgress(false);
            continue;
        }

        if (e.isSpecial) {
            addError(e.source,
                     QStringLiteral("Skipped: pipes, sockets and devices are not copied"));
            ++m_progress.itemsDone;
            continue;
        }

        QString written;
        const FileOutcome o =
            e.isLink ? copyLink(e, dst, &written) : copyOneFile(e, dst, &written);
        if (o == FileOutcome::Cancelled) return false;
        if (o == FileOutcome::Done) {
            if (movedOk) movedOk->append(e.source);
            if (e.rel.isEmpty()) topWritten = written;
        }
        ++m_progress.itemsDone;
        emitProgress(false);
    }

    // Deepest first. Not on cancel: the next attempt merges into these
    // folders, and a cancelled job should stop rather than tidy up.
    for (qsizetype i = madeDirs.size() - 1; i >= 0; --i)
        copyDirMetadata(madeDirs.at(i).first, madeDirs.at(i).second);

    // "Created" means new in the destination: a merge into a folder that was
    // already there is not reported, a Keep-both rename of a top-level file is.
    if (!topWritten.isEmpty() && (!existed || topWritten != target))
        m_result.created.append(topWritten);
    return true;
}

FileJob::FileOutcome FileJob::copyOneFile(const Entry &e, const QString &target,
                                          QString *written) {
    QString dst = target;
    bool replace = false;

    if (pathExists(dst)) {
        const QFileInfo dfi(dst);
        if (dfi.isDir() && !dfi.isSymLink()) {
            addError(e.source,
                     QStringLiteral("A folder with this name already exists in the destination"));
            skipBytes(e.size);
            return FileOutcome::Failed;
        }
        if (samePath(canon(dst), canon(e.source))) {
            addError(e.source, QStringLiteral("The source and destination are the same file"));
            skipBytes(e.size);
            return FileOutcome::Failed;
        }
        switch (askConflict(e.source, dst)) {
        case ConflictChoice::Cancel:
            cancel();
            return FileOutcome::Cancelled;
        case ConflictChoice::Skip:
            skipBytes(e.size);
            return FileOutcome::Skipped;
        case ConflictChoice::KeepBoth: {
            const QString dir = dfi.absolutePath();
            dst = QDir(dir).filePath(keepBothName(dir, dfi.fileName(), false));
            break;
        }
        case ConflictChoice::Replace:
            replace = true;
            break;
        }
    }

    // Written beside the destination under a temporary name and renamed into
    // place at the end. A cancelled or failed copy then leaves nothing behind,
    // and Replace never destroys the existing file before the new one is
    // complete -- copying straight onto it would leave half of each.
    const QFileInfo dfi(dst);
    const QString tmp = QDir(dfi.absolutePath()).filePath(partName(dfi.fileName()));
    if (pathExists(tmp)) removeFile(tmp);

    const FileOutcome o = writeFile(e.source, tmp, e.size);
    if (o != FileOutcome::Done) {
        removeFile(tmp);
        return o;
    }
    if (replace && !removeFile(dst)) {
        removeFile(tmp);
        addError(dst, QStringLiteral("The existing file could not be replaced"));
        return FileOutcome::Failed;
    }
    if (!QDir().rename(tmp, dst)) {
        removeFile(tmp);
        addError(dst, QStringLiteral("The copy could not be renamed into place"));
        return FileOutcome::Failed;
    }
    if (written) *written = dst;
    return FileOutcome::Done;
}

FileJob::FileOutcome FileJob::writeFile(const QString &src, const QString &tmp, qint64 size) {
#ifdef Q_OS_WIN
    // CopyFileExW rather than a read/write loop. On a local disk the two are
    // close; on an SMB share they are not -- CopyFileEx asks the server to do
    // the copy itself when source and destination are on the same share, and
    // the loop drags every byte down to this machine and back up again. It also
    // carries the attributes, the timestamps and the alternate data streams,
    // which is where the Mark of the Web lives.
    //
    // NOT VERIFIED ON WINDOWS: written against the documented API.
    qint64 last = 0;
    std::function<bool(qint64)> onChunk = [&](qint64 transferred) {
        m_progress.bytesDone += transferred - last;
        last = transferred;
        emitProgress(false);
        // Blocks here while paused, inside CopyFileEx's own callback, which
        // is what pausing a CopyFileEx copy has to look like.
        return checkpoint();
    };
    BOOL cancelFlag = FALSE;
    const std::wstring s = longPath(src);
    const std::wstring d = longPath(tmp);
    if (!CopyFileExW(s.c_str(), d.c_str(), &copyProgressThunk, &onChunk, &cancelFlag,
                     COPY_FILE_FAIL_IF_EXISTS)) {
        const DWORD err = GetLastError();
        m_progress.bytesDone += size - last;
        if (err == ERROR_REQUEST_ABORTED || m_cancel.load()) return FileOutcome::Cancelled;
        addError(src, qt_error_string(int(err)));
        return FileOutcome::Failed;
    }
    m_progress.bytesDone += size - last;
    return FileOutcome::Done;
#else
    QFile in(src);
    if (!in.open(QIODevice::ReadOnly)) {
        addError(src, in.errorString());
        skipBytes(size);
        return FileOutcome::Failed;
    }
    QFile out(tmp);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        addError(src, QStringLiteral("Could not write to the destination: ") + out.errorString());
        skipBytes(size);
        return FileOutcome::Failed;
    }

    QByteArray buf;
    buf.resize(qsizetype(m_chunk));
    qint64 copied = 0;
    for (;;) {
        if (!checkpoint()) return FileOutcome::Cancelled;
        const qint64 n = in.read(buf.data(), m_chunk);
        if (n < 0) {
            addError(src, in.errorString());
            skipBytes(size - copied);
            return FileOutcome::Failed;
        }
        if (n == 0) break;
        if (out.write(buf.constData(), n) != n) {
            // Disk full lands here, and errorString() says so in the
            // platform's own words.
            addError(src, QStringLiteral("Write failed: ") + out.errorString());
            skipBytes(size - copied);
            return FileOutcome::Failed;
        }
        copied += n;
        m_progress.bytesDone += n;
        emitProgress(false);
    }
    // A file that grew or shrank while it was being copied: keep the running
    // total consistent with the scan's total rather than drifting past it.
    m_progress.bytesDone += size - copied;

    if (!out.flush()) {
        addError(src, QStringLiteral("Write failed: ") + out.errorString());
        return FileOutcome::Failed;
    }
#ifdef Q_OS_MACOS
    // Extended attributes and ACLs: Finder tags, the comment field, and
    // com.apple.quarantine. Dropping quarantine is not cosmetic -- an app
    // downloaded from the web and copied with a plain read/write loop loses
    // the flag that makes Gatekeeper check it on first launch.
    //
    // On the open descriptors, before the mode is set: a read-only source
    // would otherwise make the copy read-only first and its xattrs could not
    // be written. Not COPYFILE_STAT: that carries BSD flags too, and a
    // Finder-locked (uchg) temporary file cannot be renamed into place. Mode
    // and times are set below. Failure is not fatal: exFAT and most network
    // shares take no xattrs, and the data is already there.
    fcopyfile(in.handle(), out.handle(), nullptr, COPYFILE_ACL | COPYFILE_XATTR);
#endif
    // The mode bits themselves, from stat. QFile::permissions() mixes in the
    // *User flags, which say what this process may do rather than what the
    // mode is, and setPermissions() maps them back onto the owner bits -- so a
    // read-only file the process can write anyway (as root, or through its
    // group or an ACL) would come out writable. setuid/setgid are not carried
    // onto copies of files.
    {
        struct stat st;
        if (::fstat(in.handle(), &st) == 0) ::fchmod(out.handle(), st.st_mode & 0777);
    }
    // Set while the file is still open and after the last write; any write
    // after this would move the time again.
    out.setFileTime(QFileInfo(src).lastModified(), QFileDevice::FileModificationTime);
    // close() is where NFS and SMB report a write that failed on the server
    // (quota, disk full). A successful close clears the errors from the two
    // calls above, which are allowed to fail on filesystems without modes.
    out.close();
    if (out.error() != QFileDevice::NoError) {
        addError(src, QStringLiteral("Write failed: ") + out.errorString());
        return FileOutcome::Failed;
    }
    return FileOutcome::Done;
#endif
}

FileJob::FileOutcome FileJob::copyLink(const Entry &e, const QString &target,
                                       QString *written) {
#ifdef Q_OS_WIN
    Q_UNUSED(target);
    Q_UNUSED(written);
    addError(e.source, QStringLiteral("Skipped: folder links and junctions are not copied"));
    return FileOutcome::Failed;
#else
    // The link text as written, via readlink(2). QFile::symLinkTarget()
    // returns the RESOLVED absolute target, which turns every relative link in
    // a copied tree into an absolute one pointing back into the original.
    QByteArray text(PATH_MAX, '\0');
    const ssize_t n = ::readlink(QFile::encodeName(e.source).constData(), text.data(),
                                 size_t(text.size()) - 1);
    if (n < 0) {
        addError(e.source, QStringLiteral("The link could not be read"));
        return FileOutcome::Failed;
    }
    text.truncate(qsizetype(n));

    QString dst = target;
    if (pathExists(dst)) {
        const QFileInfo dfi(dst);
        if (dfi.isDir() && !dfi.isSymLink()) {
            addError(e.source,
                     QStringLiteral("A folder with this name already exists in the destination"));
            return FileOutcome::Failed;
        }
        switch (askConflict(e.source, dst)) {
        case ConflictChoice::Cancel:
            cancel();
            return FileOutcome::Cancelled;
        case ConflictChoice::Skip:
            return FileOutcome::Skipped;
        case ConflictChoice::KeepBoth: {
            const QString dir = dfi.absolutePath();
            dst = QDir(dir).filePath(keepBothName(dir, dfi.fileName(), false));
            break;
        }
        case ConflictChoice::Replace:
            if (!removeFile(dst)) {
                addError(dst, QStringLiteral("The existing file could not be replaced"));
                return FileOutcome::Failed;
            }
            break;
        }
    }
    if (::symlink(text.constData(), QFile::encodeName(dst).constData()) != 0) {
        addError(e.source, QStringLiteral("The link could not be created"));
        return FileOutcome::Failed;
    }
    if (written) *written = dst;
    return FileOutcome::Done;
#endif
}

// --- naming -----------------------------------------------------------------

NameParts splitName(const QString &fileName, bool isDir) {
    // Folders have no extension: "v1.2 - Copy", not "v1 - Copy.2".
    if (isDir) return {fileName, {}};
    const int dot = int(fileName.lastIndexOf(QLatin1Char('.')));
    if (dot <= 0) return {fileName, {}};  // no dot, or .env
    return {fileName.left(dot), fileName.mid(dot)};
}

bool pathExists(const QString &path) {
    const QFileInfo fi(path);
    return fi.exists() || fi.isSymLink();
}

QString copyName(const QString &dir, const QString &fileName, bool isDir) {
    const NameParts p = splitName(fileName, isDir);
    QString candidate = p.base + QStringLiteral(" - Copy") + p.ext;
    for (int n = 2; pathExists(QDir(dir).filePath(candidate)); ++n)
        candidate = p.base + QStringLiteral(" - Copy (%1)").arg(n) + p.ext;
    return candidate;
}

QString keepBothName(const QString &dir, const QString &fileName, bool isDir) {
    const NameParts p = splitName(fileName, isDir);
    QString candidate;
    int n = 2;
    do {
        candidate = p.base + QStringLiteral(" (%1)").arg(n++) + p.ext;
    } while (pathExists(QDir(dir).filePath(candidate)));
    return candidate;
}

bool isPointlessDrop(const QStringList &sources, const QString &destDir) {
    const auto clean = [](const QString &p) { return QDir::cleanPath(QDir::fromNativeSeparators(p)); };
    const QString d = clean(destDir);
    bool allAlreadyThere = true;
    for (const QString &raw : sources) {
        const QString s = clean(raw);
        if (d.compare(s, kPathCase) == 0 || d.startsWith(s + QLatin1Char('/'), kPathCase))
            return true;
        // path(), not absolutePath(): lexical, no file system, no cwd.
        if (clean(QFileInfo(s).path()).compare(d, kPathCase) != 0) allAlreadyThere = false;
    }
    return allAlreadyThere;
}

// --- clipboard --------------------------------------------------------------

namespace {

const QString kOurCut = QStringLiteral("application/x-pybenchide-cut");
const QString kAnyfileCut = QStringLiteral("application/x-anyfileqt-cut");
const QString kKdeCut = QStringLiteral("application/x-kde-cutselection");
const QString kGnome = QStringLiteral("x-special/gnome-copied-files");
const QString kWinEffect =
    QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\"");

// DROPEFFECT_COPY | DROPEFFECT_LINK is what Explorer writes for a copy;
// DROPEFFECT_MOVE alone is a cut.
constexpr quint32 kDropEffectCopy = 5;
constexpr quint32 kDropEffectMove = 2;

}  // namespace

QMimeData *makeClipboardData(const QStringList &paths, bool cut) {
    auto *md = new QMimeData;
    QList<QUrl> urls;
    QStringList native;
    QByteArray gnome = cut ? "cut" : "copy";
    for (const QString &p : paths) {
        const QUrl u = QUrl::fromLocalFile(p);
        urls.append(u);
        native.append(QDir::toNativeSeparators(p));
        gnome += '\n' + u.toEncoded();
    }
    md->setUrls(urls);
    md->setText(native.join(QLatin1Char('\n')));
    md->setData(kGnome, gnome);
    md->setData(kKdeCut, cut ? "1" : "0");
    md->setData(kOurCut, cut ? "1" : "0");

    QByteArray effect(4, '\0');
    qToLittleEndian<quint32>(cut ? kDropEffectMove : kDropEffectCopy, effect.data());
    md->setData(kWinEffect, effect);
    return md;
}

ClipboardFiles readClipboardData(const QMimeData *data) {
    ClipboardFiles out;
    if (!data) return out;

    QList<QUrl> urls = data->urls();
    QByteArray gnome;
    if (data->hasFormat(kGnome)) gnome = data->data(kGnome);

    // Nautilus on some versions offers only its own format.
    if (urls.isEmpty() && !gnome.isEmpty()) {
        const QList<QByteArray> lines = gnome.split('\n');
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const QByteArray l = lines.at(i).trimmed();
            if (!l.isEmpty()) urls.append(QUrl::fromEncoded(l));
        }
    }
    for (const QUrl &u : urls)
        if (u.isLocalFile()) out.paths.append(QDir::cleanPath(u.toLocalFile()));

    if (data->hasFormat(kOurCut)) {
        out.cut = data->data(kOurCut) == "1";
    } else if (data->hasFormat(kAnyfileCut)) {
        out.cut = data->data(kAnyfileCut) == "1";
    } else if (data->hasFormat(kKdeCut)) {
        out.cut = data->data(kKdeCut) == "1";
    } else if (!gnome.isEmpty()) {
        out.cut = gnome.startsWith("cut\n") || gnome == "cut";
    } else if (data->hasFormat(kWinEffect)) {
        const QByteArray e = data->data(kWinEffect);
        if (e.size() >= 4) out.cut = qFromLittleEndian<quint32>(e.constData()) == kDropEffectMove;
    }
    return out;
}

bool isOurCut(const QMimeData *data) {
    if (!data) return false;
    return (data->hasFormat(kOurCut) && data->data(kOurCut) == "1") ||
           (data->hasFormat(kAnyfileCut) && data->data(kAnyfileCut) == "1");
}

// --- queue ------------------------------------------------------------------

OperationQueue::OperationQueue(QObject *parent) : QObject(parent) {
    qRegisterMetaType<fileops::JobProgress>();
    qRegisterMetaType<fileops::ConflictInfo>();
    qRegisterMetaType<fileops::JobResult>();
}

OperationQueue::~OperationQueue() {
    m_shuttingDown = true;
    cancelAll();
    if (m_thread) {
        m_thread->wait();
        delete m_thread;
        m_thread = nullptr;
    }
    delete m_current;
    qDeleteAll(m_waiting);
}

FileJob *OperationQueue::enqueue(OpKind kind, const QStringList &sources, const QString &dest,
                                 const QString &targetName) {
    auto *job = new FileJob(kind, sources, dest, this);
    job->setTargetName(targetName);
    m_waiting.append(job);
    // Queued, so the caller's connect() after this call lands first.
    if (!m_current) QTimer::singleShot(0, this, &OperationQueue::startNext);
    return job;
}

void OperationQueue::cancelAll() {
    for (FileJob *j : m_waiting) j->cancel();
    if (m_current) m_current->cancel();
}

void OperationQueue::startNext() {
    if (m_current || m_shuttingDown) return;
    if (m_waiting.isEmpty()) {
        emit idle();
        return;
    }
    m_current = m_waiting.takeFirst();
    FileJob *job = m_current;
    m_thread = QThread::create([job] { job->run(); });
    m_thread->setObjectName(QStringLiteral("pybenchide-fileop"));
    // QThread::finished, not a signal from the job: emitted after run() has
    // returned, so deleting the job in response is safe.
    connect(m_thread, &QThread::finished, this, &OperationQueue::onThreadFinished);
    emit jobStarted(job);
    m_thread->start();
}

void OperationQueue::onThreadFinished() {
    FileJob *job = m_current;
    m_current = nullptr;
    if (m_thread) {
        m_thread->deleteLater();
        m_thread = nullptr;
    }
    if (job) {
        emit jobFinished(job, job->result());
        job->deleteLater();
    }
    startNext();
}

}  // namespace fileops
