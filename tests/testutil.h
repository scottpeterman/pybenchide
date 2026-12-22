// tests/testutil.h
#pragma once

#include <cstdio>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QString>
#include <functional>

#include "harness.h"

// Run the event loop until `pred` holds or `ms` pass. Returns pred(). Every
// test that talks to debugpy is asynchronous all the way down, so this is the
// only way any of them makes progress.
inline bool waitFor(const std::function<bool()> &pred, int ms = 20000) {
    QElapsedTimer t;
    t.start();
    while (!pred()) {
        if (t.elapsed() > ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
    }
    return true;
}

inline void pump(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

inline QString fixture(const char *name) {
    return QDir(QStringLiteral(PYBENCHIDE_FIXTURES)).absoluteFilePath(QString::fromUtf8(name));
}

// Which interpreter the session tests run. It must have debugpy.
inline QString testPython() {
    const QString p = qEnvironmentVariable("PYBENCHIDE_PYTHON");
    return p.isEmpty() ? QStringLiteral("python3") : p;
}

// When `bad` holds, prints `text` to stderr between markers, so a CI log
// shows what a check saw (a traceback, the panes' state) rather than only
// that it failed. Returns `bad`, to use inside CHECK(!...).
inline bool dumpOnFail(bool bad, const char *what, const QString &text) {
    if (bad)
        std::fprintf(stderr, "  ---- %s ----\n%s\n  ---- end %s ----\n", what,
                     text.toUtf8().constData(), what);
    return bad;
}
