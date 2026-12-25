// src/mainwindow_settings.cpp
//
// MainWindow: File > Settings, and applying what it holds.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include "filetypespage.h"
#include "settingsdialog.h"

void MainWindow::applyAppSettings() {
    applyFonts();
    applyFileTypes();
    // A new tools interpreter takes over the language server at once; the
    // debugger picks it up at the next run. So do the rules ruff reports.
    if ((settings_.toolsPython() != lspToolsPython_ || settings_.lintRules() != lspLintRules_) &&
        lang_.state() != LspClient::State::Stopped)
        restartLanguageServer();
}

SettingsDialog *MainWindow::openSettingsDialog(int tab) {
    if (settingsDialog_) {
        settingsDialog_->tabs()->setCurrentIndex(tab);
        settingsDialog_->raise();
        settingsDialog_->activateWindow();
        return settingsDialog_;
    }
    SettingsDialog::Global g;
    g.values = settings_.values();
    g.appearance = appearance_;
    g.noProjectPython = project_ ? appState().value("python").toString()
                                 : pythonEdit_->text().trimmed();
    g.settingsPath = settings_.path();
    g.languages = languages();
    for (const PluginManifest &m : plugins())
        if (!m.opens.isEmpty()) g.plugins.insert(m.id, m.name);
    g.defaultPython = defaultPython_;
    SettingsDialog::ProjectPart p;
    if (project_) {
        // The Python box may hold an edit not yet saved.
        captureWorkspace();
        p.open = true;
        p.name = project_->name();
        p.root = project_->root();
        p.projectFile = project_->settingsDir() + QStringLiteral("/project.json");
        p.interpreter = project_->interpreter;
        p.detected = project_->detectedPython();
        p.exclude = project_->exclude;
    }
    auto *d = new SettingsDialog(g, p, this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setApplyHandler([this, d](QString *err) { return applySettings(d, err); });
    connect(d, &SettingsDialog::openSettingsFileRequested, this,
            [this] { openPath(settings_.path()); });
    d->tabs()->setCurrentIndex(tab);
    settingsDialog_ = d;
    d->show();
    return d;
}

bool MainWindow::applySettings(SettingsDialog *d, QString *error) {
    SettingsDialog::Global g = d->global();
    if (!d->fileTypesPage()->isEdited()) {
        // The language dialog can have changed these since this one opened.
        g.values.fileTypes = settings_.fileTypes();
        g.values.fileOpeners = settings_.fileOpeners();
    }

    // settings.json first: if it cannot be written, nothing else changes.
    const QString toolsBefore = settings_.toolsPython();
    if (!settings_.write(g.values, error)) return false;
    applyAppSettings();
    if (settings_.toolsPython() != toolsBefore)
        appendConsole(tr("[pybenchide] tools interpreter: %1\n")
                          .arg(settings_.toolsPython().isEmpty() ? tr("not set")
                                                                 : settings_.toolsPython()),
                      false);

    if (g.appearance != appearance_) setAppearance(g.appearance);

    // The interpreter for loose files lives in QSettings, where the Python
    // box keeps it without a project.
    {
        QSettings s = appState();
        if (s.value("python").toString() != g.noProjectPython) s.setValue("python", g.noProjectPython);
    }
    if (!project_ && pythonEdit_->text().trimmed() != g.noProjectPython) {
        pythonEdit_->setText(g.noProjectPython);
        updatePythonPlaceholder();
        if (lang_.state() != LspClient::State::Stopped) restartLanguageServer();
    }

    const SettingsDialog::ProjectPart p = d->project();
    if (project_ && p.open && p.root == project_->root()) {
        const bool pyChanged = p.interpreter != pythonEdit_->text().trimmed();
        const bool exChanged = p.exclude != project_->exclude;
        if (pyChanged) {
            // The Python box is the project's interpreter; saveSettings()
            // writes it to project.json from there.
            pythonEdit_->setText(p.interpreter);
            updatePythonPlaceholder();
        }
        if (exChanged) {
            if (tree_->root() == project_->root()) project_->expanded = tree_->expandedPaths();
            project_->exclude = p.exclude;
        }
        if (pyChanged || exChanged) saveSettings();
        if (exChanged) tree_->setRoot(project_->root(), project_->exclude, project_->expanded);
        if (pyChanged && lang_.state() != LspClient::State::Stopped) restartLanguageServer();
    }
    statusBar()->showMessage(tr("Settings applied"), 4000);
    return true;
}
