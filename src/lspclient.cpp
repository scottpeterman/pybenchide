// src/lspclient.cpp
#include "lspclient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QUrl>

namespace {

// jedi-language-server's CLI, run by the interpreter. Its package
// has no __main__, so -m is not an option.
const char *kLauncher =
    "import sys; from jedi_language_server.cli import cli; sys.exit(cli())";

}  // namespace

LspClient::LspClient(QObject *parent) : JsonRpcProcess(parent) {}

void LspClient::prepare(const QString &python, const QString &rootDir) {
    reset();
    python_ = python;
    environment_.clear();
    rules_.clear();
    ruff_ = false;
    root_ = rootDir;
    capabilities_ = {};
    encoding_ = QStringLiteral("utf-16");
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
        fail(tr("the project interpreter %1 was not found").arg(environment_));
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
    launchServer(python, {QStringLiteral("-c"), QString::fromLatin1(kLauncher)}, init);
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
        launchServer(python,
                     {QStringLiteral("-m"), QStringLiteral("ruff"), QStringLiteral("server")},
                     QJsonObject{{"settings", settings}});
    else
        launchServer(ruff, {QStringLiteral("server")}, QJsonObject{{"settings", settings}});
}

void LspClient::launchServer(const QString &program, const QStringList &args,
                             const QJsonObject &initOptions) {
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
    launch(program, args, root_, params);
}

void LspClient::onInitialized(const QJsonObject &result) {
    capabilities_ = result.value("capabilities").toObject();
    encoding_ = capabilities_.value("positionEncoding").toString(QStringLiteral("utf-16"));
    serverName_ = result.value("serverInfo").toObject().value("name").toString();
    sendNotification(QStringLiteral("initialized"), {});
}

void LspClient::onNotification(const QString &method, const QJsonObject &params) {
    if (method == QLatin1String("window/logMessage") ||
        method == QLatin1String("window/showMessage"))
        Q_EMIT logMessage(params.value("message").toString() + "\n");
}

void LspClient::onRequest(const QJsonValue &id, const QString &method,
                          const QJsonObject &params) {
    if (method == QLatin1String("workspace/configuration")) {
        // No settings of our own: one null per item asked for, which a server
        // reads as "use your defaults".
        QJsonArray nulls;
        const QJsonArray items = params.value("items").toArray();
        for (int i = 0; i < items.size(); ++i) nulls.append(QJsonValue());
        reply(id, nulls);
    } else if (method == QLatin1String("window/workDoneProgress/create") ||
               method == QLatin1String("client/registerCapability") ||
               method == QLatin1String("client/unregisterCapability") ||
               method == QLatin1String("window/showMessageRequest")) {
        reply(id, QJsonValue());
    } else {
        JsonRpcProcess::onRequest(id, method, params);
    }
}

QString LspClient::peerName() const {
    return ruff_ ? QStringLiteral("ruff") : tr("the language server");
}

QString LspClient::exitHint(const QString &stderrTail) const {
    // The usual cause: the server's Python has no jedi-language-server.
    if (stderrTail.contains(QLatin1String("No module named 'jedi_language_server'")) ||
        stderrTail.contains(QLatin1String("No module named jedi_language_server")))
        return tr("jedi-language-server is not installed for %1 (use Help > Set Up "
                  "Python Tools, or %2 -m pip install jedi-language-server)")
            .arg(python_, python_);
    if (ruff_ && stderrTail.contains(QLatin1String("No module named")) &&
        stderrTail.contains(QLatin1String("ruff")))
        return tr("ruff is not installed for %1, so undefined names and unused imports "
                  "are not marked (use Help > Set Up Python Tools, or %1 -m pip "
                  "install ruff)")
            .arg(python_);
    return QString();
}

QString LspClient::uriForPath(const QString &path) {
    return QString::fromLatin1(QUrl::fromLocalFile(QDir::cleanPath(path)).toEncoded());
}

QString LspClient::pathForUri(const QString &uri) {
    return QUrl::fromEncoded(uri.toUtf8()).toLocalFile();
}
