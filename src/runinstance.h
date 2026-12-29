// src/runinstance.h
//
// One run configuration's place in the window: the tab in the bottom panel
// that shows its output, and whatever is running it now -- a RunProcess for
// Run, a DebugSession for Debug. PyCharm's Run and Debug tool windows work
// the same way: one tab per configuration, reused by its next run, several
// of them running side by side.
//
// The key is what makes two starts "the same thing": the run configuration's
// name in a project, the script's path without one. Starting a key that is
// already running asks to stop and rerun it instead of starting a second.
//
// The engines are made on first use and kept, so a configuration that has
// been both run and debugged has both; mode() says which one the current or
// last run used. The window owns the widgets; this class only holds them.
#pragma once

#include "ansistrip.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVector>

#include "debugsession.h"
#include "runprocess.h"

class QLineEdit;
class OutputLinks;
class QPlainTextEdit;
class QWidget;
class TerminalTab;

class RunInstance : public QObject {
    Q_OBJECT

public:
    enum class Mode { Run, Debug };
    Q_ENUM(Mode)

    RunInstance(const QString &key, const QString &title, QObject *parent = nullptr);
    ~RunInstance() override;

    QString key() const { return key_; }
    QString title() const { return title_; }
    void setTitle(const QString &t) { title_ = t; }
    Mode mode() const { return mode_; }
    bool isDebug() const { return mode_ == Mode::Debug; }

    // Sets the mode for the next start and makes its engine, connected to
    // this object's signals. Only while idle.
    void prepare(Mode m);
    // The engines; null until first prepared. debugSession() is the one the
    // window's debug panes talk to when this instance is selected.
    DebugSession *debugSession() const { return isDebug() ? debug_ : nullptr; }
    RunProcess *runProcess() const { return mode_ == Mode::Run ? run_ : nullptr; }
    DebugSession *anyDebugSession() const { return debug_; }  // regardless of mode

    // THE PROCESSES OF A DEBUG RUN. The root session and, with Attach to
    // Subprocesses on, one session per Python child (see debugsession.h).
    // The focus is the process the debug panes show and the step buttons,
    // Evaluate and the REPL talk to: whichever paused last, or the one picked
    // in the Call Stack's process box. Null focus means the root.
    QList<DebugSession *> processes() const;
    DebugSession *activeSession() const;
    void setFocus(DebugSession *d) { focus_ = d; }
    // A paused process of this run, the focus first; null when none is.
    DebugSession *pausedProcess() const;

    bool start(const QString &script, const QStringList &args, const QString &cwd);
    // python -m `module`, in `cwd`.
    bool startModule(const QString &module, const QStringList &args, const QString &cwd);
    // See DebugSession::attachTo(). Debug only.
    bool attachTo(const QString &host, int port, const QString &localRoot,
                  const QString &remoteRoot);
    void stop();
    DebugSession::State state() const;
    bool isActive() const { return state() != DebugSession::State::Idle; }

    // What the run is running, for the library check and the terminal tab's
    // name: a script's path, or for a module run, empty and module() set.
    QString script() const { return script_; }
    QString module() const { return module_; }

    // The last stop's frames, kept so that selecting this instance again
    // shows where it is paused.
    QVector<DebugSession::StackFrame> frames;
    int selectedFrame = 0;
    // The Python and Args fields as this run started with them, put back if
    // they changed under it (see MainWindow::onInstanceIdle).
    QString startPython;
    QString startArgs;
    bool fieldsSet = false;
    // Stop was pressed: the terminal tab's ending says "stopped".
    bool stopRequested = false;
    // The tab was closed while it ran: deleted once the run has ended.
    bool closing = false;

    // The widgets, owned by the panel.
    QWidget *box = nullptr;              // the tab
    QPlainTextEdit *console = nullptr;   // output and the debugger's messages
    OutputLinks *links = nullptr;        // the files its tracebacks name
    QLineEdit *repl = nullptr;           // evaluate in the paused frame; Debug only
    QPointer<TerminalTab> terminal;      // Run in Terminal's tab, if any

Q_SIGNALS:
    void stateChanged(DebugSession::State state);
    void output(const QString &text, bool isError);
    void errorOccurred(const QString &message);
    void terminated(int exitCode, bool killed);
    // A child process has joined or left the run. `wasFocus`: the panes were
    // showing it, and the focus is back on the root.
    void processAdded(DebugSession *child);
    void processRemoved(DebugSession *child, bool wasFocus);

private:
    QString key_;
    QString title_;
    QString script_;
    QString module_;
    Mode mode_ = Mode::Debug;
    DebugSession *debug_ = nullptr;
    RunProcess *run_ = nullptr;
    QPointer<DebugSession> focus_;
    AnsiStrip strip_[2];  // stdout's and stderr's

    void passOutput(const QString &text, bool isError);
};
