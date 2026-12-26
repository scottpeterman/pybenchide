// src/runprocess.h
//
// One plain run of one Python script: Run, as opposed to Debug. No debugpy
// and no adapter: the interpreter runs the script directly, as PyCharm's Run
// does, so nothing is injected into it and nothing waits on a protocol. That
// matters on a small machine (a 2 GB Pi), where the adapter's own Python
// process and debugpy's tracer are most of the cost of a short script.
//
// Speaks the same signals as DebugSession (stateChanged, output, terminated,
// errorOccurred), so the window treats a run and a debug run alike up to the
// point where debugging starts.
//
// Two ways to run, chosen at start():
//   - In the Console: a QProcess, stdout and stderr read separately (stderr
//     shown in red), stdin closed so input() gets EOF rather than hanging, as
//     with debugpy's internalConsole.
//   - In a terminal tab: the launcher (the window) starts the interpreter in
//     a TerminalTab, so input(), getpass and curses work. Its exit code comes
//     from the tab.
#pragma once

#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QProcess>
#include <QStringDecoder>
#include <QTimer>
#include <functional>

#include "debugsession.h"

class TerminalTab;

class RunProcess : public QObject {
    Q_OBJECT

public:
    using State = DebugSession::State;  // Idle, Starting, Running; never Stopped

    // Starts `args` in `cwd` with `env` ("KEY=VALUE", on top of the app's
    // environment) in a terminal tab named `title`, and returns it; null with
    // *error set when it cannot.
    using TerminalLauncher =
        std::function<TerminalTab *(const QStringList &args, const QString &cwd,
                                    const QStringList &env, const QString &title, QString *error)>;

    explicit RunProcess(QObject *parent = nullptr);
    ~RunProcess() override;

    void setPython(const QString &python) { python_ = python; }
    QString python() const { return python_; }
    void setTerminalLauncher(TerminalLauncher launcher) { launcher_ = std::move(launcher); }
    // Read at start(): a change mid-run affects the next run.
    void setRunInTerminal(bool on) { runInTerminal_ = on; }

    // False (and errorOccurred) when it cannot launch. Later failures arrive
    // as errorOccurred + terminated. The working directory defaults to the
    // script's folder, as a debug run's does.
    // Variables for the script, over pybenchide's own environment (the run
    // configuration's: src/envvars.h). Read at start().
    void setExtraEnv(const QList<QPair<QString, QString>> &vars) { extraEnv_ = vars; }

    bool start(const QString &script, const QStringList &args = {},
               const QString &workingDir = QString());
    // python -m `module`, in `workingDir` (required: it is what puts the
    // project's packages on sys.path).
    bool startModule(const QString &module, const QStringList &args, const QString &workingDir);
    // Asks the script to end (SIGTERM; on Windows, which has no such thing
    // for a console program, a kill), then kills it if it is still there
    // after two seconds. What the script started goes with it: subprocesses
    // and multiprocessing workers. A script that ends by itself may leave
    // them running, as from a shell.
    void stop();

    State state() const { return state_; }
    bool isActive() const { return state_ != State::Idle; }
    qint64 pid() const;
    // The tab the script is running in, when it runs in a terminal.
    TerminalTab *terminal() const { return terminal_; }

Q_SIGNALS:
    void stateChanged(DebugSession::State state);
    void output(const QString &text, bool isError);
    void errorOccurred(const QString &message);
    // As DebugSession's: `killed` when pybenchide ended it, and exitCode then
    // means nothing about the script.
    void terminated(int exitCode, bool killed);

private:
    bool startArgv(const QStringList &argv, const QString &cwd, const QString &tabName);
    void setState(State s);
    void finish(int exitCode);
    // The script and everything it started (not in a terminal tab, which has
    // the pty to do it).
    void endTree(bool force);

    QProcess process_;
    // The script leads a session of its own (Unix), so its pid is also its
    // process group's, and it is still that once the script itself has gone.
    qint64 group_ = 0;
#ifdef Q_OS_WIN
    void *job_ = nullptr;  // the same job done by a job object
#endif
    QPointer<TerminalTab> terminal_;
    QTimer killTimer_;
    QStringDecoder outDecoder_{QStringDecoder::Utf8};
    QStringDecoder errDecoder_{QStringDecoder::Utf8};
    QString python_;
    TerminalLauncher launcher_;
    bool runInTerminal_ = false;
    QList<QPair<QString, QString>> extraEnv_;
    bool inTerminal_ = false;  // this run's choice, fixed at start()
    bool stopping_ = false;    // stop() asked for the end
    bool killed_ = false;
    State state_ = State::Idle;
};
