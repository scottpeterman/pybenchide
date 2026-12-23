// src/lspclient.h
//
// The wire half of the Language Server Protocol, as DapClient is for DAP. The
// process, the framing and the id -> callback map are JsonRpcProcess's; here is
// what is particular to a language server: how each one is started, what
// initialize offers, and the answers to what a server asks. What the messages
// mean for editors is LanguageService's business.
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

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "jsonrpcprocess.h"

class LspClient : public JsonRpcProcess {
    Q_OBJECT

public:
    explicit LspClient(QObject *parent = nullptr);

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

    QString python() const { return python_; }
    // The interpreter Jedi reads packages from: environment as given to
    // start(), or python() when there was none.
    QString environment() const { return environment_.isEmpty() ? python_ : environment_; }
    QString rootDir() const { return root_; }
    // "utf-32", "utf-8" or "utf-16", as agreed at initialize.
    QString positionEncoding() const { return encoding_; }
    QJsonObject serverCapabilities() const { return capabilities_; }
    QString serverName() const { return serverName_; }

    // file:///... for a path, and back.
    static QString uriForPath(const QString &path);
    static QString pathForUri(const QString &uri);

protected:
    void onInitialized(const QJsonObject &result) override;
    void onRequest(const QJsonValue &id, const QString &method,
                   const QJsonObject &params) override;
    void onNotification(const QString &method, const QJsonObject &params) override;
    QString exitHint(const QString &stderrTail) const override;
    QString peerName() const override;

private:
    void prepare(const QString &python, const QString &rootDir);
    void launchServer(const QString &program, const QStringList &args,
                      const QJsonObject &initOptions);

    QString python_;
    QString environment_;  // empty: python_'s own
    QString root_;
    QStringList rules_;  // ruff's; empty for jedi
    bool ruff_ = false;
    QString encoding_ = QStringLiteral("utf-16");
    QString serverName_;
    QJsonObject capabilities_;
};
