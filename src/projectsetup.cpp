// src/projectsetup.cpp
#include "projectsetup.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>

#include "project.h"

namespace projectsetup {

QString defaultPython() {
#ifdef Q_OS_WIN
    return QStringLiteral("python");
#else
    return QStringLiteral("python3");
#endif
}

QString findOnPath(const QString &name) { return QStandardPaths::findExecutable(name); }

QString venvPython(const QString &folder, const QString &venvName) {
#ifdef Q_OS_WIN
    return QDir(folder).filePath(venvName + QStringLiteral("/Scripts/python.exe"));
#else
    return QDir(folder).filePath(venvName + QStringLiteral("/bin/python"));
#endif
}

bool isValidVenvName(const QString &name) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9._-]+$"));
    return re.match(name).hasMatch() && name != QLatin1String(".") && name != QLatin1String("..");
}

bool isValidProjectName(const QString &name) {
    const QString n = name.trimmed();
    return !n.isEmpty() && n != QLatin1String(".") && n != QLatin1String("..") &&
           !n.contains(QLatin1Char('/')) && !n.contains(QLatin1Char('\\'));
}

QStringList gitignoreLines(const QString &venvName) {
    QStringList l{QStringLiteral("__pycache__/"), QStringLiteral("*.py[cod]"),
                  QStringLiteral(".venv/"), QStringLiteral("venv/"),
                  QStringLiteral(".pybenchide/workspace.json"), QStringLiteral("*.egg-info/"),
                  QStringLiteral("dist/"), QStringLiteral("build/"), QStringLiteral(".env")};
    const QString mine = venvName + QLatin1Char('/');
    if (!l.contains(mine)) l.insert(4, mine);
    return l;
}

namespace {

bool writeFile(const QString &path, const QString &text, QString *error) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    f.write(text.toUtf8());
    return true;
}

}  // namespace

bool createSkeleton(const Options &o, QString *error) {
    if (!QDir().mkpath(o.folder)) {
        if (error) *error = QStringLiteral("cannot create %1").arg(o.folder);
        return false;
    }
    const QDir dir(o.folder);
    if (o.mainPy && !QFileInfo::exists(dir.filePath("main.py"))) {
        const QString name = QFileInfo(o.folder).fileName();
        const QString text = QStringLiteral(
                                 "def main():\n"
                                 "    print(\"Hello from %1\")\n"
                                 "\n"
                                 "\n"
                                 "if __name__ == \"__main__\":\n"
                                 "    main()\n")
                                 .arg(name);
        if (!writeFile(dir.filePath("main.py"), text, error)) return false;
    }
    if (o.gitInit) {
        // Added to, never replaced: lines already there stay, once. Bytes,
        // not Qt's text mode, which writes CRLF on Windows: a new file gets
        // LF, as git itself writes, and an existing one keeps its own.
        const QString gi = dir.filePath(".gitignore");
        QByteArray old;
        QFile in(gi);
        if (in.open(QIODevice::ReadOnly)) old = in.readAll();
        in.close();
        const QByteArray eol = old.contains("\r\n") ? QByteArrayLiteral("\r\n") : QByteArrayLiteral("\n");
        QStringList have;
        for (QString l : QString::fromUtf8(old).split(QLatin1Char('\n'))) {
            if (l.endsWith(QLatin1Char('\r'))) l.chop(1);
            have << l;
        }
        QStringList add;
        for (const QString &l : gitignoreLines(o.venvName))
            if (!have.contains(l)) add << l;
        if (!add.isEmpty()) {
            QFile out(gi);
            if (!out.open(QIODevice::Append)) {
                if (error) *error = QStringLiteral("cannot write %1").arg(gi);
                return false;
            }
            QByteArray text;
            if (!old.isEmpty() && !old.endsWith('\n')) text += eol;
            for (const QString &l : add) text += l.toUtf8() + eol;
            out.write(text);
        }
        if (!QFileInfo::exists(dir.filePath(".git"))) {
            const QString git = findOnPath(QStringLiteral("git"));
            if (git.isEmpty()) {
                if (error) *error = QStringLiteral("git is not on PATH");
                return false;
            }
            QProcess p;
            p.setWorkingDirectory(o.folder);
            p.start(git, {QStringLiteral("init"), QStringLiteral("-q")});
            if (!p.waitForFinished(15000) || p.exitStatus() != QProcess::NormalExit ||
                p.exitCode() != 0) {
                if (error)
                    *error = QStringLiteral("git init failed: %1")
                                 .arg(QString::fromUtf8(p.readAllStandardError()).trimmed());
                return false;
            }
        }
    }
    return true;
}

bool writeProject(const Options &o, QString *error) {
    Project p;
    if (!p.open(o.folder, error)) return false;
    if (!o.createVenv) {
        const QString base = o.baseInterpreter.trimmed();
        p.interpreter = base;  // empty: the default, as before
    }
    const QString main = QDir(o.folder).filePath("main.py");
    if (o.mainPy && QFileInfo::exists(main)) {
        const int i = p.ensureRunConfig(main, QString());
        p.currentRun = p.runConfigs.value(i).name;
        p.currentFile = main;
    }
    return p.save(error);
}

QVector<QStringList> setupSteps(const Options &o, bool hasRequirements, bool hasPyproject) {
    QVector<QStringList> steps;
    const QString base =
        o.baseInterpreter.trimmed().isEmpty() ? defaultPython() : o.baseInterpreter.trimmed();
    const QString uv = o.useUv ? findOnPath(QStringLiteral("uv")) : QString();
    const bool viaUv = o.useUv && !uv.isEmpty();
    if (o.createVenv) {
        if (viaUv)
            steps << QStringList{uv, QStringLiteral("venv"), QStringLiteral("--python"), base,
                                 o.venvName};
        else
            steps << QStringList{base, QStringLiteral("-m"), QStringLiteral("venv"), o.venvName};
    }
    const QString target = o.createVenv ? venvPython(o.folder, o.venvName) : base;
    const auto install = [&](const QStringList &what) {
        if (viaUv)
            steps << (QStringList{uv, QStringLiteral("pip"), QStringLiteral("install"),
                                  QStringLiteral("--python"), target} +
                      what);
        else
            steps << (QStringList{target, QStringLiteral("-m"), QStringLiteral("pip"),
                                  QStringLiteral("install")} +
                      what);
    };
    if (o.installRequirements && hasRequirements)
        install({QStringLiteral("-r"), QStringLiteral("requirements.txt")});
    if (o.installProject && hasPyproject) install({QStringLiteral("-e"), QStringLiteral(".")});
    return steps;
}

QString stepsJson(const QVector<QStringList> &steps) {
    QJsonArray all;
    for (const QStringList &s : steps) all.append(QJsonArray::fromStringList(s));
    return QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact));
}

QString writeRunner(QString *error) {
    const QString path =
        QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
            .filePath(QStringLiteral("pybenchide-setup-%1.py")
                          .arg(QCoreApplication::applicationPid()));
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(path, f.errorString());
        return QString();
    }
    f.write(runnerScript().toUtf8());
    return path;
}

QString runnerScript() {
    return QStringLiteral(
        "import json, os, shlex, subprocess, sys\n"
        "steps = json.loads(os.environ['PYBENCHIDE_SETUP_STEPS'])\n"
        "extra = json.loads(os.environ.get('PYBENCHIDE_SETUP_EXTRA') or '[]')\n"
        "show = subprocess.list2cmdline if os.name == 'nt' else shlex.join\n"
        "for n, step in enumerate(steps + extra):\n"
        "    print('$ ' + show(step), flush=True)\n"
        "    try:\n"
        "        code = subprocess.call(step)\n"
        "    except OSError as e:\n"
        "        print('[pybenchide] cannot run %s: %s' % (step[0], e), flush=True)\n"
        "        code = 127\n"
        "    if code != 0:\n"
        "        print('[pybenchide] setup stopped: exit code %d' % code, flush=True)\n"
        "        sys.exit(code if n < len(steps) else %1)\n"
        "print('[pybenchide] setup done', flush=True)\n")
        .arg(kExtraFailed);
}

}  // namespace projectsetup
