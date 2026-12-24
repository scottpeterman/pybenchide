// src/jsonrpcprocess.h
//
// A child process spoken to in JSON-RPC 2.0 over its stdin and stdout, in the
// Content-Length framing DAP and LSP share (DapClient::takeMessage and frame).
// The process, the initialize handshake, the id -> callback map, cancelling
// and shutting down are here. What the messages mean is the subclass's:
// LspClient's for a language server, PluginClient's for a plugin.
//
// A subclass calls launch() to start, and is told through the virtuals below.
// None of them is called from this class's constructor or destructor.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <functional>

class JsonRpcProcess : public QObject {
    Q_OBJECT

public:
    enum class State { Stopped, Starting, Ready, Failed };
    Q_ENUM(State)

    // Called with the response's result, or with a non-empty error object
    // ({code, message}) when the request failed or the process went away.
    using Callback = std::function<void(const QJsonValue &result, const QJsonObject &error)>;

    explicit JsonRpcProcess(QObject *parent = nullptr);
    ~JsonRpcProcess() override;

    // shutdown, then exit, then a kill if the process has not gone in two
    // seconds. Safe when nothing runs.
    void stop();
    // The same without an event loop, for when the app is quitting. Blocks for
    // at most `ms`, then kills it.
    void stopAndWait(int ms);

    State state() const { return state_; }
    qint64 processId() const { return process_.processId(); }
    // Why the last start failed or the process ended.
    QString lastError() const { return lastError_; }

    // Only while Ready: before that, the callback is called with an error.
    // Returns the id, for cancel(); 0 when nothing was sent.
    int request(const QString &method, const QJsonObject &params, Callback callback);
    void notify(const QString &method, const QJsonObject &params);
    // Tells the peer the answer is no longer wanted ($/cancelRequest). It still
    // answers, usually with error -32800, and the callback is called with that.
    // Nothing is sent for a request that has been answered.
    void cancel(int id);

Q_SIGNALS:
    void stateChanged(JsonRpcProcess::State state);
    void notificationReceived(const QString &method, const QJsonObject &params);
    // The process's stderr, and what the subclass adds to it.
    void logMessage(const QString &text);
    // Every message both ways, as Log Debugger Traffic does for DAP.
    void traffic(bool outgoing, const QByteArray &json);

protected:
    // Kills what runs, fails what was waiting and clears the last start's
    // results. For the top of a subclass's start().
    void reset();
    // Starts `program` and sends initialize with `initParams` once it exists.
    // Ready (or Failed) is announced through stateChanged.
    void launch(const QString &program, const QStringList &args, const QString &workingDir,
                const QJsonObject &initParams);
    // For the launches after it. Never called: the app's own environment.
    void setEnvironment(const QProcessEnvironment &env) { process_.setProcessEnvironment(env); }
    // Failed, for `why`. A process that is running is killed, and Failed is
    // announced when it has gone.
    void fail(const QString &why);

    // The peer's answer to initialize. Called before Ready is announced;
    // sendNotification() works from here, notify() not yet.
    virtual void onInitialized(const QJsonObject &result) = 0;
    // The peer asks something and waits. Every request must get one reply() or
    // replyError(), now or later. The default refuses it.
    virtual void onRequest(const QJsonValue &id, const QString &method, const QJsonObject &params);
    // Called before notificationReceived is emitted.
    virtual void onNotification(const QString &method, const QJsonObject &params);
    // A better reason than "exited (code 1)" for a process that ended by
    // itself, from the last 4000 bytes of its stderr: a missing package, say.
    // Empty when there is none.
    virtual QString exitHint(const QString &stderrTail) const;
    // The framing is lost: what came was not a message. The default logs it and
    // reads on from what comes next.
    virtual void onBadFrame(const QString &error);
    // `message` as the traffic log may show it. `raw` is the same as text.
    // Only called while something listens to traffic().
    virtual QByteArray trafficText(bool outgoing, const QJsonObject &message,
                                   const QByteArray &raw) const;
    // What this is, in messages: "the language server".
    virtual QString peerName() const = 0;

    void reply(const QJsonValue &id, const QJsonValue &result);
    void replyError(const QJsonValue &id, int code, const QString &message);
    // notify(), whatever the state.
    void sendNotification(const QString &method, const QJsonObject &params);

private:
    void setState(State s);
    void logTraffic(bool outgoing, const QJsonObject &message, const QByteArray &raw);
    void send(const QJsonObject &message);
    void onReadyRead();
    void handleMessage(const QJsonObject &msg);
    void failAll(const QString &why);
    void onFinished(int exitCode, QProcess::ExitStatus status);

    QProcess process_;
    QByteArray buffer_;
    QByteArray stderrTail_;
    State state_ = State::Stopped;
    QString lastError_;
    QJsonObject initMessage_;  // sent when the process has started
    int nextId_ = 1;
    int run_ = 0;  // which launch this is, so an old stop()'s kill misses a new process
    bool stopping_ = false;
    bool failing_ = false;  // killed by fail(): lastError_ is the reason
    QHash<int, Callback> pending_;
};
