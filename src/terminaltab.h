// src/terminaltab.h
//
// One tab of the bottom panel holding a process on a pseudo-terminal: a
// local shell, or a script started for debugpy's runInTerminal. anytermqt's
// qtpyte::TerminalWidget shows it and a qtpyte::PtySession runs it, both
// used as anytermqt ships them.
//
// WORKING DIRECTORY WITHOUT CHANGING anytermqt: PtySession::start() takes no
// directory, but both of its backends create the child inside start() (a
// forkpty() on POSIX, CreateProcessW with a null lpCurrentDirectory for
// ConPTY), and a child inherits its parent's working directory. So start()
// here sets the app's working directory, starts the session and puts it back,
// all on the calling (UI) thread. The working directory is the whole
// process's: code that runs on another thread must use absolute paths, as the
// project tree's listing worker does.
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QWidget>

namespace acedqt {
class Palette;
}
namespace qtpyte {
class PtySession;
class TerminalWidget;
}

class TerminalTab : public QWidget {
    Q_OBJECT

public:
    explicit TerminalTab(QWidget *parent = nullptr);
    // Ends the process if it is still running.
    ~TerminalTab() override;

    // Starts `program` in `cwd` (the app's own directory if empty). `env`
    // entries are "KEY=VALUE" on top of the app's environment. False, with
    // *error set, if the directory cannot be entered or the process not
    // started.
    bool start(const QString &program, const QStringList &args, const QStringList &env,
               const QString &cwd, QString *error = nullptr);

    // Bytes to the process, as if typed.
    void send(const QByteArray &data);
    void terminate();
    bool running() const;
    bool hasExited() const { return exited_; }
    int exitCode() const { return exitCode_; }
    QString workingDirectory() const { return cwd_; }

    // Colours from the editor's palette, so the terminal matches the editor
    // in light and dark. The ANSI colours that vanish on a light background
    // (yellow, white) are darkened there.
    void setColors(const acedqt::Palette &p, bool dark);
    static void applyColors(qtpyte::TerminalWidget *term, const acedqt::Palette &p, bool dark);
    void setTerminalFont(const QFont &font);

    qtpyte::TerminalWidget *terminal() const { return term_; }
    // The visible screen and the scrollback, as text. For tests.
    QString text() const;

    // The shell a terminal tab runs: $SHELL (or /bin/sh) as a login shell on
    // macOS, where a bundle started from the Dock has launchd's PATH and only
    // the login profile puts the user's back; $SHELL as an interactive shell
    // elsewhere; %ComSpec% (or cmd.exe) on Windows.
    static void defaultShell(QString *program, QStringList *args);
    // The venv `python` belongs to (its pyvenv.cfg one folder above bin/ or
    // Scripts\), or empty. Not resolved through symlinks: a venv's python is
    // usually a link to the base interpreter.
    static QString venvForPython(const QString &python);
    // The line that activates `venv` in `shell`, without the Enter. Empty for
    // a shell it does not know how to activate in.
    static QString activationCommand(const QString &shell, const QString &venv);

Q_SIGNALS:
    void finished(int exitCode);

private:
    qtpyte::TerminalWidget *term_ = nullptr;
    qtpyte::PtySession *session_ = nullptr;
    QString cwd_;
    bool started_ = false;
    bool exited_ = false;
    int exitCode_ = 0;
};
