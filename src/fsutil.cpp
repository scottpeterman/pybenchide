// src/fsutil.cpp
#include "fsutil.h"

#include "runargs.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QThread>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace fsutil {

NameFilter::NameFilter(const QStringList &patterns) {
    for (const QString &p : patterns) {
        if (p.contains(QLatin1Char('*')) || p.contains(QLatin1Char('?')) ||
            p.contains(QLatin1Char('['))) {
            QRegularExpression re(QRegularExpression::wildcardToRegularExpression(p));
            if (kPathCase == Qt::CaseInsensitive)
                re.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
            globs_.append(re);
        } else {
            exact_.append(p);
        }
    }
}

bool NameFilter::matches(const QString &name) const {
    if (exact_.contains(name, kPathCase)) return true;
    for (const QRegularExpression &re : globs_)
        if (re.match(name).hasMatch()) return true;
    return false;
}

bool saveFileAtomically(const QString &path, const QByteArray &bytes, QString *error) {
    QString why;
    for (int attempt = 0, wait = 50; attempt < 5; ++attempt, wait *= 2) {
        if (attempt > 0) QThread::msleep(static_cast<unsigned long>(wait / 2));
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly)) {
            why = f.errorString();
            continue;
        }
        // Flushed by hand: when the last buffered part can't be written (a full
        // disk) commit() doesn't notice, and an empty file replaces the old one.
        if (f.write(bytes) != bytes.size() || !f.flush()) {
            why = f.errorString();
            f.cancelWriting();
            continue;
        }
        if (f.commit()) return true;
        why = f.errorString();
    }
    if (error) *error = why;
    return false;
}

bool looksBinary(const QByteArray &head) {
    return head.left(kBinarySniffBytes).contains('\0');
}

bool isLocalFilePath(const QString &path) {
    return !path.startsWith(QLatin1String("//")) && !path.startsWith(QLatin1String("\\\\")) &&
           !path.startsWith(QLatin1Char(':')) && QDir::isAbsolutePath(path);
}

bool isBinaryFile(const QString &path) {
    static const QStringList kinds{
        "pdf",  "png",  "jpg",  "jpeg",  "gif",    "webp",    "bmp",  "tif",  "tiff", "ico",
        "icns", "zip",  "gz",   "tgz",   "bz2",    "xz",      "7z",   "zst",  "whl",  "jar",
        "pyc",  "pyo",  "pyd",  "so",    "dll",    "dylib",   "exe",  "o",    "a",    "lib",
        "obj",  "db",   "sqlite", "sqlite3", "docx", "xlsx",  "pptx", "odt",  "ods",  "mp3",
        "mp4",  "wav",  "ogg",  "mov",   "ttf",    "otf",     "woff", "woff2", "pcap", "pcapng",
        "pkl",  "pickle", "npy", "npz"};
    if (kinds.contains(QFileInfo(path).suffix().toLower())) return true;
    QFile f(path);
    return QFileInfo(path).isFile() && f.open(QIODevice::ReadOnly) &&
           looksBinary(f.read(kBinarySniffBytes));
}

bool isProgram(const QString &path) {
    static const QStringList kinds{"exe", "com", "bat", "cmd", "msi", "scr", "ps1", "vbs",
                                   "lnk", "app", "command", "desktop", "appimage", "dmg", "pkg"};
    const QFileInfo fi(path);
    // An extension-less file with the execute bit is a program too; one with
    // an extension (a .png off a USB stick) often has the bit for no reason.
    return kinds.contains(fi.suffix().toLower()) || (fi.suffix().isEmpty() && fi.isExecutable());
}

namespace {

void walk(const QString &dir, const NameFilter &exclude, const NameFilter &only,
          const std::atomic<bool> &cancel, QStringList *files) {
    if (cancel.load()) return;
    const QDir d(dir);
    // A venv by its marker, whatever the folder is called.
    if (d.exists(QStringLiteral("pyvenv.cfg"))) return;
    const QFileInfoList entries = d.entryInfoList(QDir::Files | QDir::Dirs | QDir::Hidden |
                                                  QDir::System | QDir::NoDotAndDotDot);
    QFileInfoList folders, plain;
    for (const QFileInfo &fi : entries) {
        if (exclude.matches(fi.fileName())) continue;
        if (fi.isDir()) {
            if (!fi.isSymLink()) folders << fi;
        } else if (fi.isFile()) {
            if (only.isEmpty() || only.matches(fi.fileName())) plain << fi;
        }
    }
    const auto byName = [](const QFileInfo &a, const QFileInfo &b) {
        return naturalCompare(a.fileName(), b.fileName()) < 0;
    };
    std::sort(folders.begin(), folders.end(), byName);
    std::sort(plain.begin(), plain.end(), byName);
    for (const QFileInfo &fi : std::as_const(folders))
        walk(fi.absoluteFilePath(), exclude, only, cancel, files);
    for (const QFileInfo &fi : std::as_const(plain)) *files << fi.absoluteFilePath();
}

}  // namespace

QStringList listFiles(const QString &root, const NameFilter &exclude, const NameFilter &only,
                      const std::atomic<bool> &cancel) {
    QStringList files;
    walk(root, exclude, only, cancel, &files);
    return files;
}

int naturalCompare(const QString &a, const QString &b) {
    const qsizetype na = a.size(), nb = b.size();
    qsizetype i = 0, j = 0;
    while (i < na && j < nb) {
        const bool da = a.at(i).isDigit(), db = b.at(j).isDigit();
        if (da && db) {
            // Digit runs by value without converting: skip leading zeros,
            // then the longer run is bigger, then digit by digit.
            qsizetype si = i, sj = j;
            while (si < na && a.at(si) == QLatin1Char('0')) ++si;
            while (sj < nb && b.at(sj) == QLatin1Char('0')) ++sj;
            qsizetype ei = si, ej = sj;
            while (ei < na && a.at(ei).isDigit()) ++ei;
            while (ej < nb && b.at(ej).isDigit()) ++ej;
            const qsizetype la = ei - si, lb = ej - sj;
            if (la != lb) return la < lb ? -1 : 1;
            for (qsizetype k = 0; k < la; ++k) {
                const int d = a.at(si + k).unicode() - b.at(sj + k).unicode();
                if (d != 0) return d;
            }
            const qsizetype za = si - i, zb = sj - j;  // 1 before 01
            if (za != zb) return za < zb ? -1 : 1;
            i = ei;
            j = ej;
            continue;
        }
        qsizetype ei = i, ej = j;
        while (ei < na && !a.at(ei).isDigit()) ++ei;
        while (ej < nb && !b.at(ej).isDigit()) ++ej;
        if (ei == i || ej == j) return ei == i ? -1 : 1;  // digits first
        const QString ca = a.mid(i, ei - i).toCaseFolded();
        const QString cb = b.mid(j, ej - j).toCaseFolded();
        int c = QString::localeAwareCompare(ca, cb);
        if (c == 0) c = ca.compare(cb);
        if (c != 0) return c;
        i = ei;
        j = ej;
    }
    if (i < na) return 1;
    if (j < nb) return -1;
    return a.compare(b);  // stable, case-sensitive tiebreak
}

QString fileManagerName() {
#if defined(Q_OS_WIN)
    return QStringLiteral("Explorer");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("Finder");
#else
    return QStringLiteral("Files");
#endif
}

bool revealInFileManager(const QString &path) {
#if defined(Q_OS_WIN)
    // explorer.exe wants /select,"<path>" as one token with the quotes
    // inside; QProcess's own quoting would make Explorer open Documents.
    QProcess p;
    p.setProgram(QStringLiteral("explorer.exe"));
    p.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(path)));
    return p.startDetached();
#elif defined(Q_OS_MACOS)
    return QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-R"), path});
#else
    // org.freedesktop.FileManager1.ShowItems selects the item in Nautilus,
    // Dolphin, Nemo, Thunar and Caja. Without dbus-send, open the folder.
    const QString dbus = QStandardPaths::findExecutable(QStringLiteral("dbus-send"));
    if (!dbus.isEmpty()) {
        const QString url = QString::fromUtf8(QUrl::fromLocalFile(path).toEncoded());
        if (QProcess::startDetached(
                dbus, {QStringLiteral("--session"),
                       QStringLiteral("--dest=org.freedesktop.FileManager1"),
                       QStringLiteral("--type=method_call"),
                       QStringLiteral("/org/freedesktop/FileManager1"),
                       QStringLiteral("org.freedesktop.FileManager1.ShowItems"),
                       QStringLiteral("array:string:%1").arg(url), QStringLiteral("string:")}))
            return true;
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}

bool openWithSystem(const QString &path) {
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

bool openWithCommand(const QString &command, const QString &path, QString *error) {
    QStringList args = runargs::split(command);
    if (args.isEmpty() || args.first().isEmpty()) {
        if (error) *error = QStringLiteral("no program is named");
        return false;
    }
    QString program = args.takeFirst();
    const QString shown = QDir::toNativeSeparators(path);
    bool placed = false;
    for (QString &a : args) {
        if (!a.contains(QLatin1String("{file}"))) continue;
        a.replace(QLatin1String("{file}"), shown);
        placed = true;
    }
    if (!placed) args << shown;
#ifdef Q_OS_MACOS
    if (program.endsWith(QLatin1String(".app")) || program.endsWith(QLatin1String(".app/"))) {
        args.prepend(program);
        args.prepend(QStringLiteral("-a"));
        program = QStringLiteral("/usr/bin/open");
    }
#endif
    if (QProcess::startDetached(program, args, QFileInfo(path).absolutePath())) return true;
    if (error) *error = QStringLiteral("%1 could not be started").arg(program);
    return false;
}

}  // namespace fsutil
