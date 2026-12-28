// src/fsutil.h
//
// Two helpers taken from anyfileqt (same author, GPLv3):
// naturalCompare() from core/src/naming.cpp and revealInFileManager() from
// app/platform/platform.cpp. NameFilter and the binary check are this
// repo's, shared by the project tree and Find in Files.
#pragma once

#include <QByteArray>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>

namespace fsutil {

// Explorer's ordering (StrCmpLogicalW): runs of digits compare as numbers, so
// file2 sorts before file10; everything else compares case-insensitively and
// locale-aware. <0, 0, >0 like strcmp. Not QCollator numeric mode, which the
// C locale (LANG unset: tests, services) silently ignores.
int naturalCompare(const QString &a, const QString &b);

// Shows path selected in Finder, Explorer, or the desktop's file manager.
bool revealInFileManager(const QString &path);
QString fileManagerName();  // "Finder", "Explorer", "Files"
// Opens path as a double-click in the file manager would: LaunchServices,
// ShellExecute or xdg-open. False if that could not be started.
bool openWithSystem(const QString &path);

// Starts `command` with path as its last argument, or in place of {file} where
// that is written. Quoted as run parameters are; no shell sees it. On a Mac an
// .app is opened with `open -a`. False, with why, if it could not be started.
bool openWithCommand(const QString &command, const QString &path, QString *error = nullptr);

// How paths and names compare on this platform: case-insensitive on macOS
// and Windows, sensitive elsewhere.
constexpr Qt::CaseSensitivity kPathCase =
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    Qt::CaseInsensitive;
#else
    Qt::CaseSensitive;
#endif

// project.json's exclusion list: names compared exactly, anything with a
// wildcard in it as a glob, matched against one file or folder name. Build it
// on the thread that uses it; QRegularExpression is not to be shared.
class NameFilter {
public:
    explicit NameFilter(const QStringList &patterns);
    bool matches(const QString &name) const;
    bool isEmpty() const { return exact_.isEmpty() && globs_.isEmpty(); }

private:
    QStringList exact_;
    QVector<QRegularExpression> globs_;
};

// Writes `bytes` to `path` through QSaveFile (a temporary file renamed over
// the old one), so a reader never sees half a file. On Windows that rename
// is refused while another process has the file open -- Defender or the
// search indexer looking at a file just written -- so a failed attempt is
// retried a few times over about three quarters of a second before giving
// up. False, with the reason, if it still fails.
bool saveFileAtomically(const QString &path, const QByteArray &bytes, QString *error = nullptr);

// How much of a file the binary check reads.
constexpr int kBinarySniffBytes = 8192;
// A NUL in the first kBinarySniffBytes: what both PyCharm and VS Code use to
// call a file binary. UTF-16 text fails it too, as it does there.
bool looksBinary(const QByteArray &head);
// The file at path is binary: by its extension for the kinds that can go
// 8 KB without a NUL (a PDF) or be empty, otherwise by its first bytes.
bool isBinaryFile(const QString &path);

// A file here, by its full path. A Windows share is another machine, which
// only looking at would send the user's name to.
bool isLocalFilePath(const QString &path);
// Opening it with the system runs it: .exe, .bat, .app and so on.
bool isProgram(const QString &path);

// Every file under root, folders first and naturally sorted, as the tree
// lists them. Left out: names `exclude` matches, symlinked folders, and any
// folder with a pyvenv.cfg, whatever its name. `only` keeps just the names it
// matches, unless it is empty. For a worker thread; stops early on cancel.
QStringList listFiles(const QString &root, const NameFilter &exclude, const NameFilter &only,
                      const std::atomic<bool> &cancel);

}  // namespace fsutil
