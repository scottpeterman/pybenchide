// src/mainwindow_toolssetup.cpp
//
// MainWindow: Help > Set Up Python Tools, also shown on the first run. The
// steps are in src/toolssetup.*, the dialog in src/toolssetupdialog.*.
#include "mainwindow_p.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include "settingsdialog.h"
#include "toolssetup.h"
#include "toolssetupdialog.h"

ToolsSetupDialog *MainWindow::openToolsSetup() {
    if (toolsSetup_) {
        toolsSetup_->raise();
        toolsSetup_->activateWindow();
        return toolsSetup_;
    }
    auto *d = new ToolsSetupDialog(toolssetup::venvDir(settings_.path()),
                                   InterpreterPicker::searchRoots(), this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setPluginPackages(toolsPluginPackages());
    d->setTerminalStyler([this](TerminalTab *t) { applyTerminalColors(t); });
    d->setBeforeInstall([this](QString *error) {
        // A debug run and the language server may be running from the venv
        // about to be replaced; Windows will not even delete it then.
        if (isRunning()) {
            *error = tr("Stop the running programs first.");
            return false;
        }
        // So may a plugin.
        const QString venv = toolssetup::venvDir(settings_.path()) + QLatin1Char('/');
        for (PluginTab *t : pluginTabs()) {
            const auto state = t->client()->state();
            const bool running = state == JsonRpcProcess::State::Starting ||
                                 state == JsonRpcProcess::State::Ready;
            if (!running || !QDir::fromNativeSeparators(t->client()->python()).startsWith(venv)) continue;
            *error = tr("Close the %1 tab first: it runs in the environment being replaced.")
                         .arg(t->plugin().name);
            return false;
        }
        // It is asked to shut down and killed after two seconds; wait for it.
        lang_.stop();
        QElapsedTimer t;
        t.start();
        while (!lang_.isStopped() && t.elapsed() < 4000)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 50);
        updateLanguageStatus();
        return true;
    });
    d->setInstalled([this](const QString &python, QString *error) {
        return useToolsPython(python, error);
    });
    d->setNotInstalled([this] { restartLanguageServer(); });
    toolsSetup_ = d;
    d->show();
    return d;
}

bool MainWindow::useToolsPython(const QString &python, QString *error) {
    AppSettings::Values v = settings_.values();
    v.toolsPython = toolssetup::homeRelative(python);
    if (!settings_.write(v, error)) return false;
    // An open Settings dialog would write the old one back on OK.
    if (settingsDialog_) settingsDialog_->toolsField()->setText(settings_.toolsPythonAsWritten());
    appendConsole(tr("[pybenchide] tools interpreter: %1\n").arg(settings_.toolsPython()), false);
    restartLanguageServer();
    return true;
}
