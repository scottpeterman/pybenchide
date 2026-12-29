// src/instances.cpp
#include "instances.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QProcess>

namespace instances {

namespace {

constexpr int kAnswerMs = 500;
// On Windows the pipe holds nothing: a write ends when the other window reads
// it, which one that is busy does late.
constexpr int kReadMs = 2000;

// Short: on a Mac the whole path of a socket has to fit in 104 bytes, and the
// folder for them takes half. With the home folder in it, as Windows' pipes
// are shared by everyone on the machine.
QString nameFor(const QString &root) {
    const QByteArray text = (QDir::homePath() + QLatin1Char('\n') + root).toUtf8();
    return QStringLiteral("pybenchide-") +
           QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex().left(16));
}

bool say(const QString &root, const QByteArray &what) {
    QLocalSocket s;
    s.connectToServer(nameFor(root));
    if (!s.waitForConnected(kAnswerMs)) return false;
    if (!what.isEmpty()) {
        s.write(what);
        // One that hangs has it open all the same.
        s.waitForBytesWritten(kReadMs);
    }
    s.disconnectFromServer();
    return true;
}

}  // namespace

Command commandFor(const QString &app, const QString &folder) {
    Command c;
    c.program = app;
    const QStringList args =
        QStringList{QStringLiteral("--new-window")} + (folder.isEmpty() ? QStringList() : QStringList{folder});
    const QString inBundle = QStringLiteral(".app/Contents/MacOS/");
    if (const int at = app.indexOf(inBundle); at > 0) {
        // Through Launch Services, or the new one may not come to the front.
        c.program = QStringLiteral("/usr/bin/open");
        c.args = QStringList{QStringLiteral("-n"), app.left(at + 4), QStringLiteral("--args")} + args;
        return c;
    }
    // bin/pybenchide.bin needs what bin/pybenchide sets first, which this
    // process has given back since (launchenv.h).
    if (app.endsWith(QLatin1String(".bin")) && QFileInfo(app.chopped(4)).isExecutable())
        c.program = app.chopped(4);
    c.args = args;
    return c;
}

Command command(const QString &folder) {
    return commandFor(QCoreApplication::applicationFilePath(), folder);
}

bool launch(const QString &folder, QString *error) {
    const Command c = command(folder);
    if (QProcess::startDetached(c.program, c.args)) return true;
    if (error)
        *error = QCoreApplication::translate("instances", "Cannot start %1")
                     .arg(QDir::toNativeSeparators(c.program));
    return false;
}

bool isOpen(const QString &root) { return say(root, {}); }
bool raise(const QString &root) { return say(root, "raise\n"); }

void Claim::take(const QString &root) {
    release();
    const QString name = nameFor(root);
    // Left by a crash. On Windows there is nothing to remove.
    QLocalServer::removeServer(name);
    server_ = std::make_unique<QLocalServer>();
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_.get(), &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *s = server_->nextPendingConnection()) {
            const auto read = [this, s] {
                if (s->readAll().contains("raise")) Q_EMIT raiseRequested();
            };
            connect(s, &QLocalSocket::readyRead, this, read);
            connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
            read();  // it may have said it and gone already
            if (s->state() == QLocalSocket::UnconnectedState) s->deleteLater();
        }
    });
    // Without it the project opens all the same; only a second window of it
    // would not be noticed.
    if (!server_->listen(name)) {
        qWarning("pybenchide: %s", qPrintable(server_->errorString()));
        server_.reset();
    }
}

void Claim::release() { server_.reset(); }

}  // namespace instances
