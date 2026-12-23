// src/appstate.h
//
// The app's machine-local state: window layout, recents, the last project,
// watches without a project. Every read and write goes through appState(), so
// that one variable moves all of it.
//
// PYBENCHIDE_STATE names a file to use instead, which is how the tests keep
// away from the user's own. QSettings::setPath() cannot do that: it has no
// effect on the native format on Windows (the registry) and macOS (CFPreferences),
// where the tests wrote to the real settings and one run's leftovers failed
// the next.
#pragma once

#include <QSettings>
#include <QString>

inline QSettings appState() {
    const QString file = qEnvironmentVariable("PYBENCHIDE_STATE");
    if (!file.isEmpty()) return QSettings(file, QSettings::IniFormat);
    return QSettings(QStringLiteral("pybenchide"), QStringLiteral("pybenchide"));
}
