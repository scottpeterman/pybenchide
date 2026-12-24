// src/jsonrpcprocess.cpp
#include "jsonrpcprocess.h"

#include <QJsonDocument>
#include <QMetaMethod>
#include <QTimer>

#include "dapclient.h"

namespace {

QJsonObject errorObject(int code, const QString &message) {
    return QJsonObject{{"code", code}, {"message", message}};
}

}  // namespace

JsonRpcProcess::JsonRpcProcess(QObject *parent) : QObject(parent) {
    process_.setReadChannel(QProcess::StandardOutput);
    connect(&process_, &QProcess::readyReadStandardOutput, this, &JsonRpcProcess::onReadyRead);
    connect(&process_, &QProcess::readyReadStandardError, this, [this] {
        const QByteArray err = process_.readAllStandardError();
        stderrTail_ = (stderrTail_ + err).right(4000);
        Q_EMIT logMessage(QString::fromUtf8(err));
    });
    connect(&process_, &QProcess::finished, this, &JsonRpcProcess::onFinished);
    connect(&process_, &QProcess::started, this, [this] {
        if (!initMessage_.isEmpty()) send(initMessage_);
        initMessage_ = {};
    });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        lastError_ = tr("could not start %1: %2").arg(process_.program(), process_.errorString());
        failAll(lastError_);
        setState(State::Failed);
    });
}

JsonRpcProcess::~JsonRpcProcess() {
    process_.disconnect(this);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

void JsonRpcProcess::setState(State s) {
    if (state_ == s) return;
    state_ = s;
    Q_EMIT stateChanged(s);
}

void JsonRpcProcess::reset() {
    if (process_.state() != QProcess::NotRunning) {
        stopping_ = true;  // its end is expected, not a failure
        process_.kill();
        process_.waitForFinished(1000);
    }
    failAll(tr("%1 restarted").arg(peerName()));
    buffer_.clear();
    stderrTail_.clear();
    lastError_.clear();
    stopping_ = false;
    failing_ = false;
}

void JsonRpcProcess::fail(const QString &why) {
    if (stopping_) {  // on its way out already, and that is not a failure
        process_.kill();
        return;
    }
    lastError_ = why;
    if (process_.state() == QProcess::NotRunning) {
        setState(State::Failed);
        return;
    }
    failing_ = true;
    process_.kill();
}

void JsonRpcProcess::launch(const QString &program, const QStringList &args,
                            const QString &workingDir, const QJsonObject &initParams) {
    ++run_;
    setState(State::Starting);
    process_.setWorkingDirectory(workingDir);
    process_.setProgram(program);
    process_.setArguments(args);
    // initialize goes out once the process exists, as DebugSession's does;
    // the peer reads it when its Python is up, so a slow start is no race.
    const int id = nextId_++;
    pending_.insert(id, [this](const QJsonValue &result, const QJsonObject &error) {
        if (!error.isEmpty()) {
            if (lastError_.isEmpty()) lastError_ = error.value("message").toString();
            setState(State::Failed);
            return;
        }
        onInitialized(result.toObject());
        if (!failing_) setState(State::Ready);
    });
    initMessage_ = QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", "initialize"},
                               {"params", initParams}};
    process_.start();
}

void JsonRpcProcess::stop() {
    if (process_.state() == QProcess::NotRunning) {
        failAll(tr("%1 stopped").arg(peerName()));
        setState(State::Stopped);
        return;
    }
    stopping_ = true;
    if (state_ == State::Ready) {
        const int id = nextId_++;
        pending_.insert(id, [this](const QJsonValue &, const QJsonObject &) {
            sendNotification(QStringLiteral("exit"), {});
            process_.closeWriteChannel();
        });
        send(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", "shutdown"}});
    }
    QTimer::singleShot(2000, this, [this, run = run_] {
        if (run == run_ && stopping_ && process_.state() != QProcess::NotRunning) process_.kill();
    });
}

void JsonRpcProcess::stopAndWait(int ms) {
    stop();
    // Reads as it waits, so the answer to shutdown is handled and exit sent.
    if (process_.state() != QProcess::NotRunning && !process_.waitForFinished(ms)) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

int JsonRpcProcess::request(const QString &method, const QJsonObject &params, Callback callback) {
    if (state_ != State::Ready) {
        if (callback)
            callback(QJsonValue(), errorObject(-32002, tr("%1 not ready").arg(peerName())));
        return 0;
    }
    const int id = nextId_++;
    // Kept without a callback too, so cancel() knows it is still out.
    pending_.insert(id, std::move(callback));
    send(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}});
    return id;
}

void JsonRpcProcess::notify(const QString &method, const QJsonObject &params) {
    if (state_ == State::Ready) sendNotification(method, params);
}

void JsonRpcProcess::cancel(int id) {
    if (pending_.contains(id)) notify(QStringLiteral("$/cancelRequest"), QJsonObject{{"id", id}});
}

void JsonRpcProcess::sendNotification(const QString &method, const QJsonObject &params) {
    send(QJsonObject{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}});
}

void JsonRpcProcess::reply(const QJsonValue &id, const QJsonValue &result) {
    send(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}});
}

void JsonRpcProcess::replyError(const QJsonValue &id, int code, const QString &message) {
    send(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"error", errorObject(code, message)}});
}

void JsonRpcProcess::send(const QJsonObject &message) {
    // A reply can come late, from a dialog that outlived the process.
    if (process_.state() != QProcess::Running) return;
    logTraffic(true, message, QByteArray());
    process_.write(DapClient::frame(message));
}

void JsonRpcProcess::logTraffic(bool outgoing, const QJsonObject &message,
                                const QByteArray &raw) {
    static const QMetaMethod signal = QMetaMethod::fromSignal(&JsonRpcProcess::traffic);
    if (!isSignalConnected(signal)) return;
    Q_EMIT traffic(outgoing, trafficText(outgoing, message,
                                         raw.isEmpty() ? QJsonDocument(message).toJson(
                                                             QJsonDocument::Compact)
                                                       : raw));
}

QByteArray JsonRpcProcess::trafficText(bool, const QJsonObject &, const QByteArray &raw) const {
    return raw;
}

void JsonRpcProcess::onReadyRead() {
    buffer_.append(process_.readAllStandardOutput());
    for (;;) {
        if (failing_) {  // given up on; what still comes before it dies is not heard
            buffer_.clear();
            return;
        }
        QByteArray body;
        QString err;
        if (!DapClient::takeMessage(buffer_, &body, &err)) {
            if (!err.isEmpty()) {
                buffer_.clear();
                onBadFrame(err);
            }
            return;
        }
        QJsonParseError parse;
        const QJsonDocument doc = QJsonDocument::fromJson(body, &parse);
        if (!doc.isObject()) {
            Q_EMIT logMessage(tr("[pybenchide] a message from %1 was not a JSON object: %2\n")
                                  .arg(peerName(), parse.errorString()));
            continue;
        }
        logTraffic(false, doc.object(), body);
        handleMessage(doc.object());
    }
}

void JsonRpcProcess::onBadFrame(const QString &error) {
    Q_EMIT logMessage(tr("[pybenchide] bad message from %1: %2\n").arg(peerName(), error));
}

void JsonRpcProcess::handleMessage(const QJsonObject &msg) {
    const bool hasId = msg.contains("id");
    const bool hasMethod = msg.contains("method");
    const QString method = msg.value("method").toString();
    const QJsonObject params = msg.value("params").toObject();
    if (hasId && !hasMethod) {
        const Callback cb = pending_.take(msg.value("id").toInt());
        if (cb) cb(msg.value("result"), msg.value("error").toObject());
    } else if (hasId) {
        onRequest(msg.value("id"), method, params);
    } else if (hasMethod) {
        onNotification(method, params);
        Q_EMIT notificationReceived(method, params);
    }
}

void JsonRpcProcess::onRequest(const QJsonValue &id, const QString &method, const QJsonObject &) {
    replyError(id, -32601, QStringLiteral("not supported: ") + method);
}

void JsonRpcProcess::onNotification(const QString &, const QJsonObject &) {}

QString JsonRpcProcess::exitHint(const QString &) const { return QString(); }

void JsonRpcProcess::failAll(const QString &why) {
    // Moved out first: a callback may make a request.
    QHash<int, Callback> dead;
    dead.swap(pending_);
    for (auto it = dead.begin(); it != dead.end(); ++it)
        if (it.value()) it.value()(QJsonValue(), errorObject(-32097, why));
}

void JsonRpcProcess::onFinished(int exitCode, QProcess::ExitStatus status) {
    const bool expected = stopping_;
    const bool failed = failing_;
    stopping_ = false;
    failing_ = false;
    if (!expected && !failed) {
        const QString hint = exitHint(QString::fromUtf8(stderrTail_));
        if (!hint.isEmpty())
            lastError_ = hint;
        else if (lastError_.isEmpty())
            lastError_ = status == QProcess::CrashExit
                             ? tr("%1 crashed").arg(peerName())
                             : tr("%1 exited (code %2)").arg(peerName(), QString::number(exitCode));
    }
    failAll(lastError_.isEmpty() ? tr("%1 stopped").arg(peerName()) : lastError_);
    setState(expected && !failed ? State::Stopped : State::Failed);
}
