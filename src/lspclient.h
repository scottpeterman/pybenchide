// src/lspclient.h
//
// The wire half of the Language Server Protocol, as DapClient is for DAP:
// a server process spoken to over its stdin and stdout, JSON-RPC 2.0 inside
// the same Content-Length framing DAP uses (DapClient::takeMessage and frame
// do that part for both), and an id -> callback map. What the messages mean
// for editors is LanguageService's business.
//
// THE SERVER is jedi-language-server. It runs under the tools interpreter
// when one is set (settings.json tools.python), otherwise under the
// PROJECT's. Either way Jedi has to see the project's packages: with a tools
// interpreter, initialize passes the project's interpreter as
// workspace.environmentPath and Jedi reads that environment through a
// subprocess of it, so completion and go-to-definition still reach into the
// venv's site-packages. It has no __main__, so it is started through its CLI
// function with -c rather than with -m.
//
// A SECOND SERVER is ruff, for what jedi does not look for: startRuff() runs
// `ruff server`, the ruff installed beside the same interpreter. One LspClient
// is one server; LanguageService has one of each.
//
// POSITIONS: initialize offers UTF-32 first (LSP 3.17), which is what jedi
// counts in. positionEncoding() is what the server chose (ruff: UTF-8), and
// LanguageService converts.
//
// Requests the SERVER makes (workspace/configuration and the like) are
// answered here, minimally, because a server waiting on an answer stalls.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QProcess>
#include <QString>
#include <functional>

class LspClient : public QObject {
    Q_OBJECT

public:
    enum class State { Stopped, Starting, Ready, Failed };
    Q_ENUM(State)

    // Called with the response's result, or with a non-empty error object
    // ({code, message}) when the request failed or the server went away.
    using Callback = std::function<void(const QJsonValue &result, const QJsonObject &error)>;

    explicit LspClient(QObject *parent = nullptr);
    ~LspClient() override;

    // Starts jedi-language-server under `python` with `rootDir` as the
    // workspace. `environment`, when set and not `python` itself, is the
    // interpreter whose packages Jedi should see (the project's). Stops a
    // running server first. Ready (or Failed) is announced through
    // stateChanged.
    void start(const QString &python, const QString &rootDir,
               const QString &environment = QString());
    // Starts `ruff server` for `rootDir`, reporting the rules in `select` and
    // nothing else. A project's own ruff settings still count for what they
    // leave out (builtins, per-file-ignores, exclude), not for the rules.
    void startRuff(const QString &python, const QString &rootDir, const QStringList &select);
    // The ruff that goes with an interpreter: in its bin (Scripts) folder.
    // Empty when it is not there; it can still be importable (pip --user).
    static QString ruffBeside(const QString &python);
    QStringList ruffRules() const { return rules_; }

    // shutdown, then exit, then a kill if the process has not gone in two
    // seconds. Safe when nothing runs.
    void stop();

    State state() const { return state_; }
    QString python() const { return python_; }
    // The interpreter Jedi reads packages from: environment as given to
    // start(), or python() when there was none.
    QString environment() const { return environment_.isEmpty() ? python_ : environment_; }
    QString rootDir() const { return root_; }
    // Why the last start failed or the server ended: for the status bar.
    QString lastError() const { return lastError_; }
    // "utf-32", "utf-8" or "utf-16", as agreed at initialize.
    QString positionEncoding() const { return encoding_; }
    QJsonObject serverCapabilities() const { return capabilities_; }
    QString serverName() const { return serverName_; }

    // Only while Ready: before that, the callback is called with an error.
    int request(const QString &method, const QJsonObject &params, Callback callback);
    void notify(const QString &method, const QJsonObject &params);

    // file:///... for a path, and back.
    static QString uriForPath(const QString &path);
    static QString pathForUri(const QString &uri);

Q_SIGNALS:
    void stateChanged(LspClient::State state);
    void notificationReceived(const QString &method, const QJsonObject &params);
    // stderr and window/logMessage, for the Language Server log.
    void logMessage(const QString &text);
    // Every message both ways, as Log Debugger Traffic does for DAP.
    void traffic(bool outgoing, const QByteArray &json);

private:
    void setState(State s);
    void prepare(const QString &python, const QString &rootDir);
    void launch(const QString &program, const QStringList &args, const QJsonObject &initOptions);
    void send(const QJsonObject &message);
    void onReadyRead();
    void handleMessage(const QJsonObject &msg);
    void answerServerRequest(const QJsonObject &msg);
    void failAll(const QString &why);
    void onFinished(int exitCode, QProcess::ExitStatus status);

    QProcess process_;
    QByteArray buffer_;
    QByteArray stderrTail_;
    State state_ = State::Stopped;
    QString python_;
    QString environment_;  // empty: python_'s own
    QString root_;
    QStringList rules_;  // ruff's; empty for jedi
    bool ruff_ = false;
    QString lastError_;
    QString encoding_ = QStringLiteral("utf-16");
    QString serverName_;
    QJsonObject capabilities_;
    QJsonObject initMessage_;  // sent when the process has started
    int nextId_ = 1;
    bool stopping_ = false;
    QHash<int, Callback> pending_;
};
