// src/pluginclient.h
//
// One running plugin: its process, and the protocol in docs/PLUGINS.md. What
// it asks to have drawn is the tab's business; here are starting it, giving up
// on one that does not answer, what it asks of pybenchide, and keeping
// passwords out of the traffic log.
//
// THE PYTHON SIDE, pybenchide_plugin, is compiled into pybenchide as a Qt
// resource and written to a temporary folder the first time a plugin starts.
// So it is always the version this app was built with, no package can be made
// without it, and Python never writes into a signed Mac bundle.
#pragma once

#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QTimer>

#include "jsonrpcprocess.h"
#include "pluginmanifest.h"

class PluginClient : public JsonRpcProcess {
    Q_OBJECT

public:
    explicit PluginClient(QObject *parent = nullptr);

    // Runs the plugin under `python` (its venv's), with `dataDir` as its
    // working directory, made if it isn't there. `projectDir` may be empty.
    // Stops one that runs first.
    void start(const PluginManifest &plugin, const QString &python, const QString &dataDir,
               const QString &projectDir, bool dark);

    const PluginManifest &plugin() const { return plugin_; }
    // The version of the Python it runs under, once Ready.
    QString pythonVersion() const { return pythonVersion_; }

    void setDark(bool dark);
    // The user did something. `done` is called when the plugin's handler has
    // finished, with its error if it had one; cancel() stops it.
    int sendEvent(const QString &id, const QString &event, const QJsonObject &data,
                  Callback done);

    // Answers to hostRequest. Either, once, whenever the user has decided.
    void answer(const QJsonValue &id, const QJsonValue &result) { reply(id, result); }
    void refuse(const QJsonValue &id, const QString &why);

    void setStartTimeoutMs(int ms) { startTimer_.setInterval(ms); }

    // The folder for PYTHONPATH, written if it isn't there. Empty, with
    // *error set, when it can't be.
    static QString moduleDir(QString *error);

    // What it was started with.
    QString python() const { return python_; }

Q_SIGNALS:
    // host/message, host/confirm, host/pickFile or host/openFile. The plugin
    // waits for answer() or refuse().
    void hostRequest(const QJsonValue &id, const QString &method, const QJsonObject &params);

protected:
    void onInitialized(const QJsonObject &result) override;
    void onRequest(const QJsonValue &id, const QString &method,
                   const QJsonObject &params) override;
    void onNotification(const QString &method, const QJsonObject &params) override;
    void onBadFrame(const QString &error) override;
    QByteArray trafficText(bool outgoing, const QJsonObject &message,
                           const QByteArray &raw) const override;
    QString exitHint(const QString &stderrTail) const override;
    QString peerName() const override;

private:
    PluginManifest plugin_;
    QString pythonVersion_;
    QString python_;
    QTimer startTimer_;
    QSet<QString> secrets_;  // names of password fields this plugin has shown
};
