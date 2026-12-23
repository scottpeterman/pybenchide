// src/interpreterprobe.cpp
#include "interpreterprobe.h"

#include <QDir>
#include <QFileInfo>

#include "debugsession.h"

namespace {

// Finds the modules without importing them: importing debugpy starts
// nothing, but jedi-language-server pulls in pygls and more, and a check
// should be quick.
const char *kScript =
    "import sys, importlib.util as u\n"
    "print(sys.version.split()[0])\n"
    "print(sys.executable)\n"
    "print(int(u.find_spec('debugpy') is not None))\n"
    "print(int(u.find_spec('jedi_language_server') is not None))\n"
    "print(int(u.find_spec('ruff') is not None))\n";

}  // namespace

InterpreterProbe::InterpreterProbe(QObject *parent) : QObject(parent) {
    timeout_.setSingleShot(true);
    timeout_.setInterval(15000);
    connect(&timeout_, &QTimer::timeout, this, [this] {
        Info i = pending_;
        i.error = tr("did not answer within %1 s").arg(timeout_.interval() / 1000);
        process_.disconnect(this);
        process_.kill();
        process_.waitForFinished(1000);
        done(i);
    });
}

InterpreterProbe::~InterpreterProbe() { cancel(); }

void InterpreterProbe::cancel() {
    timeout_.stop();
    process_.disconnect(this);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

void InterpreterProbe::probe(const QString &interpreter, const QString &baseDir) {
    cancel();
    Info i;
    i.asked = interpreter.trimmed();
    QString path = i.asked;
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/")) ||
        path.startsWith(QLatin1String("~\\")))
        path = QDir::homePath() + path.mid(1);
    if (!baseDir.isEmpty() && (path.contains('/') || path.contains('\\')) &&
        QFileInfo(path).isRelative())
        path = QDir(baseDir).absoluteFilePath(path);
    i.resolved = DebugSession::interpreterPath(path);
    pending_ = i;
    if (i.asked.isEmpty()) {
        i.error = tr("no interpreter given");
        done(i);
        return;
    }
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        Info r = pending_;
        r.error = QFileInfo::exists(r.resolved) ? tr("cannot be run") : tr("not found");
        cancel();
        done(r);
    });
    connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
        timeout_.stop();
        Info r = pending_;
        const QStringList lines =
            QString::fromUtf8(process_.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
        process_.disconnect(this);
        if (st != QProcess::NormalExit || code != 0 || lines.size() < 5) {
            const QString err = QString::fromUtf8(process_.readAllStandardError()).trimmed();
            r.error = err.isEmpty() ? tr("is not a working Python") : err.section('\n', -1);
            done(r);
            return;
        }
        r.ok = true;
        r.version = lines.at(0).trimmed();
        r.executable = lines.at(1).trimmed();
        r.debugpy = lines.at(2).trimmed() == QLatin1String("1");
        r.jediLanguageServer = lines.at(3).trimmed() == QLatin1String("1");
        r.ruff = lines.at(4).trimmed() == QLatin1String("1");
        done(r);
    });
    process_.setProgram(i.resolved);
    // Not -I: a debugpy installed with pip --user, or found through
    // PYTHONPATH, is found by the runs, so it has to be found here too.
    process_.setArguments({QStringLiteral("-c"), QString::fromLatin1(kScript)});
    timeout_.start();
    process_.start();
}

void InterpreterProbe::done(const Info &info) {
    last_ = info;
    emit finished(info);
}

QString InterpreterProbe::describe(const Info &info, bool needTools) {
    if (!info.ok) return tr("\u2717 %1").arg(info.error);
    QString s = tr("Python %1").arg(info.version);
    if (needTools) {
        const auto mark = [](bool b) { return b ? QStringLiteral("\u2713") : QStringLiteral("\u2717"); };
        s += QStringLiteral(" \u00b7 debugpy %1 \u00b7 jedi-language-server %2 \u00b7 ruff %3")
                 .arg(mark(info.debugpy), mark(info.jediLanguageServer), mark(info.ruff));
    }
    return s;
}
