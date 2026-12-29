// src/instances.h
//
// A window is a process: File > New Window starts pybenchide again, so one
// that hangs or crashes takes no other project, run or debug session with it.
//
// A project is open in one of them at a time. Its tabs, watches and settings
// are saved in its own folder, and the last window closed would undo what the
// other had saved. The window that has it listens on a local socket named
// after it; another asked to open it finds that out by connecting, and asks
// it to come forward instead. Nothing is left behind by a crash: a socket
// that nobody listens on does not answer.
#pragma once

#include <QLocalServer>
#include <QObject>
#include <QString>
#include <QStringList>
#include <memory>

namespace instances {

struct Command {
    QString program;
    QStringList args;
};
// What starts another window, with `folder` as its project, or none.
Command command(const QString &folder);
// The same for an executable at `app`: a Mac's in its bundle, a packaged
// Linux tree's behind its launcher.
Command commandFor(const QString &app, const QString &folder);
bool launch(const QString &folder, QString *error);

// Whether a window, of this process or another, has the project at `root`.
bool isOpen(const QString &root);
// Asks that one to come forward. False if there is none.
bool raise(const QString &root);

// Held by the window that has a project.
class Claim : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    // Ask isOpen() first: this takes over a name that nobody answers on.
    void take(const QString &root);
    void release();

Q_SIGNALS:
    void raiseRequested();

private:
    std::unique_ptr<QLocalServer> server_;
};

}  // namespace instances
