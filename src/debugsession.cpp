// src/debugsession.cpp
#include "debugsession.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcessEnvironment>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <sys/types.h>
#endif
#include <QStandardPaths>
#include <algorithm>

namespace {

// How long the adapter gets to exit after disconnect before it is killed.
// It normally goes in well under a second; the launcher it started kills the
// script on its way out.
constexpr int kKillAfterMs = 3000;
// How long Stop waits for answers to requests already in flight before it
// sends the disconnect anyway.
constexpr int kDrainMs = 500;
// After the disconnect answer, how long the adapter gets to finish its own
// handler and close its channel before stdin is closed (see sendDisconnect).
constexpr int kDisconnectGraceMs = 500;
// How long an attached port gets to answer as debugpy does.
constexpr int kAnswerMs = 15000;

// A child's transport: stdin/stdout here, TCP to the adapter's client
// listener there (see the header). Run under the tools interpreter, which
// has had to start Python already for the adapter, so it adds nothing new.
// Binary mode on Windows, where fd 1 would otherwise turn \n into \r\n and
// break the Content-Length framing. Exits when the adapter closes; stdin's
// end is passed on as a half-close, so a disconnect's answer still arrives.
const char *const kRelay = R"PY(import os, socket, sys, threading
if os.name == "nt":
    import msvcrt
    msvcrt.setmode(0, os.O_BINARY)
    msvcrt.setmode(1, os.O_BINARY)
try:
    s = socket.create_connection((sys.argv[1], int(sys.argv[2])), 10)
except OSError as e:
    sys.exit(e.strerror or str(e))
s.settimeout(None)
def up():
    while True:
        b = os.read(0, 65536)
        if not b:
            try:
                s.shutdown(socket.SHUT_WR)
            except OSError:
                pass
            return
        s.sendall(b)
threading.Thread(target=up, daemon=True).start()
while True:
    try:
        b = s.recv(65536)
    except OSError:
        b = b""
    if not b:
        break
    os.write(1, b)
os._exit(0)
)PY";

QVector<DebugSession::Variable> parseVariables(const QJsonArray &arr) {
    QVector<DebugSession::Variable> out;
    out.reserve(arr.size());
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        DebugSession::Variable var;
        var.name = o.value("name").toString();
        var.value = o.value("value").toString();
        var.type = o.value("type").toString();
        var.evaluateName = o.value("evaluateName").toString();
        var.ref = o.value("variablesReference").toInt();
        out.push_back(var);
    }
    return out;
}

// The interpreter to run, as a path. A bare name is looked up on PATH -- but
// on macOS an app started from Finder or the Dock gets launchd's PATH
// (/usr/bin:/bin:/usr/sbin:/sbin), not the shell's, so "python3" there is
// Apple's /usr/bin/python3: no debugpy, and not the Python anyone meant.
// When PATH turns up only that one, the usual install locations are tried
// before settling for it. Started from a terminal, PATH already has the
// right one (an activated venv included) and wins.
QString resolveInterpreter(const QString &name) {
    if (name.contains('/') || name.contains('\\')) return name;
    const QString onPath = QStandardPaths::findExecutable(name);
#ifdef Q_OS_MACOS
    if (onPath.isEmpty() || onPath.startsWith(QLatin1String("/usr/bin/"))) {
        const QString home = QDir::homePath();
        const QStringList dirs{QStringLiteral("/opt/homebrew/bin"),
                               QStringLiteral("/usr/local/bin"),
                               home + QStringLiteral("/.pyenv/shims"),
                               home + QStringLiteral("/.local/bin"),
                               QStringLiteral("/Library/Frameworks/Python.framework/Versions/Current/bin")};
        const QString found = QStandardPaths::findExecutable(name, dirs);
        if (!found.isEmpty()) return found;
    }
#endif
    return onPath.isEmpty() ? name : onPath;
}

QString failureText(const QJsonObject &response) {
    QString m = response.value("message").toString();
    const QString fmt =
        response.value("body").toObject().value("error").toObject().value("format").toString();
    if (!fmt.isEmpty()) m = fmt;
    return m.isEmpty() ? QStringLiteral("request failed") : m;
}

}  // namespace

QString DebugSession::interpreterPath(const QString &name) { return resolveInterpreter(name); }

DebugSession::DebugSession(QObject *parent) : QObject(parent) {
    qRegisterMetaType<DebugSession::StackFrame>();
#ifdef Q_OS_WIN
    python_ = "python";
#else
    python_ = "python3";
#endif
    killTimer_.setSingleShot(true);
    killTimer_.setInterval(kKillAfterMs);
    // A member, stopped in finish(): left running, it closed the stdin of a
    // session started right after this one.
    graceTimer_.setSingleShot(true);
    graceTimer_.setInterval(kDisconnectGraceMs);
    connect(&graceTimer_, &QTimer::timeout, this, [this] {
        if (process_.state() != QProcess::NotRunning) process_.closeWriteChannel();
    });
    answerTimer_.setSingleShot(true);
    answerTimer_.setInterval(kAnswerMs);
    connect(&answerTimer_, &QTimer::timeout, this, [this] {
        if (state_ != State::Starting || configured_ || finishing_) return;
        Q_EMIT errorOccurred(tr("no answer from %1. Is that debugpy's port?").arg(label_));
        stop();
    });
    drainTimer_.setInterval(20);
    connect(&drainTimer_, &QTimer::timeout, this, [this] {
        const bool drained = treePending() == 0;
        if (!drained && drainClock_.elapsed() < kDrainMs) return;
        drainTimer_.stop();
        if (client_.isConnected() && process_.state() == QProcess::Running)
            sendDisconnect(true);
        else if (process_.state() != QProcess::NotRunning)
            process_.kill();
        else
            finish();
    });
    // The last resort, after kKillAfterMs with no clean exit: the script
    // first, then the adapter. Killing only the adapter would orphan the
    // script, which runs under debugpy's launcher, not under the adapter.
    connect(&killTimer_, &QTimer::timeout, this, [this] {
        killDebuggee();
        if (process_.state() != QProcess::NotRunning) {
            if (!exited_ && !remote_) killed_ = true;
            process_.kill();
        }
    });

    connect(&client_, &DapClient::eventReceived, this, &DebugSession::onEvent);
    connect(&client_, &DapClient::disconnected, this, [this] {
        // The adapter going away with the process still up means the session
        // is over either way; make sure the process follows.
        if (state_ != State::Idle && !finishing_) stop();
    });
    connect(&client_, &DapClient::protocolError, this,
            [this](const QString &m) { Q_EMIT errorOccurred(tr("DAP: %1").arg(m)); });

    // debugpy asks for this only when initialize said it may: see
    // onAdapterStarted. The script is then started by its launcher, inside a
    // terminal tab, and its stdin is that terminal.
    client_.setReverseHandler(
        "runInTerminal", [this](const QJsonObject &a, QJsonObject *, QString *message) {
            if (!launcher_ || !runningInTerminal_) {
                *message = tr("not running in a terminal");
                return false;
            }
            QStringList args;
            for (const QJsonValue &v : a.value("args").toArray()) args << v.toString();
            QStringList env;
            const QJsonObject e = a.value("env").toObject();
            // A null value means "unset"; a pty session can only add to the
            // inherited environment, so those are left as they are.
            for (auto it = e.begin(); it != e.end(); ++it)
                if (!it.value().isNull()) env << it.key() + "=" + it.value().toString();
            // The run configuration's variables, which never went over the
            // wire (see startLaunch). Here the app starts the launcher, so
            // they are added the same way, last so that they win.
            for (const auto &p : std::as_const(extraEnv_)) env << p.first + "=" + p.second;
            QString err;
            if (!launcher_(args, a.value("cwd").toString(), env, a.value("title").toString(),
                           &err)) {
                *message = err.isEmpty() ? tr("could not start a terminal") : err;
                Q_EMIT errorOccurred(tr("run in terminal failed: %1").arg(*message));
                return false;
            }
            return true;  // processId is optional, and debugpy does not need it
        });

    // A Python child of the debuggee has started and debugpy is in it. Asked
    // only when initialize said so (subProcess on). Answered at once; the
    // child's own handshake goes over its own connection.
    client_.setReverseHandler(
        "startDebugging", [this](const QJsonObject &a, QJsonObject *, QString *message) {
            DebugSession *r = root();
            if (!r->subProcessThisRun_ || r->finishing_ || r->state_ == State::Idle) {
                *message = tr("not attaching to subprocesses");
                return false;
            }
            return r->addChild(a.value("configuration").toObject(), message);
        });

    // stdout is the DAP stream (DapClient reads it); stderr is the adapter's
    // own, where an interpreter without debugpy says so.
    process_.setReadChannel(QProcess::StandardOutput);
    connect(&process_, &QProcess::started, this, &DebugSession::onAdapterStarted);
    connect(&process_, &QProcess::readyReadStandardError, this, [this] {
        const QString s = errDecoder_.decode(process_.readAllStandardError());
        if (s.isEmpty()) return;
        stderrTail_ = (stderrTail_ + s).right(2000);
        Q_EMIT output(s, true);
    });
    connect(&process_, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus st) { onProcessFinished(code, st); });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        Q_EMIT errorOccurred(tr("could not start %1: %2").arg(python_, process_.errorString()));
        finish();
    });
}

DebugSession::~DebugSession() {
    // No signals out of a dying object: the window listening may be half gone.
    blockSignals(true);
    for (DebugSession *c : std::as_const(children_)) c->blockSignals(true);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

void DebugSession::setPython(const QString &python) {
    if (!python.trimmed().isEmpty()) python_ = python.trimmed();
}

QList<DebugSession *> DebugSession::children() const { return children_; }

void DebugSession::setExceptionFilters(const QStringList &filters) {
    exceptionFilters_ = filters;
    for (DebugSession *c : std::as_const(children_)) c->setExceptionFilters(filters);
    if (configured_)
        client_.request("setExceptionBreakpoints",
                        QJsonObject{{"filters", QJsonArray::fromStringList(filters)}});
}

QString DebugSession::normalizePath(const QString &path) {
    if (path.isEmpty()) return path;
    const QFileInfo fi(path);
    const QString c = fi.canonicalFilePath();
    return c.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : c;
}

void DebugSession::setState(State s) {
    if (state_ == s) return;
    state_ = s;
    Q_EMIT stateChanged(s);
}

bool DebugSession::start(const QString &script, const QStringList &args,
                         const QString &workingDir) {
    if (state_ != State::Idle) {
        Q_EMIT errorOccurred(tr("a session is already running"));
        return false;
    }
    const QFileInfo fi(script);
    if (!fi.isFile()) {
        Q_EMIT errorOccurred(tr("no such script: %1").arg(script));
        return false;
    }
    return startLaunch(QStringLiteral("program"), fi.absoluteFilePath(), args,
                       workingDir.isEmpty() ? fi.absolutePath() : workingDir);
}

bool DebugSession::startModule(const QString &module, const QStringList &args,
                               const QString &workingDir) {
    if (state_ != State::Idle) {
        Q_EMIT errorOccurred(tr("a session is already running"));
        return false;
    }
    if (module.trimmed().isEmpty() || workingDir.isEmpty()) {
        Q_EMIT errorOccurred(tr("a module run needs a module name and a working directory"));
        return false;
    }
    // debugpy's "module" launch: python -m <module>, with the working
    // directory first on sys.path.
    return startLaunch(QStringLiteral("module"), module.trimmed(), args, workingDir);
}

bool DebugSession::startLaunch(const QString &kind, const QString &target,
                               const QStringList &args, const QString &cwd) {
    const QString interpreter = resolveInterpreter(python_);
    const QString adapterPython =
        toolsPython_.trimmed().isEmpty() ? interpreter : resolveInterpreter(toolsPython_.trimmed());
    remote_ = false;
    remoteEnd_ = RemoteEnd::None;
    runningInTerminal_ = runInTerminal_ && bool(launcher_);
    subProcessThisRun_ = subProcess_;
    adapterPython_ = adapterPython;
    label_ = kind == QLatin1String("module") ? target : QFileInfo(target).fileName();

    QStringList argv{QStringLiteral("-m"), QStringLiteral("debugpy.adapter")};
    if (!debugpyLogDir_.isEmpty()) {
        QDir().mkpath(debugpyLogDir_);
        // The adapter passes this on to the launcher and the debuggee, so one
        // directory gets all four logs (adapter, launcher, server, pydevd).
        argv << "--log-dir" << debugpyLogDir_;
    }

    // What the adapter is asked to run. "python" is the interpreter for the
    // SCRIPT; the adapter runs under adapterPython, which is the same one
    // unless a tools interpreter is set. -Xfrozen_modules=off
    // silences debugpy's 3.11+ warning and keeps frozen stdlib modules from
    // hiding breakpoints; older interpreters ignore -X options they do not
    // know. internalConsole: output comes back as output events, and stdin is
    // not connected, so input() gets EOF instead of blocking.
    launchArgs_ = QJsonObject{
        {"name", "pybenchide"},
        {"type", "python"},
        {"request", "launch"},
        {kind, target},
        {"args", QJsonArray::fromStringList(args)},
        {"cwd", cwd},
        {"python", QJsonArray{interpreter}},
        {"pythonArgs", QJsonArray{QStringLiteral("-Xfrozen_modules=off")}},
        // internalConsole: output as output events. integratedTerminal: the
        // terminal shows it, so redirecting it as well would print it twice.
        {"console", runningInTerminal_ ? "integratedTerminal" : "internalConsole"},
        {"redirectOutput", !runningInTerminal_},
        {"justMyCode", justMyCode_},
        // After a step out of or over a call, Locals has "(return) name".
        {"showReturnValue", true},
        // debugpy's default is true; said either way so that off really is
        // off (children then get no debugpy at all).
        {"subProcess", subProcessThisRun_},
    };
    // pybenchide's own two, in the launch's "env": otherwise print() output
    // sits in a pipe buffer until the script ends, which in a debugger means
    // "until you stop stepping". Not if the configuration sets one itself:
    // its value is on the adapter (below), and "env" would override it.
    QJsonObject launchEnv;
    for (const char *k : {"PYTHONUNBUFFERED", "PYTHONIOENCODING"}) {
        bool configSets = false;
        for (const auto &p : std::as_const(extraEnv_))
            if (p.first == QLatin1String(k)) configSets = true;
        if (!configSets)
            launchEnv.insert(k, QLatin1String(k) == QLatin1String("PYTHONUNBUFFERED")
                                    ? QStringLiteral("1")
                                    : QStringLiteral("utf-8"));
    }
    launchArgs_.insert("env", launchEnv);

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONUNBUFFERED", "1");
    env.insert("PYTHONIOENCODING", "utf-8");
    // The run configuration's variables go on the ADAPTER's environment, not
    // in the launch request. debugpy's launcher starts from its own
    // environment (the adapter's, which it inherits) and adds the request's
    // "env" on top, so the script gets them either way -- but a request is
    // DAP traffic: it was shown in full by Log Debugger Traffic and copied
    // into every child's startDebugging configuration (a vault password from
    // an env file, in practice). Inherited variables are in no DAP message.
    // debugpy's own log files are another matter: its launcher writes the
    // script's whole environment there, inherited or not, which is why they
    // are a separate, off-by-default switch (Write debugpy Log Files). Run in
    // Terminal starts the launcher itself; the runInTerminal handler adds the
    // variables there.
    for (const auto &p : std::as_const(extraEnv_)) env.insert(p.first, p.second);
    process_.setProcessEnvironment(env);
    process_.setWorkingDirectory(cwd);
    process_.setProgram(adapterPython);
    process_.setArguments(argv);

    errDecoder_.resetState();
    stderrTail_.clear();
    lastFrames_.clear();
    runToPath_.clear();
    runToLine_ = 0;
    quietEnd_ = false;
    exitCode_ = 0;
    killed_ = false;
    exited_ = false;
    configured_ = false;
    finishing_ = false;
    disconnectSent_ = false;
    debuggeePid_ = 0;
    thread_ = 0;
    threads_.clear();
    ++stopGen_;
    stopPending_ = false;

    setState(State::Starting);
    // Said every run: "which python did it use" is the first question when
    // debugpy is missing, and on a Mac the answer is not the obvious one.
    Q_EMIT output(tr("[pybenchide] python: %1\n").arg(interpreter), false);
    if (adapterPython != interpreter)
        Q_EMIT output(tr("[pybenchide] debugpy from: %1\n").arg(adapterPython), false);
    if (!debugpyLogDir_.isEmpty())
        Q_EMIT output(tr("[pybenchide] debugpy logs: %1\n").arg(debugpyLogDir_), false);
    process_.start();
    return true;
}

bool DebugSession::attachTo(const QString &host, int port, const QString &localRoot,
                            const QString &remoteRoot) {
    if (state_ != State::Idle) {
        Q_EMIT errorOccurred(tr("a session is already running"));
        return false;
    }
    if (host.isEmpty() || port <= 0 || port > 65535) {
        Q_EMIT errorOccurred(tr("attaching needs an address: host:port"));
        return false;
    }
    remote_ = true;
    remoteEnd_ = RemoteEnd::None;
    runningInTerminal_ = false;
    subProcessThisRun_ = subProcess_;
    adapterPython_ = resolveInterpreter(toolsPython_.trimmed().isEmpty() ? python_ : toolsPython_.trimmed());
    label_ = QStringLiteral("%1:%2").arg(host).arg(port);
    debuggeePid_ = 0;
    lastFrames_.clear();
    runToPath_.clear();
    runToLine_ = 0;
    QJsonObject config{
        {"name", "pybenchide"},
        {"type", "python"},
        {"request", "attach"},
        {"connect", QJsonObject{{"host", host}, {"port", port}}},
        {"justMyCode", justMyCode_},
        {"redirectOutput", true},
        {"showReturnValue", true},
        {"subProcess", subProcessThisRun_},
#ifdef Q_OS_WIN
        // Whose paths ours are, for the mapping: theirs may be the other kind.
        {"clientOS", "windows"},
#else
        {"clientOS", "unix"},
#endif
    };
    if (!remoteRoot.trimmed().isEmpty() && !localRoot.isEmpty())
        config.insert("pathMappings",
                      QJsonArray{QJsonObject{{"localRoot", normalizePath(localRoot)},
                                             {"remoteRoot", remoteRoot.trimmed()}}});
    Q_EMIT output(tr("[pybenchide] attaching to %1\n").arg(label_), false);
    answerTimer_.start();
    return startAttach(config, adapterPython_);
}

bool DebugSession::addChild(const QJsonObject &config, QString *error) {
    const QJsonObject connect = config.value("connect").toObject();
    if (connect.value("port").toInt() <= 0) {
        *error = tr("startDebugging without a port to connect to");
        return false;
    }
    auto *child = new DebugSession(this);
    child->root_ = this;
    child->python_ = python_;
    child->toolsPython_ = toolsPython_;
    child->justMyCode_ = justMyCode_;
    child->exceptionFilters_ = exceptionFilters_;
    child->breakpoints_ = breakpoints_;
    child->debugpyLogDir_ = debugpyLogDir_;
    const qint64 pid = static_cast<qint64>(config.value("subProcessId").toDouble());
    child->label_ = pid > 0 ? tr("Process %1").arg(pid) : tr("Subprocess");
    child->debuggeePid_ = pid;
    // The child writes to the stdout and stderr it inherited, which the
    // root's launcher is already reading: with debugpy's redirect on in the
    // child as well, every line it printed came out twice. A remote one's go
    // where nobody here reads, so there the redirect is the only way.
    QJsonObject attach = config;
    attach.insert("redirectOutput", remote_);
    // On the same port, but at the address that got us here: see the header.
    if (remote_) attach.insert("connect", launchArgs_.value("connect"));
    // Into the root's Console: see the header.
    QObject::connect(child, &DebugSession::output, this, &DebugSession::output);
    QObject::connect(child, &DebugSession::errorOccurred, this,
                     [this, child](const QString &m) {
                         Q_EMIT errorOccurred(QStringLiteral("%1: %2").arg(child->label_, m));
                     });
    QObject::connect(child, &DebugSession::terminated, this, [this, child](int, bool) {
        if (!children_.removeOne(child)) return;
        Q_EMIT childEnded(child);
        child->deleteLater();
    });
    children_.append(child);
    Q_EMIT childStarted(child);
    if (!child->startAttach(attach, adapterPython_)) {
        *error = tr("could not start the relay for %1").arg(child->label_);
        return false;
    }
    return true;
}

bool DebugSession::startAttach(const QJsonObject &config, const QString &relayPython) {
    const QJsonObject connect = config.value("connect").toObject();
    launchArgs_ = config;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("PYTHONUNBUFFERED", "1");
    process_.setProcessEnvironment(env);
    process_.setProgram(relayPython);
    process_.setArguments({QStringLiteral("-u"), QStringLiteral("-c"), QString::fromUtf8(kRelay),
                           connect.value("host").toString(QStringLiteral("127.0.0.1")),
                           QString::number(connect.value("port").toInt())});
    errDecoder_.resetState();
    stderrTail_.clear();
    exitCode_ = 0;
    killed_ = false;
    exited_ = false;
    configured_ = false;
    finishing_ = false;
    disconnectSent_ = false;
    quietEnd_ = false;
    thread_ = 0;
    threads_.clear();
    ++stopGen_;
    stopPending_ = false;
    setState(State::Starting);
    process_.start();
    return true;
}

void DebugSession::beginTreeStop() {
    for (DebugSession *c : std::as_const(children_)) {
        c->finishing_ = true;
        c->quietEnd_ = true;
    }
}

int DebugSession::treePending() const {
    int n = client_.pendingCount();
    for (const DebugSession *c : children_) n += c->client_.pendingCount();
    return n;
}

void DebugSession::abandon() {
    finishing_ = true;
    quietEnd_ = true;
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        // Synchronous, so the root's terminated() comes after its children's.
        process_.waitForFinished(1000);
    }
    if (state_ != State::Idle) finish();
}

void DebugSession::onAdapterStarted() {
    if (state_ != State::Starting) return;
    // The pipe is usable the moment the process exists. initialize is
    // written now and read whenever the adapter's Python gets to it, so a
    // slow interpreter start is no race at all.
    client_.useDevice(&process_);
    const QJsonObject init{{"clientID", "pybenchide"},
                           {"clientName", "pybenchide"},
                           {"adapterID", "debugpy"},
                           {"pathFormat", "path"},
                           {"linesStartAt1", true},
                           {"columnsStartAt1", true},
                           {"supportsVariableType", true},
                           {"supportsRunInTerminalRequest", runningInTerminal_},
                           {"supportsStartDebuggingRequest", root()->subProcessThisRun_}};
    client_.request("initialize", init, [this](const QJsonObject &r) {
        if (!r.value("success").toBool()) {
            // onProcessFinished() says it, with the relay's reason.
            if (remote_ && finishing_) return;
            // Connected, sent initialize, lost the connection before any
            // answer: debugpy never spoke DAP to us at all. Not a protocol
            // disagreement -- something closed the socket.
            Q_EMIT errorOccurred(
                client_.isConnected()
                    ? tr("initialize failed: %1").arg(failureText(r))
                    : tr("the debug adapter went away before it answered initialize "
                         "(%1). Its stderr is above; Debug > Write debugpy Log Files "
                         "has debugpy write its own logs.")
                          .arg(client_.lastError().isEmpty() ? failureText(r)
                                                             : client_.lastError()));
            stop();
            return;
        }
        // Answered only after configurationDone; see the header. A child
        // attaches the same way, with startDebugging's configuration.
        const QString command = isChild() || remote_ ? QStringLiteral("attach") : QStringLiteral("launch");
        client_.request(command, launchArgs_, [this, command](const QJsonObject &a) {
            if (!a.value("success").toBool() && !finishing_) {
                Q_EMIT errorOccurred(tr("%1 failed: %2").arg(command, failureText(a)));
                stop();
            }
        });
    });
}

void DebugSession::sendBreakpoints(const QString &path) {
    QVector<SourceBreakpoint> list = breakpoints_.value(path);
    // runTo()'s line goes with them. On a line that has a breakpoint it
    // replaces it for now: that one may have a condition or only log. Its
    // answer is left out of what breakpointsUpdated reports when it is not
    // one of the user's.
    int extra = -1;
    if (runToLine_ > 0 && runToPath_ == path) {
        const SourceBreakpoint here{runToLine_, {}, {}, {}};
        const auto it = std::find_if(list.begin(), list.end(), [&](const SourceBreakpoint &b) {
            return b.line == runToLine_;
        });
        if (it != list.end()) {
            *it = here;
        } else {
            extra = int(list.size());
            list << here;
        }
    }
    const int runTo = runToPath_ == path ? runToLine_ : 0;
    QVector<int> lines;
    QJsonArray bps;
    for (const SourceBreakpoint &b : list) {
        lines << b.line;
        QJsonObject o{{"line", b.line}};
        // Only the fields that are set: an empty "condition" would be an
        // expression debugpy has to evaluate.
        if (!b.condition.trimmed().isEmpty()) o.insert("condition", b.condition.trimmed());
        if (!b.hitCondition.trimmed().isEmpty())
            o.insert("hitCondition", b.hitCondition.trimmed());
        if (!b.logMessage.isEmpty()) o.insert("logMessage", b.logMessage);
        bps.append(o);
    }
    const QJsonObject args{{"source", QJsonObject{{"path", path}}},
                           {"breakpoints", bps},
                           {"sourceModified", false}};
    client_.request("setBreakpoints", args, [this, path, lines, extra, runTo](const QJsonObject &r) {
        QVector<BreakpointResult> results;
        if (r.value("success").toBool()) {
            const QJsonArray arr = r.value("body").toObject().value("breakpoints").toArray();
            for (int i = 0; i < lines.size(); ++i) {
                BreakpointResult br;
                br.line = lines[i];
                if (i < arr.size()) {
                    const QJsonObject o = arr[i].toObject();
                    br.verified = o.value("verified").toBool();
                    br.line = o.value("line").toInt(lines[i]);
                    br.message = o.value("message").toString();
                }
                results.push_back(br);
            }
        } else {
            for (int l : lines) results.push_back(BreakpointResult{false, l, failureText(r)});
        }
        // The answer runTo() is waiting for; not one a later stop, a new
        // runTo() or the end of the run has overtaken.
        if (runTo > 0 && runTo == runToLine_ && runToPath_ == path && state_ == State::Stopped &&
            !finishing_) {
            const BreakpointResult at = results.value(int(lines.indexOf(runTo)));
            if (at.verified) {
                stepCommand(QStringLiteral("continue"));
            } else {
                clearRunTo();
                Q_EMIT errorOccurred(
                    at.message.contains(QLatin1String("excluded"))
                        ? tr("cannot run to line %1 of %2: it is library code. Turn on Debug, "
                             "Step Into Library Code, and start again")
                              .arg(runTo)
                              .arg(QFileInfo(path).fileName())
                        : tr("cannot run to line %1 of %2: %3")
                              .arg(runTo)
                              .arg(QFileInfo(path).fileName(),
                                   at.message.isEmpty() ? tr("the debugger cannot stop there")
                                                        : at.message.simplified()));
            }
        }
        QVector<int> asked = lines;
        if (extra >= 0) {
            asked.removeAt(extra);
            results.removeAt(extra);
        }
        Q_EMIT breakpointsUpdated(path, asked, results);
    });
}

QHash<QString, QVector<int>> DebugSession::breakpoints() const {
    QHash<QString, QVector<int>> out;
    for (auto it = breakpoints_.cbegin(); it != breakpoints_.cend(); ++it) {
        QVector<int> lines;
        for (const SourceBreakpoint &b : it.value()) lines << b.line;
        out.insert(it.key(), lines);
    }
    return out;
}

void DebugSession::setBreakpoints(const QString &path, const QVector<int> &lines) {
    QVector<SourceBreakpoint> bps;
    for (int l : lines) bps.append(SourceBreakpoint{l, {}, {}, {}});
    setBreakpoints(path, bps);
}

void DebugSession::setBreakpoints(const QString &path, const QVector<SourceBreakpoint> &bps) {
    const QString key = normalizePath(path);
    QVector<SourceBreakpoint> sorted = bps;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const SourceBreakpoint &a, const SourceBreakpoint &b) {
                         return a.line < b.line;
                     });
    sorted.erase(std::unique(sorted.begin(), sorted.end(),
                             [](const SourceBreakpoint &a, const SourceBreakpoint &b) {
                                 return a.line == b.line;
                             }),
                 sorted.end());
    // An empty list is kept, not removed: it still has to be SENT, or the
    // adapter keeps the breakpoints the file had before.
    breakpoints_.insert(key, sorted);
    if (configured_ && client_.isConnected()) sendBreakpoints(key);
    // Every child gets the same set: a breakpoint means the line, whichever
    // process reaches it.
    for (DebugSession *c : std::as_const(children_)) c->setBreakpoints(key, sorted);
}

void DebugSession::onEvent(const QString &event, const QJsonObject &body) {
    if (event == "initialized") {
        configured_ = true;
        answerTimer_.stop();
        for (auto it = breakpoints_.cbegin(); it != breakpoints_.cend(); ++it)
            sendBreakpoints(it.key());
        client_.request("setExceptionBreakpoints",
                        QJsonObject{{"filters", QJsonArray::fromStringList(exceptionFilters_)}});
        client_.request("configurationDone", QJsonObject{}, [this](const QJsonObject &r) {
            if (!r.value("success").toBool()) {
                Q_EMIT errorOccurred(tr("configurationDone failed: %1").arg(failureText(r)));
                return;
            }
            // A stop can beat this response; do not overwrite it.
            if (state_ == State::Starting) setState(State::Running);
        });
    } else if (event == "stopped") {
        // stepping_ stays set until the stop is delivered, below. Between
        // debugpy's event and the stackTrace answer the session is neither
        // Stopped nor stepping, and another process's stop landing there
        // took the panes from the one being stepped (seen on Windows CI with
        // a multiprocessing pool: the second worker's stackTrace answer beat
        // the stepped worker's).
        const int tid = body.value("threadId").toInt(thread_);
        const QString reason = body.value("reason").toString();
        clearRunTo();
        QString desc = body.value("description").toString();
        if (desc.isEmpty()) desc = body.value("text").toString();
        thread_ = tid;
        // The newest stop wins. Its number goes into every callback below,
        // and an answer for an older one is dropped: see stopGen_.
        const quint64 gen = ++stopGen_;
        stopPending_ = true;
        // For an exception, debugpy's description is only the message
        // ("division by zero"); exceptionInfo adds the type. Asked first so
        // stopped() carries the whole thing.
        auto withDescription = [this, tid, reason, gen](QString desc) {
            // A stop that raced a Stop, or one a newer stop or a continued
            // has replaced: nothing to show.
            if (finishing_ || gen != stopGen_) return;
            const QJsonObject args{{"threadId", tid}, {"startFrame", 0}, {"levels", 200}};
            client_.request("stackTrace", args, [this, reason, desc, gen](const QJsonObject &r) {
            if (finishing_ || gen != stopGen_) return;
            stopPending_ = false;
            QVector<StackFrame> frames;
            const QJsonArray arr = r.value("body").toObject().value("stackFrames").toArray();
            for (const QJsonValue &v : arr) {
                const QJsonObject o = v.toObject();
                StackFrame f;
                f.id = o.value("id").toInt();
                f.name = o.value("name").toString();
                f.path = normalizePath(o.value("source").toObject().value("path").toString());
                f.line = o.value("line").toInt();
                f.column = o.value("column").toInt();
                frames.push_back(f);
            }
            lastFrames_ = frames;
            lastReason_ = reason;
            lastDescription_ = desc;
            stepping_ = false;
            setState(State::Stopped);
            Q_EMIT stopped(reason, desc, frames);
            });
        };
        if (reason == "exception") {
            client_.request("exceptionInfo", QJsonObject{{"threadId", tid}},
                            [withDescription, desc](const QJsonObject &r) {
                                const QJsonObject b = r.value("body").toObject();
                                const QString id = b.value("exceptionId").toString();
                                QString d = b.value("description").toString();
                                if (d.isEmpty()) d = desc;
                                withDescription(id.isEmpty() ? d : id + ": " + d);
                            });
        } else {
            withDescription(desc);
        }
    } else if (event == "continued") {
        // DAP: without allThreadsContinued only threadId went on. Another
        // thread going on leaves this stop as it is.
        const bool all = body.value("allThreadsContinued").toBool(false);
        if (!all && body.value("threadId").toInt(thread_) != thread_) return;
        // A stop whose stackTrace is not in yet is over before it was shown:
        // drop its answer, or the panes would show a paused program that runs.
        ++stopGen_;
        if (stopPending_) {
            stopPending_ = false;
            stepping_ = false;
        }
        if (state_ == State::Stopped) {
            lastFrames_.clear();
            setState(State::Running);
            Q_EMIT resumed();
        }
    } else if (event == "thread") {
        const int tid = body.value("threadId").toInt();
        if (body.value("reason").toString() == "started") {
            if (!threads_.contains(tid)) threads_.push_back(tid);
        } else {
            threads_.removeAll(tid);
        }
    } else if (event == "output") {
        const QString cat = body.value("category").toString();
        if (cat == "telemetry") return;
        Q_EMIT output(body.value("output").toString(), cat == "stderr");
    } else if (event == "process") {
        debuggeePid_ = static_cast<qint64>(body.value("systemProcessId").toDouble());
        if (isChild() && debuggeePid_ > 0) label_ = tr("Process %1").arg(debuggeePid_);
    } else if (event == "exited") {
        exitCode_ = body.value("exitCode").toInt();
        exited_ = true;
    } else if (event == "terminated") {
        // The script is done. The adapter waits for the client to say
        // goodbye; then stdin is closed, it exits, and finished() ends the
        // session. The kill timer covers an adapter that lingers. After a
        // Stop the goodbye is already on its way: sending a second one only
        // made the adapter answer twice.
        if (remote_ && remoteEnd_ == RemoteEnd::None) remoteEnd_ = RemoteEnd::ProgramEnded;
        finishing_ = true;
        if (quietEnd_ || (root_ && root_->finishing_)) {
            // A child of a tree being stopped: the root's disconnect is
            // ending it. Close the relay rather than say goodbye.
            if (process_.state() != QProcess::NotRunning) process_.closeWriteChannel();
            if (!killTimer_.isActive()) killTimer_.start();
        } else {
            sendDisconnect(false);
        }
    }
}

void DebugSession::stepCommand(const QString &command) {
    if (state_ != State::Stopped || finishing_) return;
    client_.request(command, QJsonObject{{"threadId", thread_}});
    stepping_ = command != QLatin1String("continue");
    lastFrames_.clear();
    setState(State::Running);
    Q_EMIT resumed();
}

void DebugSession::resume() { stepCommand("continue"); }
void DebugSession::stepOver() { stepCommand("next"); }
void DebugSession::stepInto() { stepCommand("stepIn"); }
void DebugSession::stepOut() { stepCommand("stepOut"); }

void DebugSession::runTo(const QString &path, int line) {
    if (state_ != State::Stopped || finishing_ || line <= 0) return;
    const QString key = normalizePath(path);
    // Asked twice before the first was answered: the last one counts.
    if (!runToPath_.isEmpty() && runToPath_ != key) clearRunTo();
    runToPath_ = key;
    runToLine_ = line;
    sendBreakpoints(key);  // continues when it is answered
}

void DebugSession::clearRunTo() {
    if (runToLine_ <= 0) return;
    const QString path = runToPath_;
    runToPath_.clear();
    runToLine_ = 0;
    if (configured_ && !finishing_ && client_.isConnected()) sendBreakpoints(path);
}

void DebugSession::pause() {
    if (state_ != State::Running || finishing_) return;
    const int tid = threads_.isEmpty() ? thread_ : threads_.first();
    client_.request("pause", QJsonObject{{"threadId", tid}});
}

void DebugSession::scopes(int frameId, std::function<void(QVector<Variable>)> done) {
    // Nothing new goes out once the run is ending. A request sent after the
    // disconnect reaches an adapter whose server is already gone, and debugpy
    // answers it with a NoMoreMessages traceback on stderr -- which the Console
    // showed after every Stop that came while the variables were loading.
    if (finishing_) {
        if (done) done({});
        return;
    }
    client_.request("scopes", QJsonObject{{"frameId", frameId}},
                    [done](const QJsonObject &r) {
                        QVector<Variable> out;
                        const QJsonArray arr =
                            r.value("body").toObject().value("scopes").toArray();
                        for (const QJsonValue &v : arr) {
                            const QJsonObject o = v.toObject();
                            Variable s;
                            s.name = o.value("name").toString();
                            s.ref = o.value("variablesReference").toInt();
                            out.push_back(s);
                        }
                        if (done) done(out);
                    });
}

void DebugSession::variables(int ref, std::function<void(QVector<Variable>)> done) {
    if (finishing_) {
        if (done) done({});
        return;
    }
    client_.request("variables", QJsonObject{{"variablesReference", ref}},
                    [done](const QJsonObject &r) {
                        if (done)
                            done(parseVariables(
                                r.value("body").toObject().value("variables").toArray()));
                    });
}

void DebugSession::evaluate(const QString &expression, int frameId, const QString &context,
                            std::function<void(EvalResult)> done) {
    if (finishing_) {
        EvalResult e;
        e.result = tr("the run is ending");
        if (done) done(e);
        return;
    }
    QJsonObject args{{"expression", expression}, {"context", context}};
    if (frameId > 0) args.insert("frameId", frameId);
    client_.request("evaluate", args, [done](const QJsonObject &r) {
        EvalResult e;
        e.ok = r.value("success").toBool();
        const QJsonObject b = r.value("body").toObject();
        if (e.ok) {
            e.result = b.value("result").toString();
            e.type = b.value("type").toString();
            e.ref = b.value("variablesReference").toInt();
        } else {
            e.result = failureText(r);
        }
        if (done) done(e);
    });
}

void DebugSession::stop() {
    if (state_ == State::Idle) return;
    // A script that already ended on its own was not stopped by anyone.
    if (!exited_ && !remote_) killed_ = true;
    if (remote_ && configured_ && remoteEnd_ == RemoteEnd::None) remoteEnd_ = RemoteEnd::Detached;
    // Already on its way out.
    if (finishing_ && (killTimer_.isActive() || drainTimer_.isActive())) return;
    finishing_ = true;
    beginTreeStop();
    if (client_.isConnected() && process_.state() == QProcess::Running) {
        // In this order: let requests already sent be answered; disconnect
        // with terminateDebuggee; wait for its answer (or the adapter's exit)
        // before closing the stream; kill only what is still running when the
        // timer runs out.
        //
        // The first step because a request debugpy holds when the disconnect
        // arrives (the scopes a breakpoint stop asks for, say) goes to a
        // debuggee that is being ended, and debugpy prints a NoMoreMessages
        // traceback for it -- often on Windows. finishing_ already keeps
        // anything new from going out; this lets what is out come back, for
        // up to kDrainMs.
        if (treePending() > 0 && !disconnectSent_) {
            drainClock_.start();
            drainTimer_.start();
            return;
        }
        sendDisconnect(true);
    } else if (process_.state() != QProcess::NotRunning) {
        process_.kill();
    } else {
        finish();
    }
}

void DebugSession::onProcessFinished(int exitCode, QProcess::ExitStatus status) {
    if (status == QProcess::CrashExit && !exited_ && !remote_) killed_ = true;
    // Decided BEFORE the stream is closed: closing it emits disconnected(),
    // whose handler would otherwise stop() and finish() the session first.
    const bool diedEarly = state_ == State::Starting && !configured_ && !finishing_;
    finishing_ = true;
    // The rest of the DAP stream first -- the exited event and the disconnect
    // response can be sitting in the pipe -- then the adapter's stderr.
    client_.deviceClosed(tr("the debug adapter exited (code %1)").arg(exitCode));
    // Neither asked for nor announced, in what was still in the pipe either.
    if (remote_ && !diedEarly && remoteEnd_ == RemoteEnd::None) remoteEnd_ = RemoteEnd::Lost;
    const QString err = errDecoder_.decode(process_.readAllStandardError());
    if (!err.isEmpty()) {
        stderrTail_ = (stderrTail_ + err).right(2000);
        if (!(remote_ && diedEarly)) Q_EMIT output(err, true);  // said below
    }
    if (diedEarly && remote_) {
        const QString why = stderrTail_.trimmed();
        Q_EMIT errorOccurred(
            why.isEmpty() ? tr("%1 closed the connection. Is debugpy listening there?").arg(label_)
                          : tr("could not attach to %1: %2").arg(label_, why));
    } else if (diedEarly && isChild()) {
        // Usually a worker that came and went before its attach; worth a
        // line, not an alarm.
        const QString why = stderrTail_.trimmed();
        Q_EMIT errorOccurred(tr("did not attach%1")
                                 .arg(why.isEmpty() ? QString() : QStringLiteral(": ") + why));
    } else if (diedEarly) {
        QString why = stderrTail_.trimmed();
        // "No module named debugpy" from a shim, "No module named 'debugpy'"
        // from python -m debugpy.adapter itself.
        if (why.contains("No module named") && why.contains("debugpy"))
            why = tr("debugpy is not installed for %1 (use Help > Set Up Python Tools, or %1 -m pip install debugpy)")
                      .arg(process_.program());
        Q_EMIT errorOccurred(tr("the debuggee exited before the debugger attached: %1")
                                 .arg(why.isEmpty() ? tr("exit code %1").arg(exitCode) : why));
    }
    // The script's exit code is the exited event's. Without one (it never
    // ran, or was killed) the adapter's is the best there is.
    if (!exited_) exitCode_ = remote_ ? 0 : exitCode;
    finish();
}

void DebugSession::sendDisconnect(bool terminateDebuggee) {
    if (!disconnectSent_ && client_.isConnected()) {
        disconnectSent_ = true;
        QJsonObject args;
        if (terminateDebuggee && !remote_) args.insert("terminateDebuggee", true);
        // Only the answer closes stdin: closing it sooner ends the adapter
        // before it has finished ending the script. And not at once: debugpy
        // (1.8.23, adapter/clients.py disconnect_request) answers, THEN stops
        // its servers, which sends one more debugpySockets event, then closes
        // the channel itself. Closed in between, that event hit a closed
        // stream and the adapter printed a NoMoreMessages traceback (Windows
        // CI, about 1 Stop in 7). So stdin is closed only if the adapter is
        // still there after kDisconnectGraceMs; usually it has gone by then.
        client_.request("disconnect", args, [this](const QJsonObject &) { graceTimer_.start(); });
    }
    if (!killTimer_.isActive()) killTimer_.start();
}

void DebugSession::killDebuggee() {
    // Another machine's process id, which here is some other program's.
    if (isTreeRemote()) return;
    if (debuggeePid_ <= 0) return;
#ifdef Q_OS_UNIX
    // Still the script's? Within kKillAfterMs of its own exit a pid is not
    // reused in practice; a kill(0) probe keeps this from reporting an error
    // for one that has gone.
    if (::kill(static_cast<pid_t>(debuggeePid_), 0) == 0) {
        if (!exited_) killed_ = true;
        ::kill(static_cast<pid_t>(debuggeePid_), SIGKILL);
    }
#endif
    // Windows: not built yet. TerminateProcess on OpenProcess(pid) is the
    // equivalent when it is.
    debuggeePid_ = 0;
}

void DebugSession::finish() {
    if (state_ == State::Idle) return;
    // The root's end is the tree's: whatever is left of its children goes
    // first, so the window hears of them before it hears of the root.
    for (DebugSession *c : QList<DebugSession *>(children_)) c->abandon();
    killTimer_.stop();
    drainTimer_.stop();
    graceTimer_.stop();
    answerTimer_.stop();
    client_.disconnectFromAdapter();
    configured_ = false;
    threads_.clear();
    thread_ = 0;
    lastFrames_.clear();
    stepping_ = false;
    setState(State::Idle);
    Q_EMIT terminated(exitCode_, killed_);
}
