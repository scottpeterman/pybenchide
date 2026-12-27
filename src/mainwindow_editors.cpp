// src/mainwindow_editors.cpp
//
// MainWindow: editor tabs, library files, the editor menu, find, disk changes.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "editorfolds.h"
#include "mainwindow_p.h"

#include "plugindocument.h"
#include "plugintab.h"

#include <QAbstractButton>
#include <QClipboard>

#include "filetypes.h"
#include "fsutil.h"

namespace {
// A text file above this is asked about: Find in Files' limit too.
constexpr qint64 kAskAboveBytes = 10 * 1024 * 1024;
constexpr int kClosedTabs = 30;
}  // namespace

EditorWidget *MainWindow::editorForPath(const QString &path) const {
    return editors_.value(DebugSession::normalizePath(path), nullptr);
}

EditorWidget *MainWindow::currentEditor() const {
    return qobject_cast<EditorWidget *>(tabs_->currentWidget());
}

QString MainWindow::pathOf(EditorWidget *ed) const { return editors_.key(ed); }

MainWindow::OpenChoice MainWindow::askHowToOpen(const QString &path, bool binary) {
    if (openQuestion_) return openQuestion_(path, binary);
    const QFileInfo fi(path);
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(tr("Open File"));
    QPushButton *system = nullptr, *reveal = nullptr;
    if (binary) {
        box.setText(tr("%1 is not a text file.").arg(fi.fileName()));
        // Not for a program: that would run it.
        if (!fsutil::isProgram(path))
            system = box.addButton(tr("Open with System App"), QMessageBox::AcceptRole);
        reveal = box.addButton(tr("Reveal in %1").arg(fsutil::fileManagerName()),
                               QMessageBox::AcceptRole);
    } else {
        box.setText(tr("%1 is %2. Open it in the editor?")
                        .arg(fi.fileName(), locale().formattedDataSize(fi.size())));
    }
    QPushButton *text = box.addButton(binary ? tr("Open as Text") : tr("Open"),
                                      QMessageBox::AcceptRole);
    box.setDefaultButton(system ? system : reveal ? reveal : text);
    box.setEscapeButton(box.addButton(QMessageBox::Cancel));
    box.exec();
    QAbstractButton *b = box.clickedButton();
    if (b == text) return OpenChoice::AsText;
    if (system && b == system) return OpenChoice::System;
    if (reveal && b == reveal) return OpenChoice::Reveal;
    return OpenChoice::Cancel;
}

EditorWidget *MainWindow::openAssociated(const QString &path) {
    const QString how = filetypes::valueFor(path, settings_.fileOpeners());
    // A tab that has it open already is where its unsaved changes are.
    if (how.isEmpty() || how == filetypes::kOpenInEditor || editorForPath(path) ||
        !QFileInfo(path).isFile())
        return openPath(path);
    if (how.startsWith(filetypes::kOpenInPlugin)) {
        const QString id = how.mid(filetypes::kOpenInPlugin.size());
        if (findPlugin(id).isValid()) {
            openInPlugin(id, path);
            return nullptr;
        }
        appendConsole(tr("[pybenchide] there is no plugin \"%1\" to open %2 with (Settings > File "
                         "Types); it is in the editor\n").arg(id, path), true);
        return openPath(path);
    }
    QString why;
    bool ok = false;
    if (how == filetypes::kOpenWithSystem) {
        // Opening a program this way runs it, which "*" or "*.bat" must not
        // do to a double click.
        if (fsutil::isProgram(path)) return openPath(path);
        ok = systemOpener_ ? systemOpener_(path) : fsutil::openWithSystem(path);
        if (!ok) why = tr("no application opened it");
    } else {
        ok = fsutil::openWithCommand(how, path, &why);
    }
    const QString name = QFileInfo(path).fileName();
    if (ok) {
        statusBar()->showMessage(tr("Opened %1 outside pybenchide").arg(name), 4000);
    } else {
        appendConsole(tr("[pybenchide] cannot open %1: %2 (Settings > File Types)\n").arg(path, why),
                      true);
        statusBar()->showMessage(tr("Cannot open %1: %2").arg(name, why), 8000);
    }
    return nullptr;
}

EditorWidget *MainWindow::openPath(const QString &path) {
    const QString key = DebugSession::normalizePath(path);
    if (EditorWidget *ed = editors_.value(key, nullptr)) {
        tabs_->setCurrentWidget(ed);
        return ed;
    }
    // Every way in comes through here: the tree, Go to File, a result, the
    // command line. A tab the last session had open is not asked about again,
    // and a library frame only about not being text.
    if (!restoring_ && QFileInfo(key).isFile()) {
        // "editor" in fileAssociations has answered the question already.
        const bool binary =
            filetypes::valueFor(key, settings_.fileOpeners()) != filetypes::kOpenInEditor &&
            fsutil::isBinaryFile(key);
        const bool large = !openingLibrary_ && QFileInfo(key).size() > kAskAboveBytes;
        if (binary || large) switch (askHowToOpen(key, binary)) {
            case OpenChoice::AsText:
                break;
            case OpenChoice::System:
                if (!fsutil::openWithSystem(key))
                    appendConsole(tr("[pybenchide] no application opened %1\n").arg(path), true);
                return nullptr;
            case OpenChoice::Reveal:
                fsutil::revealInFileManager(key);
                return nullptr;
            case OpenChoice::Cancel:
                return nullptr;
            }
    }
    auto *ed = new EditorWidget(tabs_);
    ed->setEditorPalette(palette_);
    ed->setEditorFont(editorFont());
    ed->setSoftWrap(wrapAct_ && wrapAct_->isChecked());
    if (grammar_) ed->setGrammar(grammar_.get());
    QString err;
    if (!ed->openFile(key, &err)) {
        delete ed;
        appendConsole(tr("[pybenchide] cannot open %1: %2\n").arg(path, err), true);
        return nullptr;
    }
    if (const QString mode = modeForPath(key); ed->mode() != mode) ed->setMode(mode);
    ed->setMarkerLaneVisible(true);
    editors_.insert(key, ed);
    fileWatch_.watch(key);
    // Cmd+click and diagnostic tooltips are read off the viewport.
    ed->viewport()->installEventFilter(this);
    lang_.addEditor(ed, key, !openingLibrary_ && !isLibraryPath(key));
    assist_->attach(ed);
    if (LanguageService::isPythonPath(key) && (lang_.state() == LspClient::State::Stopped))
        restartLanguageServer();
    showSquiggles(ed);
    if (!restoring_ && !openingLibrary_) recents::addFile(key);
    const int idx = tabs_->addTab(ed, QFileInfo(key).fileName());
    tabs_->setTabToolTip(idx, key);
    tabs_->setCurrentIndex(idx);

    // Typing pushes back diagnostics that are waiting to be shown.
    const auto moved = [this, ed] {
        if (ed == currentEditor() && !statusTimer_.isActive()) statusTimer_.start();
    };
    connect(ed, &EditorWidget::cursorMoved, this, moved);
    connect(ed, &EditorWidget::selectionChanged, this, moved);
    connect(ed, &EditorWidget::textChanged, this, [this, ed] {
        if (ed == currentEditor()) structureTimer_.start(700);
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
        updateActions();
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

bool MainWindow::saveEditorAs(EditorWidget *ed, const QString &path) {
    if (!ed || path.isEmpty() || libraryEditors_.contains(ed)) return false;
    EditorWidget *other = editorForPath(path);
    if (other == ed) return saveEditor(ed);
    const QString shown = QDir::toNativeSeparators(path);
    if (other) {
        appendConsole(tr("[pybenchide] not saved: %1 is open in another tab\n").arg(shown), true);
        statusBar()->showMessage(
            tr("%1 is open in another tab").arg(QFileInfo(path).fileName()), 5000);
        return false;
    }
    QString err;
    if (!ed->saveFile(path, &err)) {
        appendConsole(tr("[pybenchide] save failed: %1\n").arg(err), true);
        statusBar()->showMessage(tr("Not saved: %1").arg(err), 5000);
        return false;
    }
    // Its name only now: until the file exists a folder that is a link (/tmp
    // on a Mac) is not resolved, and the debugger speaks resolved paths.
    const QString key = DebugSession::normalizePath(path);
    diskConflict_.remove(ed);
    diskDeleted_.remove(ed);
    diskDeletedKept_.remove(ed);
    rekeyEditor(pathOf(ed), key, ed);
    fileWatch_.noteSaved(key);
    lang_.editorSaved(ed);
    if (LanguageService::isPythonPath(key) && lang_.state() == LspClient::State::Stopped)
        restartLanguageServer();
    recents::addFile(key);
    updateTitle();
    updateDiskBar();
    updateActions();
    updateStatus();
    saveSettings();
    return true;
}

void MainWindow::saveAsDialog() {
    EditorWidget *ed = currentEditor();
    if (!ed) return;
    const QString path = QFileDialog::getSaveFileName(this, tr("Save As"), pathOf(ed));
    if (!path.isEmpty()) saveEditorAs(ed, path);
}

bool MainWindow::saveAll() {
    int saved = 0, failed = 0;
    // In tab order, so the questions come in the order they are seen.
    for (int i = 0; i < tabs_->count(); ++i) {
        auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(i));
        if (!ed || !ed->isModified()) continue;
        if (saveEditor(ed)) ++saved;
        else ++failed;
    }
    const QString done = saved == 1 ? tr("Saved 1 file") : tr("Saved %1 files").arg(saved);
    statusBar()->showMessage(failed ? tr("%1, %2 not saved").arg(done).arg(failed) : done, 4000);
    return failed == 0;
}

bool MainWindow::mayDiscard(const QList<EditorWidget *> &eds) {
    QStringList dirty;
    for (EditorWidget *ed : eds)
        if (ed->isModified()) dirty << QFileInfo(pathOf(ed)).fileName();
    if (dirty.isEmpty()) return true;
    if (confirmDiscard_) return confirmDiscard_(dirty);
    return QMessageBox::question(this, tr("Unsaved changes"),
                                 tr("Discard unsaved changes to %1?").arg(dirty.join(", ")),
                                 QMessageBox::Discard | QMessageBox::Cancel,
                                 QMessageBox::Cancel) == QMessageBox::Discard;
}

void MainWindow::noteClosed(EditorWidget *ed) {
    // A library tab is where a debug run went, read-only; reopened by hand it
    // would be an ordinary one.
    if (libraryEditors_.contains(ed)) return;
    const QString path = pathOf(ed);
    closedTabs_.removeIf([&](const NavPoint &p) { return p.path == path; });
    closedTabs_.push_back({path, ed->cursor()});
    if (closedTabs_.size() > kClosedTabs) closedTabs_.removeFirst();
}

bool MainWindow::closeTabs(const QList<EditorWidget *> &eds) {
    if (eds.isEmpty()) return true;
    if (!mayDiscard(eds)) return false;
    for (EditorWidget *ed : eds) {
        noteClosed(ed);
        forceCloseEditor(ed);
    }
    updateActions();
    return true;
}

void MainWindow::closeTab(int index) {
    if (QWidget *w = tabs_->widget(index)) closeAnyTabs({w});
}

bool MainWindow::reopenClosedTab() {
    EditorWidget *ed = nullptr;
    while (!ed && !closedTabs_.isEmpty()) {
        const NavPoint p = closedTabs_.takeLast();
        // Gone since, or opened again some other way: the one before it.
        if (!QFileInfo(p.path).isFile() || editorForPath(p.path)) continue;
        ed = openPath(p.path);
        if (ed) showPosition(ed, ed->document()->clamp(p.at));
    }
    updateActions();
    return ed != nullptr;
}

QMenu *MainWindow::buildTabMenu(int index) {
    QWidget *tab = tabs_->widget(index);
    auto *ed = qobject_cast<EditorWidget *>(tab);
    auto *plugin = qobject_cast<PluginTab *>(tab);
    if (!ed && !plugin) return nullptr;
    auto *menu = new QMenu(this);
    menu->setObjectName("tabMenu");
    QList<QWidget *> all, others, right;
    for (int i = 0; i < tabs_->count(); ++i) {
        QWidget *e = tabs_->widget(i);
        all << e;
        if (i != index) others << e;
        if (i > index) right << e;
    }
    const auto add = [&](const QString &text, const char *name, const QList<QWidget *> &eds) {
        QAction *a = menu->addAction(text, this, [this, eds] { closeAnyTabs(eds); });
        a->setObjectName(QString::fromLatin1(name));
        a->setEnabled(!eds.isEmpty());
    };
    add(tr("Close"), "tabClose", {tab});
    add(tr("Close Others"), "tabCloseOthers", others);
    add(tr("Close to the Right"), "tabCloseRight", right);
    add(tr("Close All"), "tabCloseAll", all);
    menu->addAction(reopenTabAct_);
    menu->addSeparator();
    if (plugin) {
        menu->addAction(tr("Restart %1").arg(plugin->plugin().name), plugin, &PluginTab::start)
            ->setObjectName("tabRestartPlugin");
        return menu;
    }
    const QString path = pathOf(ed);
    for (const PluginManifest &m : plugins(path))
        menu->addAction(tr("Open in %1").arg(QString(m.name).replace(QLatin1Char('&'), QLatin1String("&&"))),
                        this, [this, id = m.id, path] { openInPlugin(id, path); })
            ->setObjectName(QStringLiteral("tabOpenIn:") + m.id);
    menu->addAction(tr("Copy Path"), this, [path] {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
    })->setObjectName("tabCopyPath");
    menu->addAction(tr("Reveal in %1").arg(fsutil::fileManagerName()), this, [this, path] {
        if (!fsutil::revealInFileManager(path))
            statusBar()->showMessage(tr("could not open %1").arg(fsutil::fileManagerName()), 5000);
    })->setObjectName("tabReveal");
    return menu;
}

void MainWindow::forceCloseEditor(EditorWidget *ed) {
    const int index = tabs_->indexOf(ed);
    const QString path = pathOf(ed);
    bpDirty_.remove(ed);
    if (findBar_ && findBar_->editor() == ed) findBar_->setEditor(nullptr);
    libraryEditors_.remove(ed);
    handMode_.remove(ed);
    diskConflict_.remove(ed);
    diskDeleted_.remove(ed);
    diskDeletedKept_.remove(ed);
    fileWatch_.unwatch(path);
    editors_.remove(path);
    lang_.removeEditor(ed);
    assist_->detach(ed);
    squiggles_.remove(ed);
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
    QList<EditorWidget *> all;
    for (int i = 0; i < tabs_->count(); ++i)
        if (auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(i))) all << ed;
    if (!mayDiscard(all) || !mayClosePlugins(pluginTabs())) return false;
    while (tabs_->count() > 0)
        if (auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(0)))
            forceCloseEditor(ed);
        else if (auto *plugin = qobject_cast<PluginTab *>(tabs_->widget(0)))
            forceClosePlugin(plugin);
        else
            tabs_->removeTab(0);
    closedTabs_.clear();  // another project's, from here on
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
        QAction *to = menu->addAction(tr("Run to This Line"), this,
                                      [this, ed, laneRow] { runToRow(ed, laneRow); });
        to->setObjectName("menuLaneRunTo");
        to->setEnabled(paused != nullptr);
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
        QAction *ren = menu->addAction(renameAct_->text(), this, [this, ed] {
            renameSymbol(ed, ed->cursor());
        });
        ren->setObjectName("menuRename");
        ren->setShortcut(renameAct_->shortcut());
        ren->setEnabled(ls && !library && !ed->isReadOnly());
        QAction *fmt = menu->addAction(reformatAct_->text(), this, [this, ed] { reformatFile(ed); });
        fmt->setObjectName("menuReformat");
        fmt->setShortcut(reformatAct_->shortcut());
        fmt->setEnabled(!library && !ed->isReadOnly());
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

    QAction *to = menu->addAction(runToAct_->text(), this, [this, ed, row] { runToRow(ed, row); });
    to->setObjectName("menuRunToCursor");
    to->setShortcut(runToAct_->shortcut());
    to->setEnabled(paused != nullptr);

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
    if (PluginTab *t = currentPluginTab()) {
        if (PluginDocument *d = t->document()) d->showFind();
        return;
    }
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
    row = std::min(row, ed->document()->lineCount() - 1);
    // In characters, as the status bar counts them; the editor counts bytes.
    const std::string line = ed->document()->line(row);
    const QList<uint> chars = QString::fromStdString(line).toUcs4();
    if (column < chars.size())
        column = int(QString::fromUcs4(reinterpret_cast<const char32_t *>(chars.constData()), column)
                         .toUtf8().size());
    else
        column = int(line.size());
    showPosition(ed, ed->document()->clamp({row, column}));
    return true;
}

void MainWindow::goToLineDialog() {
    EditorWidget *ed = currentEditor();
    if (!ed) return;
    const aced::Position c = ed->cursor();
    const auto before = QString::fromStdString(ed->document()->line(c.row).substr(0, c.column));
    const QString current =
        QStringLiteral("%1:%2").arg(c.row + 1).arg(before.toUcs4().size() + 1);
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
    const auto folds = editorfolds::headers(ed);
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
    editorfolds::close(ed, folds);
    ed->scrollToRow(std::min(top, rows - 1));
    fileWatch_.accept(path);
    diskConflict_.remove(ed);
    showSquiggles(ed);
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
