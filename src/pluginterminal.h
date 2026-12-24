// src/pluginterminal.h
//
// The far end of a plugin's `terminal` part. anytermqt's PtySession is bytes
// in, bytes out and a size, so its TerminalWidget doesn't know that this one
// is a plugin and not a pty: the emulation, the drawing and the selection are
// all anytermqt's, unchanged.
#pragma once

#include "qtpyte/ptysession.h"

class PluginTerminal : public qtpyte::PtySession {
    Q_OBJECT

public:
    using qtpyte::PtySession::PtySession;

    // The plugin's process is started by PluginClient, not here.
    bool start(const QString &, const QStringList &, const QStringList &, int, int) override {
        return true;
    }
    bool running() const override { return true; }
    QString error() const override { return QString(); }

    // Bytes from the plugin, to show.
    void receive(const QByteArray &data) { Q_EMIT dataReceived(data); }

public Q_SLOTS:
    void write(const QByteArray &data) override { Q_EMIT typed(data); }
    void resize(int cols, int rows) override { Q_EMIT resizedTo(cols, rows); }
    void terminate() override {}

Q_SIGNALS:
    void typed(const QByteArray &data);
    void resizedTo(int cols, int rows);
};
