// src/mainwindow_project.cpp
//
// MainWindow: projects, workspace state, recents, tree renames and deletes.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include <aced/grammar.h>

void MainWindow::openFolderDialog() {
    const QString start = project_ ? project_->root() : QDir::homePath();
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Open Folder"), start);
    if (!dir.isEmpty()) openProject(dir);
}

bool MainWindow::openProject(const QString &dir) {
    if (isRunning()) {
        statusBar()->showMessage(tr("Stop the running programs first"), 5000);
        return false;
    }
    const QString root = DebugSession::normalizePath(dir);
    if (!QFileInfo(root).isDir()) {
        appendConsole(tr("[pybenchide] not a folder: %1\n").arg(dir), true);
        return false;
    }
    if (project_ && project_->root() == root) {
        treeDock_->show();
        return true;
    }
    if (project_) {
        if (!closeProject()) return false;
    } else {
        // Loose tabs stay open and become part of the project's workspace;
        // the app-wide interpreter, arguments and watches are kept for when
        // no project is open again.
        saveSettings();
    }

    auto p = std::make_unique<Project>();
    QString err;
    if (!p->open(root, &err)) {
        appendConsole(tr("[pybenchide] cannot open project: %1\n").arg(err), true);
        statusBar()->showMessage(err, 8000);
        loadAppRunSettings();
        return false;
    }
    for (const QString &w : p->warnings()) appendConsole(tr("[pybenchide] %1\n").arg(w), true);
    project_ = std::move(p);
    recents::addProject(root);
    recents::setLastProject(root);
    restoreWorkspace();
    treeDock_->show();
    saveSettings();  // loose tabs into workspace.json
    updateActions();
    updateTitle();
    statusBar()->showMessage(tr("Project: %1").arg(QDir::toNativeSeparators(root)), 5000);
    restartLanguageServer();
    updateVenvBar();
    return true;
}

bool MainWindow::closeProject() {
    if (!project_) return true;
    if (isRunning()) {
        statusBar()->showMessage(tr("Stop the running programs first"), 5000);
        return false;
    }
    saveSettings();  // with the tabs still open, so they come back next time
    if (!closeAllTabs()) return false;
    project_.reset();
    recents::setLastProject(QString());
    tree_->setRoot(QString());
    treeDock_->hide();
    loadAppRunSettings();
    lang_.stop();  // its tabs are closed; the next Python file starts it again
    updateVenvBar();
    updateActions();
    updateTitle();
    return true;
}

bool MainWindow::reopenLastProject() {
    if (!recents::reopenLastProject()) return false;
    const QString last = recents::lastProject();
    if (last.isEmpty() || !QFileInfo(last).isDir()) return false;
    return openProject(last);
}

void MainWindow::captureWorkspace() {
    project_->interpreter = pythonEdit_->text().trimmed();
    storeArgs();
    project_->watches = watchExpressions();
    project_->openFiles.clear();
    for (int i = 0; i < tabs_->count(); ++i) {
        auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(i));
        // Library tabs are where a debug run went, not files the user opened.
        if (!ed || libraryEditors_.contains(ed)) continue;
        const aced::Position c = ed->cursor();
        project_->openFiles.append({pathOf(ed), c.row, c.column});
    }
    project_->currentFile = currentEditor() && !libraryEditors_.contains(currentEditor())
                                ? pathOf(currentEditor())
                                : QString();
    if (tree_->root() == project_->root()) project_->expanded = tree_->expandedPaths();
}

void MainWindow::restoreWorkspace() {
    restoring_ = true;
    pythonEdit_->setText(project_->interpreter);
    rebuildRunCombo();
    loadArgs();
    setWatches(project_->watches);
    tree_->setRoot(project_->root(), project_->exclude, project_->expanded);
    for (const Project::OpenFile &f : std::as_const(project_->openFiles)) {
        if (!QFileInfo(f.path).isFile()) continue;  // gone since: dropped quietly
        if (EditorWidget *ed = openPath(f.path)) ed->setCursor({f.row, f.column});
    }
    if (!project_->currentFile.isEmpty() && editorForPath(project_->currentFile))
        openPath(project_->currentFile);
    restoring_ = false;
    updatePythonPlaceholder();
    if (EditorWidget *ed = currentEditor()) tree_->revealPath(pathOf(ed));
}

void MainWindow::rebuildRecentMenu() {
    recentMenu_->clear();
    const QStringList projects = recents::projects();
    const QStringList files = recents::files();
    const QString home = QDir::homePath() + QLatin1Char('/');
    const auto label = [&home](const QString &p) {
        QString l = p.startsWith(home) ? QStringLiteral("~/") + p.mid(home.size()) : p;
        l.replace(QLatin1Char('&'), QStringLiteral("&&"));
        return QDir::toNativeSeparators(l);
    };
    if (!projects.isEmpty()) {
        recentMenu_->addSection(tr("Projects"));
        for (const QString &p : projects)
            recentMenu_->addAction(label(p), this, [this, p] { openProject(p); })
                ->setData(p);
    }
    if (!files.isEmpty()) {
        recentMenu_->addSection(tr("Files"));
        for (const QString &f : files)
            recentMenu_->addAction(label(f), this, [this, f] { openPath(f); })->setData(f);
    }
    if (projects.isEmpty() && files.isEmpty()) {
        recentMenu_->addAction(tr("(none)"))->setEnabled(false);
        return;
    }
    recentMenu_->addSeparator();
    recentMenu_->addAction(tr("Clear Recent"), this, [] { recents::clear(); });
}

void MainWindow::onPathRenamed(const QString &from, const QString &to) {
    const QString f = QDir::cleanPath(from);
    const QString prefix = f + QLatin1Char('/');
    QList<QPair<QString, EditorWidget *>> moved;
    for (auto it = editors_.cbegin(); it != editors_.cend(); ++it)
        if (it.key() == f || it.key().startsWith(prefix)) moved.append({it.key(), it.value()});
    for (const auto &m : moved) {
        const QString newKey =
            DebugSession::normalizePath(QDir::cleanPath(to) + m.first.mid(f.size()));
        editors_.remove(m.first);
        editors_.insert(newKey, m.second);
        fileWatch_.unwatch(m.first);
        fileWatch_.watch(newKey);
        lang_.renameEditor(m.second, newKey);
        // A new extension brings its highlighting (notes.txt -> notes.py),
        // unless the tab's mode had been set by hand to something else.
        const QString oldMode =
            QString::fromStdString(aced::Grammar::modeForFilename(m.first.toStdString()));
        const QString newMode =
            QString::fromStdString(aced::Grammar::modeForFilename(newKey.toStdString()));
        if (oldMode != newMode && m.second->mode() == oldMode) m.second->setMode(newMode);
        for (DebugSession *d : liveDebugSessions()) d->setBreakpoints(m.first, {});
        const int i = tabs_->indexOf(m.second);
        if (i >= 0) tabs_->setTabToolTip(i, newKey);
        updateTabLabel(m.second);
        // Its breakpoints, under the new name.
        bpDirty_.insert(m.second);
        bpTimer_.start();
    }
    const bool configs = project_ && project_->renamePath(f, to);
    if (configs) rebuildRunCombo();
    if (!moved.isEmpty() || configs) {
        updateTitle();
        saveSettings();
    }
}

void MainWindow::onPathRemoved(const QString &path) {
    const QString p = QDir::cleanPath(path);
    const QString prefix = p + QLatin1Char('/');
    QList<EditorWidget *> gone;
    for (auto it = editors_.cbegin(); it != editors_.cend(); ++it)
        if (it.key() == p || it.key().startsWith(prefix)) gone.append(it.value());
    for (EditorWidget *ed : gone) forceCloseEditor(ed);
    if (!gone.isEmpty()) saveSettings();
}

// --- breakpoints -----------------------------------------------------------
