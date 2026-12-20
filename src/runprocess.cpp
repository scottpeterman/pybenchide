// src/runprocess.cpp
#include "runprocess.h"

#include <QFileInfo>
#include <QProcessEnvironment>

#include "terminaltab.h"

namespace {
constexpr int kKillAfterMs = 2000;
}

RunProcess::RunProcess(QObject *parent) : QObject(parent) {
#ifdef Q_OS_WIN
    python_ = "python";
#else
    python_ = "python3";
#endif
    killTimer_.setSingleShot(true);
    killTimer_.setInterval(kKillAfterMs);
    connect(&killTimer_, &QTimer::timeout, this, [this] {
        if (!isActive()) return;
        killed_ = true;
        if (process_.state() != QProcess::NotRunning) {
            process_.kill();  // finished() follows and ends the run
            return;
        }
        // A terminal whose process ignored the hang-up: the tab goes, and the
        // pty with it.
        if (terminal_) terminal_->disconnect(this);
        finish(-1);
    });

    connect(&process_, &QProcess::readyReadStandardOutput, this, [this] {
        const QString t = outDecoder_.decode(process_.readAllStandardOutput());
        if (!t.isEmpty()) Q_EMIT output(t, false);
    });
    connect(&process_, &QProcess::readyReadStandardError, this, [this] {
        const QString t = errDecoder_.decode(process_.readAllStandardError());
        if (!t.isEmpty()) Q_EMIT output(t, true);
    });
    connect(&process_, &QProcess::started, this, [this] { setState(State::Running); });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;  // the rest end in finished()
        Q_EMIT errorOccurred(tr("cannot start %1: %2").arg(process_.program(), process_.errorString()));
        finish(-1);
    });
    connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        // Whatever the pipes still hold belongs before the exit line.
        const QString out = outDecoder_.decode(process_.readAllStandardOutput());
        if (!out.isEmpty()) Q_EMIT output(out, false);
        const QString err = errDecoder_.decode(process_.readAllStandardError());
        if (!err.isEmpty()) Q_EMIT output(err, true);
        if (status == QProcess::CrashExit && stopping_) killed_ = true;
        finish(code);
    });
}

RunProcess::~RunProcess() {
    disconnect(&process_, nullptr, this, nullptr);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1000);
    }
    if (terminal_) {
        terminal_->disconnect(this);
        terminal_->terminate();
    }
}

qint64 RunProcess::pid() const {
    return process_.state() == QProcess::NotRunning ? 0 : process_.processId();
}

bool RunProcess::start(const QString &script, const QStringList &args, const QString &workingDir) {
    if (isActive()) {
        Q_EMIT errorOccurred(tr("already running"));
        return false;
    }
    const QFileInfo fi(script);
    if (!fi.isFile()) {
        Q_EMIT errorOccurred(tr("no such script: %1").arg(script));
        return false;
    }
    return startArgv(QStringList{fi.absoluteFilePath()} + args,
                     workingDir.isEmpty() ? fi.absolutePath() : workingDir, fi.fileName());
}

bool RunProcess::startModule(const QString &module, const QStringList &args,
                             const QString &workingDir) {
    if (isActive()) {
        Q_EMIT errorOccurred(tr("already running"));
        return false;
    }
    if (module.trimmed().isEmpty() || workingDir.isEmpty()) {
        Q_EMIT errorOccurred(tr("a module run needs a module name and a working directory"));
        return false;
    }
    // python -m: the working directory goes first on sys.path, so a package
    // in the project root imports, as it does from a shell in that folder.
    return startArgv(QStringList{QStringLiteral("-m"), module.trimmed()} + args, workingDir,
                     module.trimmed());
}

bool RunProcess::startArgv(const QStringList &argv, const QString &cwd, const QString &tabName) {
    const QString interpreter = DebugSession::interpreterPath(python_);
    // Unbuffered for the Console, so print() shows up as it happens rather
    // than when a pipe buffer fills; UTF-8 so a Windows console code page
    // never mangles it. In a terminal Python is line-buffered on its own.
    stopping_ = false;
    killed_ = false;
    terminal_ = nullptr;
    inTerminal_ = runInTerminal_ && bool(launcher_);
    outDecoder_.resetState();
    errDecoder_.resetState();

    Q_EMIT output(tr("[pybenchide] python: %1\n").arg(interpreter), false);
    setState(State::Starting);
    if (inTerminal_) {
        QString err;
        QStringList env{QStringLiteral("PYTHONIOENCODING=utf-8")};
        for (const auto &p : std::as_const(extraEnv_)) env << p.first + QLatin1Char('=') + p.second;
        TerminalTab *t = launcher_(QStringList{interpreter} + argv, cwd, env, tabName, &err);
        if (!t) {
            Q_EMIT errorOccurred(tr("cannot start in a terminal: %1").arg(err));
            finish(-1);
            return false;
        }
        terminal_ = t;
        connect(t, &TerminalTab::finished, this, [this](int code) {
            if (isActive()) finish(code);
        });
        connect(t, &QObject::destroyed, this, [this] {
            // The tab was closed under the run: its pty, and the script, went
            // with it.
            if (isActive()) {
                killed_ = true;
                finish(-1);
            }
        });
        setState(State::Running);
        return true;
    }

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONUNBUFFERED", "1");
    env.insert("PYTHONIOENCODING", "utf-8");
    // After pybenchide's two, so a configuration may set either itself.
    for (const auto &p : std::as_const(extraEnv_)) env.insert(p.first, p.second);
    process_.setProcessEnvironment(env);
    process_.setWorkingDirectory(cwd);
    process_.setProgram(interpreter);
    process_.setArguments(argv);
    process_.setInputChannelMode(QProcess::ManagedInputChannel);
    process_.start();
    process_.closeWriteChannel();  // input() gets EOF, as under internalConsole
    return true;
}

void RunProcess::stop() {
    if (!isActive() || stopping_) return;
    stopping_ = true;
    killed_ = true;  // whatever code it ends with, it did not end on its own
    if (terminal_) {
        terminal_->terminate();
    } else if (process_.state() != QProcess::NotRunning) {
#ifdef Q_OS_WIN
        process_.kill();
#else
        process_.terminate();
#endif
    }
    killTimer_.start();
}

void RunProcess::setState(State s) {
    if (state_ == s) return;
    state_ = s;
    Q_EMIT stateChanged(s);
}

void RunProcess::finish(int exitCode) {
    if (state_ == State::Idle) return;
    killTimer_.stop();
    const bool killed = killed_;
    if (terminal_) terminal_->disconnect(this);
    setState(State::Idle);
    Q_EMIT terminated(exitCode, killed);
}
