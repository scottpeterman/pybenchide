// src/lspclient.cpp
#include "lspclient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>
#include <QUrl>

#include "dapclient.h"

namespace {

// jedi-language-server's CLI, run by the interpreter. Its package
// has no __main__, so -m is not an option.
const char *kLauncher =
    "import sys; from jedi_language_server.cli import cli; sys.exit(cli())";

QJsonObject errorObject(int code, const QString &message) {
    return QJsonObject{{"code", code}, {"message", message}};
}

}  // namespace

LspClient::LspClient(QObject *parent) : QObject(parent) {
    process_.setReadChannel(QProcess::StandardOutput);
    connect(&process_, &QProcess::readyReadStandardOutput, this, &LspClient::onReadyRead);
    connect(&process_, &QProcess::readyReadStandardError, this, [this] {
        const QByteArray err = process_.readAllStandardError();
        stderrTail_ = (stderrTail_ + err).right(4000);
        Q_EMIT logMessage(QString::fromUtf8(err));
    });
    connect(&process_, &QProcess::finished, this, &LspClient::onFinished);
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

LspClient::~LspClient() {
    process_.disconnect(this);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

void LspClient::setState(State s) {
    if (state_ == s) return;
    state_ = s;
    Q_EMIT stateChanged(s);
}

void LspClient::prepare(const QString &python, const QString &rootDir) {
    if (process_.state() != QProcess::NotRunning) {
        stopping_ = true;  // its end is expected, not a failure
        process_.kill();
        process_.waitForFinished(1000);
    }
    failAll(tr("language server restarted"));
    python_ = python;
    environment_.clear();
    rules_.clear();
    ruff_ = false;
    root_ = rootDir;
    buffer_.clear();
    stderrTail_.clear();
    lastError_.clear();
    capabilities_ = {};
    encoding_ = QStringLiteral("utf-16");
    stopping_ = false;
}

void LspClient::start(const QString &python, const QString &rootDir,
                      const QString &environment) {
    prepare(python, rootDir);
    environment_ = environment == python ? QString() : environment;
    // With a tools interpreter, a project interpreter that is not there does
    // not stop the server from starting: Jedi fails every request instead and
    // the status bar says "Python LS" over a server that answers nothing. Say
    // so up front, as a missing jedi-language-server is.
    if (!environment_.isEmpty() && !QFileInfo(environment_).isExecutable()) {
        lastError_ = tr("the project interpreter %1 was not found").arg(environment_);
        setState(State::Failed);
        return;
    }
    // jedi-language-server's own options: diagnostics as the file is edited,
    // not only on save; and, under a tools interpreter, the project's
    // environment for Jedi to read.
    QJsonObject init{{"diagnostics", QJsonObject{{"enable", true},
                                                 {"didOpen", true},
                                                 {"didChange", true},
                                                 {"didSave", true}}}};
    if (!environment_.isEmpty())
        init.insert("workspace", QJsonObject{{"environmentPath", environment_}});
    launch(python, {QStringLiteral("-c"), QString::fromLatin1(kLauncher)}, init);
}

QString LspClient::ruffBeside(const QString &python) {
    // Not the resolved path: a venv's python is a link to the one it was made
    // from, and the venv's ruff is beside the link.
    const QFileInfo fi(python);
    if (!fi.isAbsolute()) return QString();
#ifdef Q_OS_WIN
    const QStringList names{QStringLiteral("ruff.exe"), QStringLiteral("Scripts/ruff.exe")};
#else
    const QStringList names{QStringLiteral("ruff")};
#endif
    for (const QString &n : names) {
        const QFileInfo ruff(fi.absoluteDir().filePath(n));
        if (ruff.isFile() && ruff.isExecutable()) return ruff.absoluteFilePath();
    }
    return QString();
}

void LspClient::startRuff(const QString &python, const QString &rootDir,
                          const QStringList &select) {
    prepare(python, rootDir);
    ruff_ = true;
    rules_ = select;
    const QJsonObject settings{
        // The rules are these whatever the project selects; the rest of its
        // configuration still applies.
        {"configurationPreference", "editorFirst"},
        {"lint", QJsonObject{{"enable", true}, {"select", QJsonArray::fromStringList(select)}}},
        // jedi reports those, and Python's wording is the one a run shows.
        {"showSyntaxErrors", false},
        {"organizeImports", false},
        {"fixAll", false},
    };
    // The program itself where it can be found: `python -m ruff` on Windows is
    // a Python that waits for it, and stopping that leaves ruff to notice.
    const QString ruff = ruffBeside(python);
    if (ruff.isEmpty())
        launch(python, {QStringLiteral("-m"), QStringLiteral("ruff"), QStringLiteral("server")},
               QJsonObject{{"settings", settings}});
    else
        launch(ruff, {QStringLiteral("server")}, QJsonObject{{"settings", settings}});
}

void LspClient::launch(const QString &program, const QStringList &args,
                       const QJsonObject &initOptions) {
    setState(State::Starting);
    process_.setWorkingDirectory(root_);
    process_.setProgram(program);
    process_.setArguments(args);
    // initialize goes out once the process exists, as DebugSession's does;
    // the server reads it when its Python is up, so a slow start is no race.
    const QJsonObject caps{
        // utf-32 first: jedi-language-server hands Jedi's columns, which count
        // characters, straight through whatever was agreed. Under utf-8 every
        // column after an accent on the line was wrong, both ways.
        {"general", QJsonObject{{"positionEncodings", QJsonArray{"utf-32", "utf-8", "utf-16"}}}},
        {"textDocument",
         QJsonObject{
             {"synchronization", QJsonObject{{"didSave", true}, {"dynamicRegistration", false}}},
             {"publishDiagnostics", QJsonObject{{"relatedInformation", false}}},
             {"definition", QJsonObject{{"linkSupport", false}}},
             {"references", QJsonObject{}},
             {"hover", QJsonObject{{"contentFormat", QJsonArray{"plaintext", "markdown"}}}},
             {"completion",
              QJsonObject{{"completionItem",
                           QJsonObject{{"snippetSupport", false},
                                       {"documentationFormat", QJsonArray{"plaintext", "markdown"}}}}}},
             {"signatureHelp", QJsonObject{}},
             {"documentSymbol", QJsonObject{{"hierarchicalDocumentSymbolSupport", true}}},
         }},
        {"window", QJsonObject{{"workDoneProgress", false}}},
    };
    QJsonObject params{
        {"processId", static_cast<qint64>(QCoreApplication::applicationPid())},
        {"clientInfo", QJsonObject{{"name", "pybenchide"}}},
        {"rootUri", uriForPath(root_)},
        {"workspaceFolders",
         QJsonArray{QJsonObject{{"uri", uriForPath(root_)}, {"name", QDir(root_).dirName()}}}},
        {"capabilities", caps},
    };
    params.insert("initializationOptions", initOptions);
    const int id = nextId_++;
    pending_.insert(id, [this](const QJsonValue &result, const QJsonObject &error) {
        if (!error.isEmpty()) {
            if (lastError_.isEmpty()) lastError_ = error.value("message").toString();
            setState(State::Failed);
            return;
        }
        const QJsonObject r = result.toObject();
        capabilities_ = r.value("capabilities").toObject();
        encoding_ = capabilities_.value("positionEncoding").toString(QStringLiteral("utf-16"));
        serverName_ = r.value("serverInfo").toObject().value("name").toString();
        send(QJsonObject{{"jsonrpc", "2.0"}, {"method", "initialized"}, {"params", QJsonObject{}}});
        setState(State::Ready);
    });
    initMessage_ = QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", "initialize"},
                               {"params", params}};
    process_.start();
}

void LspClient::stop() {
    if (process_.state() == QProcess::NotRunning) {
        failAll(tr("language server stopped"));
        setState(State::Stopped);
        return;
    }
    stopping_ = true;
    if (state_ == State::Ready) {
        const int id = nextId_++;
        pending_.insert(id, [this](const QJsonValue &, const QJsonObject &) {
            send(QJsonObject{{"jsonrpc", "2.0"}, {"method", "exit"}, {"params", QJsonObject{}}});
            process_.closeWriteChannel();
        });
        send(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", "shutdown"}});
    }
    QTimer::singleShot(2000, this, [this] {
        if (stopping_ && process_.state() != QProcess::NotRunning) process_.kill();
    });
}

int LspClient::request(const QString &method, const QJsonObject &params, Callback callback) {
    if (state_ != State::Ready) {
        if (callback) callback(QJsonValue(), errorObject(-32002, tr("language server not ready")));
        return 0;
    }
    const int id = nextId_++;
    if (callback) pending_.insert(id, std::move(callback));
    send(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}});
    return id;
}

void LspClient::notify(const QString &method, const QJsonObject &params) {
    if (state_ != State::Ready) return;
    send(QJsonObject{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}});
}

void LspClient::send(const QJsonObject &message) {
    Q_EMIT traffic(true, QJsonDocument(message).toJson(QJsonDocument::Compact));
    process_.write(DapClient::frame(message));
}

void LspClient::onReadyRead() {
    buffer_.append(process_.readAllStandardOutput());
    for (;;) {
        QByteArray body;
        QString err;
        if (!DapClient::takeMessage(buffer_, &body, &err)) {
            if (!err.isEmpty()) {
                Q_EMIT logMessage(tr("[pybenchide] bad message from the language server: %1\n")
                                      .arg(err));
                buffer_.clear();
            }
            return;
        }
        Q_EMIT traffic(false, body);
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (doc.isObject()) handleMessage(doc.object());
    }
}

void LspClient::handleMessage(const QJsonObject &msg) {
    const bool hasId = msg.contains("id");
    const bool hasMethod = msg.contains("method");
    if (hasId && !hasMethod) {
        const int id = msg.value("id").toInt();
        const Callback cb = pending_.take(id);
        if (cb) cb(msg.value("result"), msg.value("error").toObject());
    } else if (hasId && hasMethod) {
        answerServerRequest(msg);
    } else if (hasMethod) {
        const QString method = msg.value("method").toString();
        const QJsonObject params = msg.value("params").toObject();
        if (method == QLatin1String("window/logMessage") ||
            method == QLatin1String("window/showMessage"))
            Q_EMIT logMessage(params.value("message").toString() + "\n");
        Q_EMIT notificationReceived(method, params);
    }
}

void LspClient::answerServerRequest(const QJsonObject &msg) {
    const QString method = msg.value("method").toString();
    QJsonObject reply{{"jsonrpc", "2.0"}, {"id", msg.value("id")}};
    if (method == QLatin1String("workspace/configuration")) {
        // No settings of our own: one null per item asked for, which a server
        // reads as "use your defaults".
        QJsonArray nulls;
        const QJsonArray items = msg.value("params").toObject().value("items").toArray();
        for (int i = 0; i < items.size(); ++i) nulls.append(QJsonValue());
        reply.insert("result", nulls);
    } else if (method == QLatin1String("window/workDoneProgress/create") ||
               method == QLatin1String("client/registerCapability") ||
               method == QLatin1String("client/unregisterCapability") ||
               method == QLatin1String("window/showMessageRequest")) {
        reply.insert("result", QJsonValue());
    } else {
        reply.insert("error", errorObject(-32601, QStringLiteral("not supported: ") + method));
    }
    send(reply);
}

void LspClient::failAll(const QString &why) {
    QHash<int, Callback> dead;
    dead.swap(pending_);
    for (auto it = dead.begin(); it != dead.end(); ++it)
        if (it.value()) it.value()(QJsonValue(), errorObject(-32097, why));
}

void LspClient::onFinished(int exitCode, QProcess::ExitStatus status) {
    const bool expected = stopping_;
    stopping_ = false;
    if (!expected) {
        // The usual cause: the server's Python has no jedi-language-server.
        const QString tail = QString::fromUtf8(stderrTail_);
        if (tail.contains(QLatin1String("No module named 'jedi_language_server'")) ||
            tail.contains(QLatin1String("No module named jedi_language_server")))
            lastError_ = tr("jedi-language-server is not installed for %1 (use Help > Set Up "
                            "Python Tools, or %2 -m pip install jedi-language-server)")
                             .arg(python_, python_);
        else if (ruff_ && tail.contains(QLatin1String("No module named")) &&
                 tail.contains(QLatin1String("ruff")))
            lastError_ = tr("ruff is not installed for %1, so undefined names and unused imports "
                            "are not marked (use Help > Set Up Python Tools, or %1 -m pip "
                            "install ruff)")
                             .arg(python_);
        else if (lastError_.isEmpty())
            lastError_ = status == QProcess::CrashExit
                             ? (ruff_ ? tr("ruff crashed") : tr("the language server crashed"))
                             : (ruff_ ? tr("ruff exited (code %1)")
                                         : tr("the language server exited (code %1)"))
                                   .arg(exitCode);
    }
    failAll(lastError_.isEmpty() ? tr("language server stopped") : lastError_);
    setState(expected ? State::Stopped : State::Failed);
}

QString LspClient::uriForPath(const QString &path) {
    return QString::fromLatin1(QUrl::fromLocalFile(QDir::cleanPath(path)).toEncoded());
}

QString LspClient::pathForUri(const QString &uri) {
    return QUrl::fromEncoded(uri.toUtf8()).toLocalFile();
}
