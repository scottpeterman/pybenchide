// src/mainwindow_editors.cpp
//
// MainWindow: editor tabs, library files, the editor menu, find, disk changes.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

EditorWidget *MainWindow::editorForPath(const QString &path) const {
    return editors_.value(DebugSession::normalizePath(path), nullptr);
}

EditorWidget *MainWindow::currentEditor() const {
    return qobject_cast<EditorWidget *>(tabs_->currentWidget());
}

QString MainWindow::pathOf(EditorWidget *ed) const { return editors_.key(ed); }

EditorWidget *MainWindow::openPath(const QString &path) {
    const QString key = DebugSession::normalizePath(path);
    if (EditorWidget *ed = editors_.value(key, nullptr)) {
        tabs_->setCurrentWidget(ed);
        return ed;
    }
    auto *ed = new EditorWidget(tabs_);
    ed->setEditorPalette(palette_);
    ed->setEditorFont(editorFont());
    if (grammar_) ed->setGrammar(grammar_.get());
    QString err;
    if (!ed->openFile(key, &err)) {
        delete ed;
        appendConsole(tr("[pybenchide] cannot open %1: %2\n").arg(path, err), true);
        return nullptr;
    }
    ed->setMarkerLaneVisible(true);
    editors_.insert(key, ed);
    fileWatch_.watch(key);
    // Cmd+click and diagnostic tooltips are read off the viewport.
    ed->viewport()->installEventFilter(this);
    lang_.addEditor(ed, key);
    assist_->attach(ed);
    if (LanguageService::isPythonPath(key) && (lang_.state() == LspClient::State::Stopped))
        restartLanguageServer();
    showDiagnosticBands(ed);
    if (!restoring_ && !openingLibrary_) recents::addFile(key);
    const int idx = tabs_->addTab(ed, QFileInfo(key).fileName());
    tabs_->setTabToolTip(idx, key);
    tabs_->setCurrentIndex(idx);

    // Typing pushes back diagnostics that are waiting to be shown.
    connect(ed, &EditorWidget::textChanged, this, [this, ed] {
        if (diagTimer_.isActive()) diagTimer_.start();
        // The bar's matches are ranges into text that just changed.
        // Scheduled, not immediate: a replace-all is one signal per match,
        // and refresh() scans the whole file (anyeditqt hung on 1M lines).
        if (findBar_ && findBar_->isVisible() && findBar_->editor() == ed)
            findBar_->scheduleRefresh();
    });
    connect(ed, &EditorWidget::markerLaneClicked, this,
            [this, ed](int row, Qt::KeyboardModifiers) { toggleBreakpoint(ed, row); });
    connect(ed, &EditorWidget::contextMenuRequested, this,
            [this, ed](const QPoint &viewportPos, const QPoint &globalPos) {
                std::unique_ptr<QMenu> menu(buildEditorMenu(ed, viewportPos));
                if (menu) menu->exec(globalPos);
            });
    connect(ed, &EditorWidget::lineMarkersChanged, this, [this, ed] { onMarkersChanged(ed); });
    connect(ed, &EditorWidget::modifiedChanged, this, [this, ed](bool) {
        updateTabLabel(ed);
        updateTitle();
    });
    updateActions();
    return ed;
}

void MainWindow::openDialog() {
    const QString start = currentEditor() ? QFileInfo(pathOf(currentEditor())).absolutePath()
                                          : QString();
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Open"), start, tr("Python (*.py *.pyw);;All files (*)"));
    for (const QString &f : files) openPath(f);
}

bool MainWindow::saveEditor(EditorWidget *ed) {
    const QString path = pathOf(ed);
    if (diskConflict_.contains(ed)) {
        // Keep Mine was never chosen: the file on disk is newer than this tab.
        const auto b = QMessageBox::question(
            this, tr("File changed on disk"),
            tr("%1 has changed on disk since it was opened. Overwrite it with this tab's text?")
                .arg(QFileInfo(path).fileName()),
            QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel);
        if (b != QMessageBox::Save) return false;
    }
    QString err;
    if (!ed->saveFile(path, &err)) {
        appendConsole(tr("[pybenchide] save failed: %1\n").arg(err), true);
        return false;
    }
    fileWatch_.noteSaved(path);
    diskConflict_.remove(ed);
    diskDeleted_.remove(ed);
    diskDeletedKept_.remove(ed);
    updateTabLabel(ed);
    updateDiskBar();
    lang_.editorSaved(ed);
    return true;
}

void MainWindow::closeTab(int index) {
    auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(index));
    if (!ed) return;
    if (ed->isModified()) {
        const auto b = QMessageBox::question(
            this, tr("Unsaved changes"),
            tr("Discard unsaved changes to %1?").arg(tabs_->tabText(index)),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
        if (b != QMessageBox::Discard) return;
    }
    forceCloseEditor(ed);
}

void MainWindow::forceCloseEditor(EditorWidget *ed) {
    const int index = tabs_->indexOf(ed);
    const QString path = pathOf(ed);
    bpDirty_.remove(ed);
    if (findBar_ && findBar_->editor() == ed) findBar_->setEditor(nullptr);
    libraryEditors_.remove(ed);
    diskConflict_.remove(ed);
    diskDeleted_.remove(ed);
    diskDeletedKept_.remove(ed);
    fileWatch_.unwatch(path);
    editors_.remove(path);
    lang_.removeEditor(ed);
    assist_->detach(ed);
    diagBands_.remove(ed);
    const bool hadBreakpoints = !allBreakpointRows(ed).isEmpty();
    bpProps_.remove(ed);
    // Its breakpoints go with it, on every adapter too.
    for (DebugSession *d : liveDebugSessions()) d->setBreakpoints(path, {});
    if (index >= 0) tabs_->removeTab(index);
    ed->deleteLater();
    updateActions();
    updateTitle();
    if (hadBreakpoints) Q_EMIT breakpointsChanged();
}

bool MainWindow::closeAllTabs() {
    QStringList dirty;
    for (int i = 0; i < tabs_->count(); ++i) {
        auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(i));
        if (ed && ed->isModified()) dirty << QFileInfo(pathOf(ed)).fileName();
    }
    if (!dirty.isEmpty()) {
        const auto b = QMessageBox::question(
            this, tr("Unsaved changes"),
            tr("Discard unsaved changes to %1?").arg(dirty.join(", ")),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
        if (b != QMessageBox::Discard) return false;
    }
    while (tabs_->count() > 0)
        if (auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(0)))
            forceCloseEditor(ed);
        else
            tabs_->removeTab(0);
    return true;
}

// --- projects --------------------------------------------------------------

bool MainWindow::isLibraryPath(const QString &path) const {
    if (path.isEmpty()) return false;
    const QString p = QDir::fromNativeSeparators(DebugSession::normalizePath(path));
    if (p.contains(QLatin1String("/site-packages/")) || p.contains(QLatin1String("/dist-packages/")))
        return true;
    QString root = project_ ? project_->root()
                            : (!current_ || current_->script().isEmpty()
                                   ? QString()
                                   : QFileInfo(DebugSession::normalizePath(current_->script()))
                                                          .absolutePath());
    if (root.isEmpty()) return false;
    root = QDir::fromNativeSeparators(root);
    if (!root.endsWith('/')) root += '/';
    return !p.startsWith(root);
}

EditorWidget *MainWindow::openFramePath(const QString &path) {
    const bool wasOpen = editorForPath(path) != nullptr;
    const bool library = !wasOpen && isLibraryPath(path);
    openingLibrary_ = library;
    EditorWidget *ed = openPath(path);
    openingLibrary_ = false;
    if (ed && library) {
        ed->setReadOnly(true);
        libraryEditors_.insert(ed);
        const int i = tabs_->indexOf(ed);
        if (i >= 0) {
            tabs_->tabBar()->setTabTextColor(
                i, tabs_->palette().color(QPalette::Disabled, QPalette::WindowText));
            tabs_->setTabToolTip(i, tr("Library code, read-only: %1")
                                        .arg(QDir::toNativeSeparators(pathOf(ed))));
        }
        updateLibraryBar();
    }
    return ed;
}

void MainWindow::unlockLibraryEditor(EditorWidget *ed) {
    if (!ed || !libraryEditors_.remove(ed)) return;
    ed->setReadOnly(false);
    const int i = tabs_->indexOf(ed);
    if (i >= 0) {
        tabs_->tabBar()->setTabTextColor(i, QColor());
        tabs_->setTabToolTip(i, pathOf(ed));
    }
    updateLibraryBar();
    ed->setFocus(Qt::OtherFocusReason);
}

void MainWindow::updateLibraryBar() {
    if (!libraryBar_) return;
    EditorWidget *ed = currentEditor();
    const bool show = ed && libraryEditors_.contains(ed);
    if (show) {
        libraryBarText_->setText(
            tr("Library code, opened read-only by the debugger: %1")
                .arg(QDir::toNativeSeparators(pathOf(ed))));
        // Amber, light or dark to suit the appearance. Not the palette's
        // highlight: this has to read as a warning in both.
        libraryBar_->setStyleSheet(
            dark_ ? QStringLiteral("QFrame#libraryBar { background: #4a3f14; }"
                                   " QLabel#libraryBarText { color: #f0e0a0; }")
                  : QStringLiteral("QFrame#libraryBar { background: #fff4c2; }"
                                   " QLabel#libraryBarText { color: #3d3000; }"));
    }
    libraryBar_->setVisible(show);
}

// --- Edit menu -------------------------------------------------------------
//
// Undo, Redo, Cut, Copy, Paste and Select All, Indent and Unindent are keys
// the editor already handles itself, and other widgets have their own (the
// REPL line, the Python and Args boxes, the terminals). A window-wide shortcut
// would win over the focused widget, so Cmd+V in the REPL line would paste
// into the editor, and Ctrl+C in a terminal tab would copy instead of
// interrupting. So these actions SHOW their keys and never take them: a
// WidgetShortcut on an action that is on no widget but a menu can never fire.
// anyeditqt's own Edit menu does the same. Chosen from the menu, they act on
// the focused line edit if there is one, otherwise on the editor in front.
//
// Toggle Comment, Duplicate Line and Go to Line are new keys, and they are
// bound to the editor area alone (WidgetWithChildrenShortcut on the tab
// widget): Ctrl+D in a Linux terminal is still end-of-file.

QString MainWindow::expressionAtCaret(EditorWidget *ed) const {
    if (!ed) return QString();
    if (ed->hasSelection()) {
        const aced::Range r = ed->selection();
        if (r.start.row != r.end.row) return QString();  // a watch is one line
        return QString::fromStdString(ed->document()->textInRange(r)).trimmed();
    }
    const aced::Position c = ed->cursor();
    if (c.row < 0 || c.row >= ed->document()->lineCount()) return QString();
    return expressionAt(ed->document()->line(c.row), c.column);
}

// After Add / Remove Breakpoint, in both of the editor's menus: Enable or
// Disable, and Edit Breakpoint (Add Conditional Breakpoint on a row without
// one).
void MainWindow::addBreakpointEntries(QMenu *menu, EditorWidget *ed, int row) {
    const bool has = hasBreakpointAt(ed, row);
    if (has) {
        const bool on = isBreakpointEnabled(ed, row);
        QAction *en = menu->addAction(on ? tr("Disable Breakpoint") : tr("Enable Breakpoint"),
                                      this, [this, ed, row, on] { setBreakpointEnabled(ed, row, !on); });
        en->setObjectName("menuEnableBreakpoint");
    }
    QAction *edit = menu->addAction(has ? tr("Edit Breakpoint...") : tr("Add Conditional Breakpoint..."),
                                    this, [this, ed, row] { editBreakpoint(ed, row); });
    edit->setObjectName("menuEditBreakpoint");
}

QMenu *MainWindow::buildEditorMenu(EditorWidget *ed, const QPoint &viewportPos) {
    if (!ed) return nullptr;
    auto *menu = new QMenu(this);
    menu->setObjectName("editorMenu");
    const QString path = pathOf(ed);
    const bool library = libraryEditors_.contains(ed);
    const DebugSession *paused = pausedSession();

    // The marker lane: the row's breakpoint, and nothing that acts on text.
    const int laneRow = ed->markerLaneRowAt(QPointF(viewportPos));
    if (laneRow >= 0) {
        const bool has = hasBreakpointAt(ed, laneRow);
        QAction *bp = menu->addAction(has ? tr("Remove Breakpoint") : tr("Add Breakpoint"), this,
                                      [this, ed, laneRow] { toggleBreakpoint(ed, laneRow); });
        bp->setObjectName("menuLaneBreakpoint");
        bp->setIcon(toolicons::icon(toolicons::Kind::Breakpoint, dark_));
        addBreakpointEntries(menu, ed, laneRow);
        return menu;
    }

    // Act on what was clicked: inside the selection keeps it; anywhere else
    // puts the caret there first, as PyCharm and VS Code do.
    const aced::Position at = ed->positionForPoint(QPointF(viewportPos));
    if (!(ed->hasSelection() && ed->selection().contains(at))) ed->setCursor(at);
    if (tabs_->currentWidget() != ed) tabs_->setCurrentWidget(ed);
    ed->setFocus(Qt::OtherFocusReason);
    syncEditActions();  // the clipboard entries' state, for this editor
    updateActions();

    // Run and Debug this file, as the tree's menu does: its configuration,
    // added if it has none, becomes the selected one.
    if (LanguageService::isPythonPath(path)) {
        // A package's __main__.py starts as its module, and says so.
        const QString module = project_ ? project_->moduleForMain(path) : QString();
        const QString name = module.isEmpty() ? QFileInfo(path).fileName() : module;
        QAction *run = menu->addAction(tr("Run '%1'").arg(name), this,
                                       [this, path] { runFile(path); });
        run->setObjectName("menuRunFile");
        run->setIcon(toolicons::icon(toolicons::Kind::Start, dark_));
        QAction *dbg = menu->addAction(tr("Debug '%1'").arg(name), this,
                                       [this, path] { debugFile(path); });
        dbg->setObjectName("menuDebugFile");
        dbg->setIcon(toolicons::icon(toolicons::Kind::Debug, dark_));
        // Library code is not this project's to run.
        run->setEnabled(!library);
        dbg->setEnabled(!library);
        menu->addSeparator();
    }

    // The Edit menu's own actions, so keys, state and behaviour match.
    for (QAction *a : {cutAct_, copyAct_, pasteAct_}) menu->addAction(a);
    menu->addSeparator();
    menu->addAction(selectAllAct_);
    menu->addAction(commentAct_);

    if (LanguageService::isPythonPath(path)) {
        menu->addSeparator();
        const bool ls = lang_.state() == LspClient::State::Ready;
        QAction *def = menu->addAction(gotoDefAct_->text(), this, [this, ed] {
            goToDefinition(ed, ed->cursor());
        });
        def->setObjectName("menuGoToDefinition");
        def->setShortcut(gotoDefAct_->shortcut());
        def->setEnabled(ls);
        QAction *refs = menu->addAction(refsAct_->text(), this, [this, ed] {
            findReferences(ed, ed->cursor());
        });
        refs->setObjectName("menuFindReferences");
        refs->setShortcut(refsAct_->shortcut());
        refs->setEnabled(ls);
    }

    menu->addSeparator();
    const int row = ed->cursor().row;
    const bool hasBp = hasBreakpointAt(ed, row);
    QAction *bp = menu->addAction(hasBp ? tr("Remove Breakpoint") : tr("Add Breakpoint"), this,
                                  [this, ed, row] { toggleBreakpoint(ed, row); });
    bp->setObjectName("menuToggleBreakpoint");
    bp->setShortcut(bpAct_->shortcut());
    bp->setIcon(toolicons::icon(toolicons::Kind::Breakpoint, dark_));
    addBreakpointEntries(menu, ed, row);

    // The expression these two act on, in their text, so it is clear what
    // was picked up; cut short when long.
    const QString expr = expressionAtCaret(ed);
    const QString shown = expr.size() > 40 ? expr.left(37) + QStringLiteral("...") : expr;
    QAction *eval = menu->addAction(
        expr.isEmpty() ? tr("Evaluate Expression...") : tr("Evaluate '%1'...").arg(shown), this,
        [this] { openEvaluate(); });
    eval->setObjectName("menuEvaluate");
    eval->setShortcut(evalAct_->shortcut());
    eval->setEnabled(paused != nullptr);  // the dialog takes it from the caret
    QAction *watch = menu->addAction(
        expr.isEmpty() ? tr("Add to Watches") : tr("Add '%1' to Watches").arg(shown), this,
        [this, expr] {
            addWatch(expr);
            statusBar()->showMessage(tr("Added to Watches: %1").arg(expr), 4000);
        });
    watch->setObjectName("menuAddWatch");
    watch->setEnabled(!expr.isEmpty());  // a watch can wait for the next pause
    return menu;
}

void MainWindow::showFind(bool withReplace) {
    EditorWidget *ed = currentEditor();
    if (!ed) return;
    findBar_->setEditor(ed);
    findBar_->activate(withReplace);
}

bool MainWindow::goToLine(EditorWidget *ed, const QString &spec) {
    int row = 0, column = 0;
    if (!ed || !editcmd::parseLineSpec(spec, &row, &column)) return false;
    // A jump, so Navigate → Back returns from it.
    back_.push_back({pathOf(ed), ed->cursor()});
    if (back_.size() > 100) back_.remove(0);
    showPosition(ed, ed->document()->clamp({std::min(row, ed->document()->lineCount() - 1), column}));
    return true;
}

void MainWindow::goToLineDialog() {
    EditorWidget *ed = currentEditor();
    if (!ed) return;
    const aced::Position c = ed->cursor();
    const QString current = QStringLiteral("%1:%2").arg(c.row + 1).arg(c.column + 1);
    bool ok = false;
    const QString spec = QInputDialog::getText(
        this, tr("Go to Line"),
        tr("[Line] [:column] (1 to %1):").arg(ed->document()->lineCount()), QLineEdit::Normal,
        current, &ok);
    if (!ok || spec.trimmed().isEmpty()) return;
    if (!goToLine(ed, spec)) statusBar()->showMessage(tr("Not a line number: %1").arg(spec), 3000);
}

// --- files changed on disk -------------------------------------------------

void MainWindow::updateTabLabel(EditorWidget *ed) {
    const int i = tabs_->indexOf(ed);
    if (i < 0) return;
    QString text = QFileInfo(pathOf(ed)).fileName();
    if (ed->isModified()) text += QStringLiteral(" *");
    if (diskDeleted_.contains(ed)) text += tr(" (deleted)");
    tabs_->setTabText(i, text);
}

void MainWindow::onDiskChanged(const QString &path) {
    EditorWidget *ed = editorForPath(path);
    if (!ed) return;
    diskDeleted_.remove(ed);
    diskDeletedKept_.remove(ed);
    if (ed->isModified()) {
        diskConflict_.insert(ed);
        statusBar()->showMessage(
            tr("%1 changed on disk; the tab has unsaved changes").arg(QFileInfo(path).fileName()),
            5000);
    } else {
        diskConflict_.remove(ed);
        reloadFromDisk(ed);
    }
    updateTabLabel(ed);
    updateDiskBar();
}

void MainWindow::onDiskRemoved(const QString &path) {
    EditorWidget *ed = editorForPath(path);
    if (!ed) return;
    // Nothing on disk to conflict with any more; the text in the tab is now
    // the only copy, so it stays.
    diskConflict_.remove(ed);
    diskDeleted_.insert(ed);
    diskDeletedKept_.remove(ed);
    updateTabLabel(ed);
    updateDiskBar();
}

bool MainWindow::reloadFromDisk(EditorWidget *ed) {
    if (!ed) return false;
    const QString path = pathOf(ed);
    // openFile() clears markers and puts the caret at the top: note them by
    // row first. The execution arrow is the session's, not the file's, but it
    // belongs on the same line of the new text until the next stop moves it.
    struct Mark {
        int row;
        LM kind;
        BreakpointProps props;
    };
    QVector<Mark> marks;
    for (LM k : {LM::Breakpoint, LM::UnverifiedBreakpoint, LM::DisabledBreakpoint,
                 LM::ExecutionPoint})
        for (int r : ed->lineMarkerRows(k))
            marks.append({r, k, k == LM::ExecutionPoint ? BreakpointProps{}
                                                        : breakpointProps(ed, r)});
    bpProps_.remove(ed);  // the ids are about to go; re-keyed below
    const aced::Position caret = ed->cursor();
    const int top = ed->firstVisibleRow();
    const bool readOnly = ed->isReadOnly();
    const QString mode = ed->mode();
    QString err;
    if (!ed->openFile(path, &err)) {
        appendConsole(tr("[pybenchide] cannot reload %1: %2\n").arg(path, err), true);
        return false;
    }
    // openFile() picks the mode from the name again; keep whatever the tab had.
    if (ed->mode() != mode) ed->setMode(mode);
    ed->setReadOnly(readOnly);
    const int rows = ed->document()->lineCount();
    // A breakpoint past the new end is dropped rather than piled onto the
    // last line, where it would stop somewhere nobody put it.
    for (const Mark &m : marks) {
        if (m.row >= rows) continue;
        const int id = ed->addLineMarker(m.row, m.kind);
        if (id > 0 && !m.props.isEmpty()) bpProps_[ed].insert(id, m.props);
    }
    ed->setCursor(ed->document()->clamp(caret));
    ed->scrollToRow(std::min(top, rows - 1));
    fileWatch_.accept(path);
    diskConflict_.remove(ed);
    showDiagnosticBands(ed);
    updateTabLabel(ed);
    updateDiskBar();
    statusBar()->showMessage(tr("Reloaded %1 from disk").arg(QFileInfo(path).fileName()), 4000);
    return true;
}

void MainWindow::resolveDiskBar(EditorWidget *ed, bool takeDisk) {
    if (!ed) return;
    if (diskConflict_.contains(ed)) {
        if (takeDisk) {
            reloadFromDisk(ed);
        } else {
            // Keep Mine: the disk's version is now the one this tab knows
            // about, so Save overwrites it without asking again.
            diskConflict_.remove(ed);
            fileWatch_.accept(pathOf(ed));
        }
    } else if (diskDeleted_.contains(ed)) {
        if (takeDisk) {
            // Close: what the file's deletion asked for. Unsaved edits still
            // get closeTab()'s question.
            const int i = tabs_->indexOf(ed);
            if (i >= 0) closeTab(i);
            return;
        }
        diskDeletedKept_.insert(ed);
    }
    updateTabLabel(ed);
    updateDiskBar();
}

void MainWindow::updateDiskBar() {
    if (!diskBar_) return;
    EditorWidget *ed = currentEditor();
    const bool conflict = ed && diskConflict_.contains(ed);
    const bool deleted = ed && diskDeleted_.contains(ed) && !diskDeletedKept_.contains(ed);
    if (conflict || deleted) {
        const QString name = QDir::toNativeSeparators(pathOf(ed));
        if (conflict) {
            diskBarText_->setText(
                tr("Changed on disk, and this tab has unsaved changes: %1").arg(name));
            diskTake_->setText(tr("Reload"));
            diskTake_->setToolTip(tr("Discard this tab's changes and load the file from disk"));
            diskKeep_->setText(tr("Keep Mine"));
            diskKeep_->setToolTip(tr("Keep this tab's text; Save will overwrite the file"));
        } else {
            diskBarText_->setText(tr("Deleted on disk: %1").arg(name));
            diskTake_->setText(tr("Close"));
            diskTake_->setToolTip(tr("Close the tab"));
            diskKeep_->setText(tr("Keep"));
            diskKeep_->setToolTip(tr("Keep the tab open; Save will recreate the file"));
        }
        diskBar_->setStyleSheet(
            dark_ ? QStringLiteral("QFrame#diskBar { background: #4a3f14; }"
                                   " QLabel#diskBarText { color: #f0e0a0; }")
                  : QStringLiteral("QFrame#diskBar { background: #fff4c2; }"
                                   " QLabel#diskBarText { color: #3d3000; }"));
    }
    diskBar_->setVisible(conflict || deleted);
}
