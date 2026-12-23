// tests/main.cpp
//
// One binary for all suites: a real QApplication on the offscreen platform,
// and settings redirected to a throwaway directory so a test run never reads
// or writes the user's ~/.config/pybenchide.
#include <QApplication>
#include <QDir>
#include <QSettings>
#include <QTemporaryDir>
#include <algorithm>

#include "crashtrace.h"
#include "harness.h"

int main(int argc, char **argv) {
    crashtrace::install();
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir config;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    // ~/.pybenchide/settings.json is the user's own; the tests get their own.
    qputenv("PYBENCHIDE_SETTINGS", (config.path() + "/pybenchide/settings.json").toUtf8());
    // The freedesktop trash lives under XDG_DATA_HOME; the tree's Delete
    // tests move files there.
    // It has to exist: Qt does not create a missing parent for Trash/, and
    // then writes files/ and info/ relative to the working directory.
    QDir().mkpath(config.path() + "/data");
    qputenv("XDG_DATA_HOME", (config.path() + "/data").toUtf8());
    QApplication app(argc, argv);
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, config.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config.path());
    // Optional filter: run only cases whose name contains argv[1].
    if (argc > 1) {
        const std::string want = argv[1];
        auto &r = harness::registry();
        r.erase(std::remove_if(r.begin(), r.end(),
                               [&](const harness::Case &c) {
                                   return c.name.find(want) == std::string::npos;
                               }),
                r.end());
    }
    return harness::run();
}
