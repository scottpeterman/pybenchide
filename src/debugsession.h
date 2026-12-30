// src/debugsession.h
//
// One debug run of one Python script under debugpy: the process, the DAP
// handshake, and the protocol state that the UI needs (where it stopped, what
// the variables are). The UI never sees a JSON object.
//
// HOW IT RUNS: `python -m debugpy.adapter`, spoken to over its stdin and
// stdout, as VS Code does. The adapter starts the script itself in answer to
// a launch request. There is no TCP between this app and debugpy: see
// dapclient.h for why that matters on a managed Mac.
//
// THE HANDSHAKE debugpy actually wants, confirmed against debugpy 1.8.22 on
// Python 3.12 and 3.13:
//
//   initialize            -> response
//   launch {program,...}  -> (no response yet)
//                         <- event initialized
//   setBreakpoints xN     -> responses
//   setExceptionBreakpoints
//   configurationDone     -> response
//                         <- response to launch, at last
//
// Waiting for the launch response before sending breakpoints never ends.
// (attach behaves the same way, and rejects an empty arguments object.)
//
// The script's stdout and stderr arrive as DAP output events, its exit code
// as an exited event. The adapter's own stderr comes out of output() too.
//
// CHILD PROCESSES (subprocess, multiprocessing). The launch says
// subProcess: true and initialize says supportsStartDebuggingRequest, so when
// the script starts a Python child, debugpy puts itself into it and sends the
// reverse request startDebugging: {request: "attach", configuration: {...,
// subProcessId, connect: {host, port}}}. The host and port are the SAME
// adapter's client listener on 127.0.0.1. Each child becomes a DebugSession
// of its own, owned by the root (the one that launched), in attach mode:
//
//   relay (tools python -c ...)  <- stdio ->  this app
//   relay                        <- TCP   ->  adapter's client listener
//
// The relay is there for the reason dapclient.h gives: on the managed Mac
// the app's own socket to 127.0.0.1 was intercepted, a Python's was not. So
// the app still only ever speaks DAP over pipes. The child's handshake is
// the launch's, with attach in place of launch (confirmed against debugpy
// 1.8.23, fork and spawn).
//
// STOPPING A TREE: only the root disconnects, with terminateDebuggee, which
// ends the whole process tree. A child that then gets terminated closes its
// relay without a disconnect of its own: debugpy answers one that arrives
// while the tree is coming down with a NoMoreMessages traceback on stderr.
// Requests in flight on any connection are drained first, as for one process.
//
// A child's output reaches the root's Console through the stdout and stderr
// it inherited, which the root's launcher reads: its attach says
// redirectOutput: false, or every line came twice. (A child that pipes its
// own output somewhere else is the parent's business, as without a debugger.)
// Anything a child's connection does send comes out of the root's output().
//
// ATTACHING TO A PROGRAM THAT IS RUNNING (python -m debugpy --listen PORT ...),
// on another machine, in a container, or here. The port is an adapter's, so
// the relay goes straight to it and no adapter is started. Three differences
// from a launch. The program is not ours: Stop lets go of it and it runs on,
// and its process ids mean nothing on this machine, so none is ever killed.
// Its files may be somewhere else: debugpy's pathMappings turn local paths into
// its own and back. And its children listen on the address that WE used, not
// the 127.0.0.1 that its adapter knows itself by, which is another machine's.
#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QProcess>
#include <QString>
#include <QStringDecoder>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <functional>

#include "dapclient.h"

class DebugSession : public QObject {
    Q_OBJECT

public:
    enum class State {
        Idle,      // nothing running
        Starting,  // process launched, handshake in progress
        Running,   // debuggee running
        Stopped,   // paused at a breakpoint, step or exception
    };
    Q_ENUM(State)

    struct StackFrame {
        int id = 0;
        QString name;
        QString path;  // empty for frames with no source on disk
        int line = 0;  // 1-based
        int column = 0;
    };
    struct Variable {
        QString name;
        QString value;
        QString type;
        QString evaluateName;
        int ref = 0;  // > 0 when it has children
    };
    struct EvalResult {
        bool ok = false;
        QString result;  // the value, or the error message when !ok
        QString type;
        int ref = 0;
    };
    // A breakpoint as setBreakpoints sends it. Line is 1-based. The rest are
    // DAP's SourceBreakpoint fields, empty when not set: a condition is a
    // Python expression, the hit condition is debugpy's (5, ==5, >=5, %5), and
    // a log message makes it a logpoint, which prints and never stops.
    struct SourceBreakpoint {
        int line = 0;
        QString condition;
        QString hitCondition;
        QString logMessage;
        bool operator==(const SourceBreakpoint &o) const {
            return line == o.line && condition == o.condition &&
                   hitCondition == o.hitCondition && logMessage == o.logMessage;
        }
        bool operator!=(const SourceBreakpoint &o) const { return !(*this == o); }
    };
    // One per requested line, in the order requested.
    struct BreakpointResult {
        bool verified = false;
        int line = 0;  // where the adapter actually put it; may differ
        QString message;
    };

    explicit DebugSession(QObject *parent = nullptr);
    ~DebugSession() override;

    // Interpreter the SCRIPT runs under. Default "python3", or "python" on
    // Windows. It needs debugpy importable only when no tools interpreter is
    // set.
    void setPython(const QString &python);
    QString python() const { return python_; }

    // Interpreter that runs the debug adapter (python -m debugpy.adapter),
    // and so needs debugpy. Empty: python() runs it, as before. The adapter
    // starts the script under python() and puts its own copy of debugpy into
    // it by path, so the project's venv needs nothing installed -- the way
    // VS Code runs its bundled debugpy. The two may be different Python
    // versions within what that debugpy supports (3.8 and up for 1.8).
    void setToolsPython(const QString &python) { toolsPython_ = python; }

    // debugpy's justMyCode, read at start(). On (the default), Step Into
    // steps over calls into installed packages and the standard library, and
    // raised-exception stops stay in the user's code. Off, Step Into goes
    // into library code, and Break on Raised Exceptions also stops on raises
    // inside libraries.
    void setJustMyCode(bool on) { justMyCode_ = on; }
    bool justMyCode() const { return justMyCode_; }

    // Attach to Python child processes as they start (default on). Read at
    // start(). Off, the launch says subProcess: false, so debugpy is not put
    // into children at all and they run as they would without a debugger.
    void setSubProcess(bool on) { subProcess_ = on; }
    bool subProcess() const { return subProcess_; }

    // The tree. On the root: its live children, oldest first (grandchildren
    // included: they are all the root's). On a child: empty.
    QList<DebugSession *> children() const;
    bool isChild() const { return root_ != nullptr; }
    DebugSession *root() { return root_ ? root_ : this; }
    // "Process 2920" for a child; the script or module's name for the root.
    QString label() const { return label_; }
    // The frames of the last stop, while Stopped; empty otherwise.
    QVector<StackFrame> lastFrames() const { return lastFrames_; }
    QString lastReason() const { return lastReason_; }
    // Running because of Step Over, Into or Out, not Continue: it will stop
    // again in a moment, so the panes stay with it (see MainWindow). True
    // until that stop is delivered with its frames, not merely announced.
    bool isStepping() const { return stepping_ && state_ == State::Running; }
    QString lastDescription() const { return lastDescription_; }
    QString toolsPython() const { return toolsPython_; }

    // Exception breakpoint filters debugpy offers: "raised", "uncaught",
    // "userUnhandled". Default {"uncaught"}.
    void setExceptionFilters(const QStringList &filters);

    // When set, debugpy is started with --log-to DIR and writes its own logs
    // there (one file per debugpy process: the debuggee, the adapter). For a
    // run that fails in the handshake, these say whether debugpy saw the
    // connection at all. debugpy's launcher writes the script's whole
    // environment into its log, so this is never on unless asked for.
    void setDebugpyLogDir(const QString &dir) { debugpyLogDir_ = dir; }

    // Run the script in a terminal the app provides, rather than with its
    // output coming back as output events. The launcher is called when debugpy
    // sends runInTerminal: start `args` in `cwd` with `env` ("KEY=VALUE",
    // applied on top of the app's environment) and return true, or false with
    // *error set. Read at start(): changing it mid-run affects the next run.
    // Without a launcher the setting is ignored.
    using TerminalLauncher =
        std::function<bool(const QStringList &args, const QString &cwd,
                           const QStringList &env, const QString &title, QString *error)>;
    void setTerminalLauncher(TerminalLauncher launcher) { launcher_ = std::move(launcher); }
    void setRunInTerminal(bool on) { runInTerminal_ = on; }
    bool runInTerminal() const { return runInTerminal_; }

    // Starts the run. Returns false (and emits errorOccurred) when it cannot
    // even launch; later failures arrive as errorOccurred + terminated.
    // Variables for the script, over pybenchide's own environment (the run
    // configuration's: src/envvars.h). Set on the adapter's environment,
    // which debugpy's launcher inherits, and added by the app when it starts
    // the launcher in a terminal tab. Never in a DAP message, so never in the
    // traffic log (see startLaunch). Read at start().
    void setExtraEnv(const QList<QPair<QString, QString>> &vars) { extraEnv_ = vars; }

    bool start(const QString &script, const QStringList &args = {},
               const QString &workingDir = QString());
    // python -m `module` under the debugger, in `workingDir` (required: it is
    // what puts the project's packages on sys.path). debugpy's "module" launch.
    bool startModule(const QString &module, const QStringList &args, const QString &workingDir);
    // Attach to a debugpy that is listening at host:port. The file at
    // `localRoot`/x.py here is `remoteRoot`/x.py there; an empty remoteRoot
    // means that the paths are the same.
    bool attachTo(const QString &host, int port, const QString &localRoot,
                  const QString &remoteRoot);
    bool isRemote() const { return remote_; }
    // How a remote session ended, by the time of terminated().
    enum class RemoteEnd { None, Detached, ProgramEnded, Lost };
    RemoteEnd remoteEnd() const { return remoteEnd_; }

    // Ends the run: DAP disconnect with terminateDebuggee, then a kill if the
    // process has not gone within two seconds.
    void stop();

    State state() const { return state_; }
    bool isActive() const { return state_ != State::Idle; }
    int stoppedThread() const { return thread_; }
    // The script's process id, from debugpy's process event; 0 before it
    // arrives. Stop kills it if it outlives the adapter's own termination.
    qint64 debuggeePid() const { return debuggeePid_; }

    // Lines are 1-based. Stored either way and sent now if the adapter is
    // configured, so breakpoints set before start() are sent at the handshake.
    // One per line: a second entry for a line already listed is dropped.
    void setBreakpoints(const QString &path, const QVector<SourceBreakpoint> &bps);
    // Plain breakpoints, no condition, hit count or log message.
    void setBreakpoints(const QString &path, const QVector<int> &lines);
    // So that setBreakpoints(path, {}) and (path, {3, 9}) pick the plain one.
    void setBreakpoints(const QString &path, std::initializer_list<int> lines) {
        setBreakpoints(path, QVector<int>(lines));
    }
    // The lines of each file's breakpoints, and the breakpoints themselves.
    QHash<QString, QVector<int>> breakpoints() const;
    QVector<SourceBreakpoint> sourceBreakpoints(const QString &path) const {
        return breakpoints_.value(normalizePath(path));
    }

    // Only meaningful while Stopped. Each is a no-op otherwise.
    void resume();
    void stepOver();
    void stepInto();
    void stepOut();
    // Continues until `line` (1-based) of `path`, or an earlier stop. DAP has
    // no request for it: a temporary breakpoint, set in this process only and
    // taken out at its next stop, wherever that is. It is asked for first,
    // and the program continues only if debugpy can stop there; otherwise
    // it stays paused and errorOccurred says why.
    void runTo(const QString &path, int line);
    // Only meaningful while Running.
    void pause();

    void scopes(int frameId, std::function<void(QVector<Variable>)> done);
    void variables(int ref, std::function<void(QVector<Variable>)> done);
    // context: "watch", "repl" or "hover".
    void evaluate(const QString &expression, int frameId, const QString &context,
                  std::function<void(EvalResult)> done);

    DapClient *client() { return &client_; }

    // A path as both sides compare it: absolute, symlinks resolved.
    static QString normalizePath(const QString &path);
    // A bare interpreter name ("python3") as the path that would run, with
    // the macOS fallbacks for an app started from the Dock (see the .cpp).
    // A path is returned as it is. The language server starts this way too.
    static QString interpreterPath(const QString &name);

Q_SIGNALS:
    void stateChanged(DebugSession::State state);
    void stopped(const QString &reason, const QString &description,
                 const QVector<DebugSession::StackFrame> &frames);
    void resumed();
    // `killed`: the process did not exit on its own; pybenchide killed it
    // (Stop, or cleanup after a failed handshake). exitCode is then the
    // signal number on Unix and means nothing about the script.
    void terminated(int exitCode, bool killed);
    // Debuggee stdout/stderr, and debugpy's own console messages.
    void output(const QString &text, bool isError);
    void errorOccurred(const QString &message);
    void breakpointsUpdated(const QString &path, const QVector<int> &requested,
                            const QVector<DebugSession::BreakpointResult> &results);
    // On the root: a child has been made and is attaching. Its signals are
    // its own (stopped, resumed, terminated...), except output and errors,
    // which come out of the root's. It is deleted after childEnded.
    void childStarted(DebugSession *child);
    void childEnded(DebugSession *child);

private:
    // Child mode: attach to `config` (startDebugging's configuration) through
    // a relay run by `relayPython`.
    bool startAttach(const QJsonObject &config, const QString &relayPython);
    // This session, or the one it is a child of, attached to a running program.
    bool isTreeRemote() const { return root_ ? root_->remote_ : remote_; }
    // On the root: answer startDebugging by making a child.
    bool addChild(const QJsonObject &config, QString *error);
    // On the root, as Stop begins: children send nothing new and end quietly.
    void beginTreeStop();
    int treePending() const;
    // Ends a child's relay now (the root has ended).
    void abandon();
    // The launch request: `kind` is "program" (a script path) or "module".
    bool startLaunch(const QString &kind, const QString &target, const QStringList &args,
                     const QString &cwd);
    void setState(State s);
    void onAdapterStarted();
    void onEvent(const QString &event, const QJsonObject &body);
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);
    void sendBreakpoints(const QString &path);
    void stepCommand(const QString &command);
    void clearRunTo();
    void finish();
    void sendDisconnect(bool terminateDebuggee);
    void killDebuggee();

    DapClient client_;
    QProcess process_;      // python -m debugpy.adapter; stdin/stdout carry DAP
    QTimer killTimer_;
    QTimer answerTimer_;     // attachTo(): something is there, but not debugpy
    QTimer graceTimer_;   // from disconnect's answer to closing stdin
    bool remote_ = false;    // attachTo(), rather than a launch
    RemoteEnd remoteEnd_ = RemoteEnd::None;
    // Stop waits here, briefly, for requests already sent to be answered
    // before it sends the disconnect (see stop()).
    QTimer drainTimer_;
    QElapsedTimer drainClock_;
    QStringDecoder errDecoder_{QStringDecoder::Utf8};
    QString python_;
    QStringList exceptionFilters_{"uncaught"};
    QHash<QString, QVector<SourceBreakpoint>> breakpoints_;
    // runTo()'s line, not in breakpoints_: nobody else sees it.
    QString runToPath_;
    int runToLine_ = 0;
    State state_ = State::Idle;
    // The launch request, built in start() and sent once initialize answers.
    QJsonObject launchArgs_;
    bool exited_ = false;  // the script ended on its own (exited event)
    bool configured_ = false;  // configurationDone sent
    bool finishing_ = false;   // stop() or the script's end: no new requests
    bool disconnectSent_ = false;  // one disconnect per run
    qint64 debuggeePid_ = 0;   // the script's process, from the "process" event
    int thread_ = 0;           // thread of the last stop
    // Each stopped event takes the next number, and a callback for an older
    // one drops its answer: an exception stop makes two round trips
    // (exceptionInfo, then stackTrace), so another thread's stop can be
    // answered first and must not be overwritten by it.
    quint64 stopGen_ = 0;
    bool stopPending_ = false;  // a stopped event whose stackTrace is not in yet
    QVector<int> threads_;     // live threads, for pause()
    int exitCode_ = 0;
    QString stderrTail_;       // last bit of stderr, for launch failures
    QString debugpyLogDir_;
    QString toolsPython_;
    bool justMyCode_ = true;
    TerminalLauncher launcher_;
    bool runInTerminal_ = false;
    QList<QPair<QString, QString>> extraEnv_;
    bool runningInTerminal_ = false;  // this run's choice, fixed at start()
    bool killed_ = false;

    // The tree.
    bool subProcess_ = true;
    bool subProcessThisRun_ = false;  // fixed at start()
    DebugSession *root_ = nullptr;    // set on a child
    QList<DebugSession *> children_;  // on the root
    QString adapterPython_;           // the root's, for the children's relays
    QString label_;
    bool quietEnd_ = false;  // a child of a stopping tree: no disconnect
    QVector<StackFrame> lastFrames_;
    bool stepping_ = false;
    QString lastReason_;
    QString lastDescription_;
};

Q_DECLARE_METATYPE(DebugSession::StackFrame)
