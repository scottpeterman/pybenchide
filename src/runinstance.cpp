// src/runinstance.cpp
#include "runinstance.h"

#include "terminaltab.h"

RunInstance::RunInstance(const QString &key, const QString &title, QObject *parent)
    : QObject(parent), key_(key), title_(title) {}

RunInstance::~RunInstance() {
    // The engines are children and go with this object; their processes are
    // ended by their own destructors. Nothing is reported on the way out.
    if (debug_) debug_->disconnect(this);
    if (run_) run_->disconnect(this);
}

void RunInstance::prepare(Mode m) {
    if (isActive()) return;
    mode_ = m;
    for (AnsiStrip &a : strip_) a.reset();
    if (m == Mode::Debug && !debug_) {
        debug_ = new DebugSession(this);
        // The run's state is the tree's (see state()), so any process's
        // change is reported as the run's.
        connect(debug_, &DebugSession::stateChanged, this,
                [this] { Q_EMIT stateChanged(state()); });
        connect(debug_, &DebugSession::childStarted, this, [this](DebugSession *c) {
            connect(c, &DebugSession::stateChanged, this,
                    [this] { Q_EMIT stateChanged(state()); });
            Q_EMIT processAdded(c);
        });
        connect(debug_, &DebugSession::childEnded, this, [this](DebugSession *c) {
            const bool wasFocus = focus_ == c;
            if (wasFocus) focus_ = nullptr;
            c->disconnect(this);
            Q_EMIT processRemoved(c, wasFocus);
            Q_EMIT stateChanged(state());
        });
        connect(debug_, &DebugSession::output, this, &RunInstance::passOutput);
        connect(debug_, &DebugSession::errorOccurred, this, &RunInstance::errorOccurred);
        connect(debug_, &DebugSession::terminated, this, &RunInstance::terminated);
    } else if (m == Mode::Run && !run_) {
        run_ = new RunProcess(this);
        connect(run_, &RunProcess::stateChanged, this, &RunInstance::stateChanged);
        connect(run_, &RunProcess::output, this, &RunInstance::passOutput);
        connect(run_, &RunProcess::errorOccurred, this, &RunInstance::errorOccurred);
        connect(run_, &RunProcess::terminated, this, &RunInstance::terminated);
    }
}

void RunInstance::passOutput(const QString &text, bool isError) {
    const QString t = strip_[isError].feed(text);
    if (!t.isEmpty()) Q_EMIT output(t, isError);
}

QList<DebugSession *> RunInstance::processes() const {
    if (!isDebug() || !debug_) return {};
    QList<DebugSession *> out{debug_};
    out += debug_->children();
    return out;
}

DebugSession *RunInstance::activeSession() const {
    if (!isDebug()) return nullptr;
    if (focus_ && focus_->isActive()) return focus_;
    return debug_;
}

DebugSession *RunInstance::pausedProcess() const {
    DebugSession *a = activeSession();
    if (a && a->state() == DebugSession::State::Stopped) return a;
    for (DebugSession *d : processes())
        if (d->state() == DebugSession::State::Stopped) return d;
    return nullptr;
}

bool RunInstance::startModule(const QString &module, const QStringList &args,
                              const QString &cwd) {
    script_.clear();
    module_ = module;
    focus_ = nullptr;
    stopRequested = false;
    frames.clear();
    selectedFrame = 0;
    if (mode_ == Mode::Debug) return debug_ && debug_->startModule(module, args, cwd);
    return run_ && run_->startModule(module, args, cwd);
}

bool RunInstance::start(const QString &script, const QStringList &args, const QString &cwd) {
    script_ = script;
    module_.clear();
    focus_ = nullptr;
    stopRequested = false;
    frames.clear();
    selectedFrame = 0;
    if (mode_ == Mode::Debug) return debug_ && debug_->start(script, args, cwd);
    return run_ && run_->start(script, args, cwd);
}

bool RunInstance::attachTo(const QString &host, int port, const QString &localRoot,
                           const QString &remoteRoot) {
    script_.clear();
    module_.clear();
    focus_ = nullptr;
    stopRequested = false;
    frames.clear();
    selectedFrame = 0;
    return mode_ == Mode::Debug && debug_ && debug_->attachTo(host, port, localRoot, remoteRoot);
}

void RunInstance::stop() {
    if (!isActive()) return;
    stopRequested = true;
    if (mode_ == Mode::Debug) {
        if (debug_) debug_->stop();
    } else if (run_) {
        run_->stop();
    }
}

DebugSession::State RunInstance::state() const {
    if (mode_ == Mode::Debug) {
        if (!debug_) return DebugSession::State::Idle;
        // Paused if any process is: the tab's icon, the state label and
        // Resume all mean "something here is waiting for you".
        if (debug_->state() == DebugSession::State::Running && pausedProcess())
            return DebugSession::State::Stopped;
        return debug_->state();
    }
    return run_ ? run_->state() : DebugSession::State::Idle;
}
