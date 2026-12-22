// src/interpreterfinder.cpp
#include "interpreterfinder.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>

namespace {

constexpr int kParallel = 4;

bool isExe(const QString &p) {
    const QFileInfo fi(p);
    return fi.exists() && fi.isFile() && fi.isExecutable();
}

#ifdef Q_OS_WIN
const char *kBin = "Scripts";
QString exeName(const QString &base) { return base + QStringLiteral(".exe"); }
#else
const char *kBin = "bin";
QString exeName(const QString &base) { return base; }
#endif

// python3, python3.N, python in `dir`: every one that is there.
QStringList pythonsIn(const QString &dir) {
    QStringList out;
    QDir d(dir);
    if (!d.exists()) return out;
#ifdef Q_OS_MACOS
    // Without the command line tools or Xcode, /usr/bin/python3 is a stub
    // that opens Apple's install prompt instead of running.
    if (QDir::cleanPath(dir) == QLatin1String("/usr/bin") &&
        !QFileInfo::exists(QStringLiteral("/Library/Developer/CommandLineTools/usr/bin/python3")) &&
        !QFileInfo::exists(QStringLiteral("/Applications/Xcode.app")))
        return out;
#endif
#ifdef Q_OS_WIN
    // The Microsoft Store aliases open the Store instead of running.
    if (dir.contains(QLatin1String("WindowsApps"), Qt::CaseInsensitive)) return out;
    const QString p = d.filePath(QStringLiteral("python.exe"));
    if (isExe(p)) out << p;
#else
    QStringList names = d.entryList({QStringLiteral("python3"), QStringLiteral("python3.*"),
                                     QStringLiteral("python")},
                                    QDir::Files | QDir::System);
    // python3, then python3.N newest first, then python; nothing like
    // python3.12-config or python3.12m.
    static const QRegularExpression versioned(QStringLiteral("^python3\\.\\d+$"));
    QStringList ver;
    for (const QString &n : names)
        if (versioned.match(n).hasMatch()) ver << n;
    std::sort(ver.begin(), ver.end(), [](const QString &a, const QString &b) {
        return a.mid(8).toInt() > b.mid(8).toInt();
    });
    if (names.contains(QStringLiteral("python3"))) out << d.filePath(QStringLiteral("python3"));
    for (const QString &n : ver) out << d.filePath(n);
    if (names.contains(QStringLiteral("python"))) out << d.filePath(QStringLiteral("python"));
    out.erase(std::remove_if(out.begin(), out.end(), [](const QString &p) { return !isExe(p); }),
              out.end());
#endif
    return out;
}

// The interpreter of every venv directly inside `dir`.
QStringList venvsIn(const QString &dir) {
    QStringList out;
    if (dir.isEmpty()) return out;
    const QDir d(dir);
    for (const QString &sub : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        const QString root = d.filePath(sub);
        if (!QFileInfo::exists(root + QStringLiteral("/pyvenv.cfg"))) continue;
        const QString py = root + "/" + kBin + "/" + exeName(QStringLiteral("python"));
        if (isExe(py)) out << py;
    }
    return out;
}

// Subfolders of `dir`, sorted newest version first by name.
QStringList subdirs(const QString &dir) {
    QStringList out;
    const QDir d(dir);
    if (!d.exists()) return out;
    for (const QString &s : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        out << d.filePath(s);
    std::sort(out.begin(), out.end(), [](const QString &a, const QString &b) {
        return QFileInfo(a).fileName() > QFileInfo(b).fileName();
    });
    return out;
}

}  // namespace

InterpreterFinder::Roots InterpreterFinder::defaultRoots() {
    Roots r;
    r.home = QDir::homePath();
    const QString path = QProcessEnvironment::systemEnvironment().value(QStringLiteral("PATH"));
    r.pathDirs = path.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    return r;
}

InterpreterFinder::InterpreterFinder(QObject *parent) : QObject(parent) {}

InterpreterFinder::~InterpreterFinder() { ++generation_; }

QVector<InterpreterFinder::Candidate> InterpreterFinder::candidates(const Roots &roots,
                                                                    const QString &projectRoot) {
    QVector<Candidate> out;
    QSet<QString> seenFiles;  // canonical paths, for everything but venvs
    QSet<QString> seenPaths;
    const auto add = [&](const QString &path, const QString &kind) {
        const QString clean = QDir::cleanPath(path);
        if (seenPaths.contains(clean)) return;
        seenPaths.insert(clean);
        if (kind != QLatin1String("venv")) {
            const QString canon = QFileInfo(clean).canonicalFilePath();
            const QString key = canon.isEmpty() ? clean : canon;
            if (seenFiles.contains(key)) return;
            seenFiles.insert(key);
        }
        Candidate c;
        c.path = clean;
        c.kind = kind;
        out.append(c);
    };

    // Venvs first: in a project, those are what people pick.
    if (!projectRoot.isEmpty()) {
        for (const QString &p : venvsIn(projectRoot)) add(p, QStringLiteral("venv"));
        const QString parent = QFileInfo(projectRoot).absolutePath();
        if (parent != projectRoot)
            for (const QString &p : venvsIn(parent)) add(p, QStringLiteral("venv"));
    }

    const QString h = roots.home;
    for (const QString &dir : roots.pathDirs) {
        QString kind = QStringLiteral("PATH");
        if (dir.startsWith(QLatin1String("/opt/homebrew"))) kind = QStringLiteral("Homebrew");
        if (!h.isEmpty() && dir.startsWith(h + QStringLiteral("/.pyenv")))
            kind = QStringLiteral("pyenv");
        for (const QString &p : pythonsIn(dir)) add(p, kind);
    }
    for (const QString &dir : roots.extraDirs)
        for (const QString &p : pythonsIn(dir)) add(p, QStringLiteral("PATH"));

    if (!h.isEmpty()) {
#ifdef Q_OS_WIN
        for (const QString &v : subdirs(h + QStringLiteral("/.pyenv/pyenv-win/versions")))
            for (const QString &p : pythonsIn(v)) add(p, QStringLiteral("pyenv"));
        const QString local = QProcessEnvironment::systemEnvironment().value("LOCALAPPDATA");
        if (!local.isEmpty())
            for (const QString &v : subdirs(QDir::fromNativeSeparators(local) +
                                            QStringLiteral("/Programs/Python")))
                for (const QString &p : pythonsIn(v)) add(p, QStringLiteral("python.org"));
        const QString appData = QProcessEnvironment::systemEnvironment().value("APPDATA");
        if (!appData.isEmpty())
            for (const QString &v :
                 subdirs(QDir::fromNativeSeparators(appData) + QStringLiteral("/uv/python")))
                for (const QString &p : pythonsIn(v)) add(p, QStringLiteral("uv"));
        for (const char *c : {"miniconda3", "anaconda3", "miniforge3", "mambaforge"}) {
            const QString base = h + "/" + QLatin1String(c);
            for (const QString &p : pythonsIn(base)) add(p, QStringLiteral("conda"));
            for (const QString &e : subdirs(base + QStringLiteral("/envs")))
                for (const QString &p : pythonsIn(e)) add(p, QStringLiteral("conda"));
        }
#else
        for (const QString &v : subdirs(h + QStringLiteral("/.pyenv/versions")))
            for (const QString &p : pythonsIn(v + QStringLiteral("/bin"))) add(p, QStringLiteral("pyenv"));
        for (const QString &v : subdirs(h + QStringLiteral("/.local/share/uv/python")))
            for (const QString &p : pythonsIn(v + QStringLiteral("/bin"))) add(p, QStringLiteral("uv"));
        for (const char *c : {"miniconda3", "anaconda3", "miniforge3", "mambaforge"}) {
            const QString base = h + "/" + QLatin1String(c);
            for (const QString &p : pythonsIn(base + QStringLiteral("/bin")))
                add(p, QStringLiteral("conda"));
            for (const QString &e : subdirs(base + QStringLiteral("/envs")))
                for (const QString &p : pythonsIn(e + QStringLiteral("/bin")))
                    add(p, QStringLiteral("conda"));
        }
#endif
    }
#ifndef Q_OS_WIN
    // Not always on a GUI app's PATH: a Mac app from the Dock gets launchd's.
    for (const QString &p : pythonsIn(QStringLiteral("/opt/homebrew/bin")))
        add(p, QStringLiteral("Homebrew"));
    for (const QString &p : pythonsIn(QStringLiteral("/usr/local/bin"))) add(p, QStringLiteral("PATH"));
    for (const QString &v : subdirs(QStringLiteral("/Library/Frameworks/Python.framework/Versions")))
        for (const QString &p : pythonsIn(v + QStringLiteral("/bin"))) add(p, QStringLiteral("python.org"));
    for (const QString &p : pythonsIn(QStringLiteral("/usr/bin"))) add(p, QStringLiteral("PATH"));
#endif
    return out;
}

void InterpreterFinder::scan(const QString &projectRoot, const Roots &roots) {
    ++generation_;
    results_ = candidates(roots, projectRoot);
    next_ = 0;
    running_ = 0;
    scanning_ = true;
    Q_EMIT updated();
    if (results_.isEmpty()) {
        scanning_ = false;
        Q_EMIT finished();
        return;
    }
    for (int i = 0; i < kParallel; ++i) startNext();
}

void InterpreterFinder::startNext() {
    if (next_ >= results_.size()) return;
    const int index = next_++;
    const int gen = generation_;
    auto *p = new QProcess(this);
    p->setProgram(results_[index].path);
    p->setArguments({QStringLiteral("-I"), QStringLiteral("-c"),
                     QStringLiteral("import sys; print('%d.%d.%d' % sys.version_info[:3]); "
                                    "print(sys.executable)")});
    p->setProcessChannelMode(QProcess::SeparateChannels);
    ++running_;
    auto *timer = new QTimer(p);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, gen, index, p] {
        if (gen != generation_) return;
        p->disconnect(this);
        p->kill();
        onDone(index, p, true);
    });
    connect(p, &QProcess::finished, this, [this, gen, index, p] {
        if (gen != generation_) {
            p->deleteLater();
            return;
        }
        onDone(index, p, false);
    });
    connect(p, &QProcess::errorOccurred, this, [this, gen, index, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || gen != generation_) return;
        onDone(index, p, false);
    });
    timer->start(timeoutMs_);
    p->start();
}

void InterpreterFinder::onDone(int index, QProcess *p, bool timedOut) {
    p->disconnect(this);
    Candidate &c = results_[index];
    c.probed = true;
    if (!timedOut && p->exitStatus() == QProcess::NormalExit && p->exitCode() == 0) {
        const QStringList lines =
            QString::fromUtf8(p->readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        if (!lines.isEmpty()) {
            c.version = lines.value(0).trimmed();
            c.executable = lines.value(1).trimmed();
            c.ok = !c.version.isEmpty();
        }
    }
    p->deleteLater();
    --running_;
    Q_EMIT updated();
    startNext();
    if (running_ == 0 && next_ >= results_.size()) {
        scanning_ = false;
        Q_EMIT finished();
    }
}

QString InterpreterFinder::label(const Candidate &c) {
    const QString v = c.ok ? c.version : (c.probed ? QStringLiteral("?") : QStringLiteral("..."));
    return QStringLiteral("%1   %2   (%3)").arg(v, QDir::toNativeSeparators(c.path), c.kind);
}
