// src/mainwindow_actions.cpp
//
// MainWindow: menus, toolbar and action state.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include "packagesview.h"
#include "plugindocument.h"
#include "plugintab.h"

void MainWindow::buildActions() {
    QMenu *file = menuBar()->addMenu(tr("&File"));
    newProjectAct_ = file->addAction(tr("&New Project..."), this, [this] { newProject(); });
    newProjectAct_->setObjectName("newProject");
    QAction *window = file->addAction(tr("New &Window"), this, [this] { newWindow(); });
    window->setObjectName("newWindow");
#ifdef Q_OS_MACOS
    // Elsewhere those keys are Go to File, as in PyCharm.
    window->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
#endif
    file->addSeparator();
    openAct_ = file->addAction(tr("&Open..."), this, &MainWindow::openDialog);
    openAct_->setShortcut(QKeySequence::Open);
    openFolderAct_ = file->addAction(tr("Open &Folder..."), this, &MainWindow::openFolderDialog);
    openFolderAct_->setObjectName("openFolder");
    openFolderAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    QAction *inNew = file->addAction(tr("Open Folder in New Window..."), this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(
            this, tr("Open Folder in New Window"), project_ ? project_->root() : QDir::homePath());
        if (dir.isEmpty()) return;
        const QString root = DebugSession::normalizePath(dir);
        if (instances::isOpen(root)) openProject(root);  // comes forward
        else newWindow(root);
    });
    inNew->setObjectName("openFolderNewWindow");
    reopenTabAct_ = file->addAction(tr("Reopen Closed &Tab"), this, [this] { reopenClosedTab(); });
    reopenTabAct_->setObjectName("reopenClosedTab");
    reopenTabAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
    reopenTabAct_->setEnabled(false);
    recentMenu_ = file->addMenu(tr("Open &Recent"));
    recentMenu_->setObjectName("recentMenu");
    connect(recentMenu_, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentMenu);
    rebuildRecentMenu();  // so the menu is not empty, and disabled, before first use
    closeProjectAct_ = file->addAction(tr("&Close Project"), this, [this] { closeProject(); });
    closeProjectAct_->setObjectName("closeProject");
    createVenvAct_ = file->addAction(tr("Create &Virtual Environment..."), this,
                                     [this] { createVenv(); });
    createVenvAct_->setObjectName("createVenv");
    createVenvAct_->setEnabled(false);
    QAction *reopen = file->addAction(tr("Reopen Last Project at Startup"));
    reopen->setObjectName("reopenLastProject");
    reopen->setCheckable(true);
    reopen->setChecked(recents::reopenLastProject());
    connect(reopen, &QAction::toggled, this, [](bool on) { recents::setReopenLastProject(on); });
    file->addSeparator();
    saveAct_ = file->addAction(tr("&Save"), this, [this] {
        if (EditorWidget *ed = currentEditor()) saveEditor(ed);
    });
    saveAct_->setShortcut(QKeySequence::Save);
    saveAct_->setObjectName("save");
    saveAsAct_ = file->addAction(tr("Save &As..."), this, [this] { saveAsDialog(); });
    saveAsAct_->setObjectName("saveAs");
    saveAsAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    saveAllAct_ = file->addAction(tr("Save A&ll"), this, [this] { saveAll(); });
    saveAllAct_->setObjectName("saveAll");
#ifdef Q_OS_MACOS
    // Off the Mac, Ctrl+Alt+S is Settings, as in PyCharm.
    saveAllAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S));
#endif
    file->addSeparator();
    // PyCharm's keys: Cmd+, on a Mac, where Qt moves it to the application
    // menu as Settings..., and Ctrl+Alt+S elsewhere.
    QAction *settingsAct = file->addAction(tr("Se&ttings..."), this, [this] { openSettingsDialog(); });
    settingsAct->setObjectName("settings");
    settingsAct->setMenuRole(QAction::PreferencesRole);
#ifdef Q_OS_MACOS
    settingsAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
#else
    settingsAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S));
#endif
    file->addSeparator();
    QAction *quit = file->addAction(tr("&Quit"), this, &QWidget::close);
    quit->setShortcut(QKeySequence::Quit);

    buildEditMenu();

    QMenu *debug = menuBar()->addMenu(tr("&Debug"));
    auto add = [&](QAction **slot, const QString &text, const QString &name,
                   const QKeySequence &key, auto fn) {
        *slot = debug->addAction(text, this, fn);
        (*slot)->setObjectName(name);
        (*slot)->setShortcut(key);
        (*slot)->setShortcutContext(Qt::ApplicationShortcut);
    };
    // Run: Ctrl+F5, VS Code's Run Without Debugging. On a Mac Qt::CTRL is
    // Command, and Cmd+F5 is VoiceOver, so there it is PyCharm's Ctrl+R.
#ifdef Q_OS_MACOS
    const QKeySequence runKey(Qt::META | Qt::Key_R);
#else
    const QKeySequence runKey(Qt::CTRL | Qt::Key_F5);
#endif
    // Debug: PyCharm's keys, Shift+F9, or Ctrl+D on a Mac. Run and Debug
    // always start what the toolbar's box shows, paused runs or not; Resume
    // is its own item, as in PyCharm's Run menu.
#ifdef Q_OS_MACOS
    const QKeySequence debugKey(Qt::META | Qt::Key_D);
    const QKeySequence resumeKey(Qt::CTRL | Qt::ALT | Qt::Key_R);  // Cmd+Option+R
#else
    const QKeySequence debugKey(Qt::SHIFT | Qt::Key_F9);
    const QKeySequence resumeKey;  // F9 is Toggle Breakpoint here; F5 resumes
#endif
    add(&runAct_, tr("&Run"), "run", runKey, [this] { launch(RunInstance::Mode::Run); });
    add(&debugAct_, tr("&Debug"), "debug", debugKey, [this] { launch(RunInstance::Mode::Debug); });
    add(&resumeAct_, tr("&Resume"), "resume", resumeKey, [this] {
        if (DebugSession *d = pausedSession()) d->resume();
    });
    // F5 as in VS Code: resume the selected run if it is paused and is what
    // the box shows, otherwise debug what the box shows. A key, not a menu
    // item: the menu has Debug and Resume for the two things it does.
    startAct_ = new QAction(tr("&Debug"), this);
    startAct_->setObjectName("start");
    startAct_->setShortcut(QKeySequence(Qt::Key_F5));
    startAct_->setShortcutContext(Qt::ApplicationShortcut);
    connect(startAct_, &QAction::triggered, this, [this] { startOrContinue(); });
    addAction(startAct_);
    add(&pauseAct_, tr("&Pause"), "pause", QKeySequence(Qt::Key_F6),
        [this] { if (DebugSession *d = current_ ? current_->debugSession() : nullptr) d->pause(); });
    add(&stopAct_, tr("S&top"), "stop", QKeySequence(Qt::SHIFT | Qt::Key_F5),
        [this] { stopDebugging(); });
    // VS Code's Restart: Ctrl+Shift+F5, Cmd+Shift+F5 on a Mac.
    add(&rerunAct_, tr("Reru&n"), "rerun", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F5),
        [this] { rerun(); });
    stopAllAct_ = debug->addAction(tr("Stop &All"), this, [this] { stopAll(); });
    stopAllAct_->setObjectName("stopAll");
    // The toolbar's Stop drops down to the runs that can be stopped.
    stopMenu_ = new QMenu(this);
    stopMenu_->setObjectName("stopMenu");
    connect(stopMenu_, &QMenu::aboutToShow, this, &MainWindow::rebuildStopMenu);
    debug->addSeparator();
    // macOS takes F11 for Show Desktop, so a Mac keyboard never delivers it.
    // There the keys are PyCharm's macOS ones: F8 over, F7 into, Shift+F8 out.
#ifdef Q_OS_MACOS
    const QKeySequence overKey(Qt::Key_F8), intoKey(Qt::Key_F7), outKey(Qt::SHIFT | Qt::Key_F8);
#else
    const QKeySequence overKey(Qt::Key_F10), intoKey(Qt::Key_F11),
        outKey(Qt::SHIFT | Qt::Key_F11);
#endif
    add(&overAct_, tr("Step &Over"), "stepOver", overKey,
        [this] { if (DebugSession *d = session()) d->stepOver(); });
    add(&intoAct_, tr("Step &Into"), "stepInto", intoKey,
        [this] { if (DebugSession *d = session()) d->stepInto(); });
    add(&outAct_, tr("Step O&ut"), "stepOut", outKey,
        [this] { if (DebugSession *d = session()) d->stepOut(); });
    // PyCharm's Alt+F9, Option+F9 on a Mac.
    add(&runToAct_, tr("Run to &Cursor"), "runToCursor", QKeySequence(Qt::ALT | Qt::Key_F9),
        [this] {
            if (EditorWidget *ed = currentEditor()) runToRow(ed, ed->cursor().row);
        });
    debug->addSeparator();
    editRunAct_ = debug->addAction(tr("Edit &Run Configurations..."), this,
                                   [this] { editRunConfigs(); });
    editRunAct_->setObjectName("editRunConfigs");
    debug->addSeparator();
    add(&bpAct_, tr("Toggle &Breakpoint"), "toggleBreakpoint", QKeySequence(Qt::Key_F9),
        [this] {
            if (EditorWidget *ed = currentEditor()) toggleBreakpoint(ed, ed->cursor().row);
        });
    editBpAct_ = debug->addAction(tr("Edit Breakpoint..."), this, [this] {
        if (EditorWidget *ed = currentEditor()) editBreakpoint(ed, ed->cursor().row);
    });
    editBpAct_->setObjectName("editBreakpoint");
    // PyCharm's View Breakpoints: Ctrl+Shift+F8, Cmd+Shift+F8 on a Mac
    // (Qt::CTRL is Command there).
    add(&viewBpAct_, tr("View Breakpoints..."), "viewBreakpoints",
        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F8), [this] { showBreakpointsWindow(); });
    muteAct_ = debug->addAction(tr("&Mute Breakpoints"));
    muteAct_->setObjectName("muteBreakpoints");
    muteAct_->setCheckable(true);
    muteAct_->setToolTip(tr("Keep every breakpoint but stop at none, in every debug run."));
    connect(muteAct_, &QAction::toggled, this, [this](bool on) {
        if (muteLabel_) muteLabel_->setVisible(on);
        // Every open file's set goes again: empty while muted.
        for (EditorWidget *ed : std::as_const(editors_)) bpDirty_.insert(ed);
        flushBreakpoints();
        Q_EMIT breakpointsChanged();
    });
    debug->addSeparator();
    // PyCharm's Evaluate Expression: Option+F8. Qt::ALT is Option on a Mac.
    add(&evalAct_, tr("&Evaluate Expression..."), "evaluate", QKeySequence(Qt::ALT | Qt::Key_F8),
        [this] { openEvaluate(); });
    debug->addSeparator();
    raisedAct_ = debug->addAction(tr("Break on &Raised Exceptions"));
    raisedAct_->setCheckable(true);
    raisedAct_->setObjectName("breakOnRaised");
    // Every debug run at once, as breakpoints are; new runs read it at start.
    // Uncaught and user-uncaught are in the Breakpoints window; uncaught is
    // on by default, as it always was.
    uncaughtAct_ = new QAction(tr("Break on &Uncaught Exceptions"), this);
    uncaughtAct_->setObjectName("breakOnUncaught");
    uncaughtAct_->setCheckable(true);
    uncaughtAct_->setChecked(true);
    userUncaughtAct_ = new QAction(tr("Break on &User-Uncaught Exceptions"), this);
    userUncaughtAct_->setObjectName("breakOnUserUncaught");
    userUncaughtAct_->setCheckable(true);
    for (QAction *a : {raisedAct_, uncaughtAct_, userUncaughtAct_})
        connect(a, &QAction::toggled, this, [this] { applyExceptionFilters(); });

    stepIntoLibAct_ = debug->addAction(tr("Step Into &Library Code"));
    stepIntoLibAct_->setObjectName("stepIntoLibraries");
    stepIntoLibAct_->setCheckable(true);
    stepIntoLibAct_->setToolTip(tr("Step Into goes into installed packages and the standard "
                                   "library, opened read-only. Break on Raised Exceptions then "
                                   "also stops inside them. Takes effect on the next run."));
    connect(stepIntoLibAct_, &QAction::toggled, this, [this] { saveSettings(); });

    // PyCharm's "Attach to subprocess automatically while debugging".
    subProcAct_ = debug->addAction(tr("Attach to &Subprocesses"));
    subProcAct_->setObjectName("attachSubprocesses");
    subProcAct_->setCheckable(true);
    subProcAct_->setChecked(true);
    subProcAct_->setToolTip(tr("Debug the Python processes the script starts (subprocess, "
                               "multiprocessing), so breakpoints in them stop. Off, children "
                               "run without the debugger. Takes effect on the next run."));
    connect(subProcAct_, &QAction::toggled, this, [this] { saveSettings(); });

    runInTermAct_ = debug->addAction(tr("Run in &Terminal"));
    runInTermAct_->setObjectName("runInTerminal");
    runInTermAct_->setCheckable(true);
    runInTermAct_->setToolTip(tr("Run or debug the script in a terminal tab, so input(), "
                                 "getpass and curses work. Takes effect on the next start."));
    connect(runInTermAct_, &QAction::toggled, this, [this] { saveSettings(); });

    debug->addSeparator();
    trafficAct_ = debug->addAction(tr("&Log Debugger Traffic"));
    trafficAct_->setCheckable(true);
    trafficAct_->setObjectName("logTraffic");
    trafficAct_->setToolTip(tr("Show every DAP message in the Debugger log tab"));
    connect(trafficAct_, &QAction::toggled, this, &MainWindow::setTrafficLogging);
    // Its own switch, off by default and not remembered: debugpy's launcher
    // writes the script's ENTIRE environment into its log (every variable
    // inherited from the shell pybenchide started from, and the run
    // configuration's), so these files can hold secrets. Only for when the
    // Debugger tab is not enough.
    debugpyLogAct_ = debug->addAction(tr("Write debugpy Log &Files"));
    debugpyLogAct_->setCheckable(true);
    debugpyLogAct_->setObjectName("debugpyLogs");
    debugpyLogAct_->setToolTip(
        tr("Have debugpy write its own logs, from the next debug start, to %1. "
           "They include the program's whole environment, so any secret in it.")
            .arg(QDir::toNativeSeparators(
                QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
                "/debugpy-logs")));

    QMenu *nav = menuBar()->addMenu(tr("&Navigate"));
    nav->setObjectName("navigateMenu");
    QAction *goFile = nav->addAction(tr("Go to &File..."), this, [this] { showGoToFile(); });
    goFile->setObjectName("goToFileAction");
#ifdef Q_OS_MACOS
    goFile->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));  // Cmd+P, VS Code's
#else
    // PyCharm's key works everywhere; VS Code's Ctrl+P only from the editor
    // and the tree, because in a terminal it is the shell's previous command.
    // Bound in the constructor, once the tree exists.
    goFile->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
#endif
    gotoDefAct_ = nav->addAction(tr("Go to &Definition"), this, [this] {
        if (EditorWidget *ed = currentEditor()) goToDefinition(ed, ed->cursor());
    });
    gotoDefAct_->setObjectName("gotoDefinition");
    // F12 as VS Code, Cmd+B as PyCharm (Qt::CTRL is Cmd on a Mac).
    gotoDefAct_->setShortcuts({QKeySequence(Qt::Key_F12), QKeySequence(Qt::CTRL | Qt::Key_B)});
    refsAct_ = nav->addAction(tr("Find &References"), this, [this] {
        if (EditorWidget *ed = currentEditor()) findReferences(ed, ed->cursor());
    });
    refsAct_->setObjectName("findReferences");
    // Shift+F12 as VS Code, Option+F7 as PyCharm's Find Usages.
    refsAct_->setShortcuts({QKeySequence(Qt::SHIFT | Qt::Key_F12), QKeySequence(Qt::ALT | Qt::Key_F7)});
    QAction *docAct = nav->addAction(tr("Quick &Documentation"), this, [this] {
        if (EditorWidget *ed = currentEditor()) assist_->showDocumentation(ed, ed->cursor());
    });
    docAct->setObjectName("quickDocumentation");
    docAct->setShortcut(QKeySequence(Qt::Key_F1));  // PyCharm's, on a Mac
    backAct_ = nav->addAction(tr("&Back"), this, [this] { navigateBack(); });
    backAct_->setObjectName("navigateBack");
    // Cmd+[ on a Mac, Alt+Left elsewhere. NOT bare Backspace: Qt's Back on
    // Windows includes it (Explorer's binding), and as a window shortcut it
    // took every Backspace from the editor -- "Nowhere to go back to" instead
    // of deleting a character.
    QList<QKeySequence> backKeys = QKeySequence::keyBindings(QKeySequence::Back);
    backKeys.removeAll(QKeySequence(Qt::Key_Backspace));
    backAct_->setShortcuts(backKeys);
    nav->addSeparator();
    QAction *restartLs = nav->addAction(tr("Restart &Language Server"), this, [this] {
        lang_.client()->stop();
        restartLanguageServer();
    });
    restartLs->setObjectName("restartLanguageServer");

    QMenu *view = menuBar()->addMenu(tr("&View"));
    view->setObjectName("viewMenu");
    QMenu *look = view->addMenu(tr("&Appearance"));
    appearanceGroup_ = new QActionGroup(this);
    appearanceGroup_->setExclusive(true);
    const struct {
        const char *label;
        appearance::Mode mode;
        const char *name;
    } modes[] = {{"&System", appearance::Mode::System, "appearanceSystem"},
                 {"&Light", appearance::Mode::Light, "appearanceLight"},
                 {"&Dark", appearance::Mode::Dark, "appearanceDark"}};
    for (const auto &m : modes) {
        QAction *a = look->addAction(tr(m.label));
        a->setObjectName(m.name);
        a->setCheckable(true);
        a->setData(static_cast<int>(m.mode));
        a->setChecked(m.mode == appearance_);
        appearanceGroup_->addAction(a);
        const appearance::Mode mode = m.mode;
        connect(a, &QAction::triggered, this, [this, mode] { setAppearance(mode); });
    }
    // Bound to the editor tabs only: Ctrl+- in a terminal is the shell's undo.
    QMenu *zoom = view->addMenu(tr("&Zoom"));
    const auto zoomAction = [&](const QString &text, const char *name,
                                const QList<QKeySequence> &keys, auto fn) {
        QAction *a = zoom->addAction(text, this, fn);
        a->setObjectName(QString::fromLatin1(name));
        a->setShortcuts(keys);
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        tabs_->addAction(a);
    };
    // + is Shift+= on a US keyboard, so both.
    zoomAction(tr("Zoom &In"), "zoomIn",
               {QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus)},
               [this] { zoomCurrent(1); });
    zoomAction(tr("Zoom &Out"), "zoomOut", {QKeySequence(Qt::CTRL | Qt::Key_Minus)},
               [this] { zoomCurrent(-1); });
    zoomAction(tr("&Actual Size"), "zoomReset", {QKeySequence(Qt::CTRL | Qt::Key_0)},
               [this] { zoomCurrent(0); });
    // The editor answers to Fold's and Unfold's keys by itself. They are here to
    // be seen, and bound like Zoom's so that a terminal keeps them.
    QMenu *folding = view->addMenu(tr("&Folding"));
    folding->setObjectName("foldingMenu");
    const auto foldAction = [&](const QString &text, const char *name,
                                const QList<QKeySequence> &keys, void (*fn)(EditorWidget *)) {
        QAction *a = folding->addAction(text, this, [this, fn] {
            // An editor in a plugin's tab is not currentEditor().
            auto *ed = qobject_cast<EditorWidget *>(QApplication::focusWidget());
            if (!ed) ed = currentEditor();
            if (ed) fn(ed);
        });
        a->setObjectName(QString::fromLatin1(name));
        if (keys.isEmpty()) return;
        a->setShortcuts(keys);
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        tabs_->addAction(a);
    };
    // Shift+[ is { on a US keyboard, so both.
    foldAction(tr("&Fold"), "fold",
               {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketLeft),
                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BraceLeft)},
               [](EditorWidget *ed) {
                   if (!ed->foldRow(ed->cursor().row)) ed->foldEnclosing();
               });
    foldAction(tr("&Unfold"), "unfold",
               {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketRight),
                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BraceRight)},
               [](EditorWidget *ed) { ed->unfoldRow(ed->cursor().row); });
    folding->addSeparator();
    foldAction(tr("Fold &All"), "foldAll", {}, [](EditorWidget *ed) { ed->foldAll(); });
    foldAction(tr("U&nfold All"), "unfoldAll", {}, [](EditorWidget *ed) { ed->unfoldAll(); });
    view->addAction(tr("Pac&kages"), this, [this] { showPackages(); })->setObjectName("viewPackages");
    wrapAct_ = view->addAction(tr("&Word Wrap"));
    wrapAct_->setObjectName("wordWrap");
    wrapAct_->setCheckable(true);
    connect(wrapAct_, &QAction::toggled, this, [this](bool on) {
        for (EditorWidget *ed : std::as_const(editors_)) ed->setSoftWrap(on);
        appState().setValue("wordWrap", on);
    });
    languageAct_ = view->addAction(tr("&Language..."), this, [this] { languageDialog(); });
    languageAct_->setObjectName("language");
    QAction *openSettings = view->addAction(tr("Open &Settings File"), this,
                                            [this] { openPath(settings_.path()); });
    openSettings->setObjectName("openSettings");
    openSettings->setToolTip(tr("~/.pybenchide/settings.json, as text: everything File > "
                                "Settings edits, and anything it does not. Applied when saved."));
    newTermAct_ = view->addAction(tr("New &Terminal"), this, [this] { newTerminal(); });
    newTermAct_->setObjectName("newTerminal");
    // Control on every platform, as VS Code's: on a Mac Qt::CTRL would be
    // Command. Shift+` is ~ on a US keyboard, so both spellings are bound.
#ifdef Q_OS_MACOS
    const auto ctl = Qt::META;
#else
    const auto ctl = Qt::CTRL;
#endif
    newTermAct_->setShortcuts({QKeySequence(ctl | Qt::SHIFT | Qt::Key_QuoteLeft),
                               QKeySequence(ctl | Qt::SHIFT | Qt::Key_AsciiTilde)});
    newTermAct_->setShortcutContext(Qt::ApplicationShortcut);
    buildPluginMenu(view);
    view->addSeparator();

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    QAction *toolsSetup =
        help->addAction(tr("&Set Up Python Tools..."), this, [this] { openToolsSetup(); });
    toolsSetup->setObjectName("setUpTools");
    // "Set Up" reads as a settings item to macOS, which would move it to the
    // application menu.
    toolsSetup->setMenuRole(QAction::NoRole);
    help->addSeparator();
    help->addAction(tr("&About pybenchide"), this, [this] {
        QMessageBox::about(
            this, tr("About pybenchide"),
            tr("<h3>PyBenchIDE %1</h3>"
               "<p>Python Development Workbench</p>"
               "<p>A small Python IDE: an editor, run configurations, a debugger, "
               "code intelligence, terminals and plugins. Built with Qt on "
               "anyeditqt and anytermqt, with debugpy, jedi and ruff.</p>"
               "<p>Copyright (C) 2026 Scott Peterman. GPLv3.</p>")
                .arg(QStringLiteral(PYBENCHIDE_VERSION)));
    });
    help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);

    QToolBar *tb = addToolBar(tr("Debug"));
    tb->setObjectName("debugToolbar");
    tb->setMovable(false);
    // Icons, as in every IDE; the names are in the tooltips and the menus.
    tb->setToolButtonStyle(Qt::ToolButtonIconOnly);
    tb->setIconSize(QSize(18, 18));
    tb->addWidget(new QLabel(tr(" Python: "), tb));
    pythonEdit_ = new QLineEdit(tb);
    pythonEdit_->setObjectName("python");
    pythonEdit_->setPlaceholderText(defaultPython_);
    pythonEdit_->setToolTip(tr("Interpreter to run the script with. debugpy and "
                               "jedi-language-server come from tools.python in "
                               "settings.json when it is set, otherwise from this one."));
    pythonEdit_->setMaximumWidth(220);
    tb->addWidget(pythonEdit_);
    // Picking one is an edit finished: saved, and a new language server.
    InterpreterPicker *pyPick = addInterpreterPicker(pythonEdit_, tb);
    pyPick->setObjectName("pythonPicker");
    tb->addWidget(pyPick);
    connect(pyPick, &InterpreterPicker::picked, pythonEdit_, &QLineEdit::editingFinished);
    tb->addWidget(new QLabel(tr("  Args: "), tb));
    argsEdit_ = new QLineEdit(tb);
    argsEdit_->setObjectName("args");
    argsEdit_->setPlaceholderText(tr("script arguments"));
    argsEdit_->setMaximumWidth(260);
    tb->addWidget(argsEdit_);
    // With a project these are its settings, written to project.json as soon
    // as an edit is finished rather than only at exit.
    connect(pythonEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSettings);
    connect(argsEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSettings);
    // A new interpreter is a new language server: Jedi has to see its packages.
    connect(pythonEdit_, &QLineEdit::editingFinished, this, [this] {
        if (!restoring_ && lang_.state() != LspClient::State::Stopped) restartLanguageServer();
        if (packages_) packages_->setInterpreter(projectPython());
    });
    tb->addSeparator();
    runCombo_ = new QComboBox(tb);
    runCombo_->setObjectName("runConfig");
    runCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    runCombo_->setMinimumContentsLength(12);
    runCombo_->setToolTip(tr("What Run and Debug start"));
    tb->addWidget(runCombo_);
    connect(runCombo_, &QComboBox::activated, this, [this](int i) {
        const QString d = runCombo_->itemData(i).toString();
        if (d == kEditConfigsItem) {
            // Not a selection: put the box back, then open the editor.
            rebuildRunCombo();
            editRunConfigs();
            return;
        }
        selectRunConfig(d == kCurrentFileItem ? QString() : d);
    });
    for (QAction *a : {runAct_, debugAct_, rerunAct_, resumeAct_, pauseAct_, stopAct_}) tb->addAction(a);
    if (auto *b = qobject_cast<QToolButton *>(tb->widgetForAction(stopAct_))) {
        b->setMenu(stopMenu_);
        b->setPopupMode(QToolButton::MenuButtonPopup);
    }
    tb->addSeparator();
    for (QAction *a : {overAct_, intoAct_, outAct_}) tb->addAction(a);
    tb->addSeparator();
    tb->addAction(bpAct_);
    tb->addSeparator();
    tb->addAction(runInTermAct_);
    applyToolIcons();
}

void MainWindow::applyToolIcons() {
    using toolicons::Kind;
    const bool continues = startContinues();
    const struct {
        QAction *a;
        Kind k;
    } icons[] = {{runAct_, Kind::Start},
                 {debugAct_, Kind::Debug},
                 {resumeAct_, Kind::Continue},
                 {startAct_, continues ? Kind::Continue : Kind::Debug},
                 {pauseAct_, Kind::Pause},
                 {stopAct_, Kind::Stop},
                 {rerunAct_, Kind::Rerun},
                 {overAct_, Kind::StepOver},
                 {intoAct_, Kind::StepInto},
                 {outAct_, Kind::StepOut},
                 {bpAct_, Kind::Breakpoint},
                 {runInTermAct_, Kind::Terminal},
                 {editRunAct_, Kind::RunConfigs}};
    for (const auto &i : icons) {
        if (!i.a) continue;
        i.a->setIcon(toolicons::icon(i.k, dark_));
        // "Step Into (F11)": the name the button no longer shows, and its key.
        QString t = i.a->text();
        t.remove(QLatin1Char('&'));
        if (t.endsWith(QLatin1String("..."))) t.chop(3);
        const QString key = i.a->shortcut().toString(QKeySequence::NativeText);
        if (i.a == runInTermAct_) continue;  // keeps its own, longer tooltip
        // Resume has no key of its own off the Mac; F5 does it there.
        const QString shown = key.isEmpty() && i.a == resumeAct_
                                  ? startAct_->shortcut().toString(QKeySequence::NativeText)
                                  : key;
        i.a->setToolTip(shown.isEmpty() ? t : QStringLiteral("%1 (%2)").arg(t, shown));
    }
}

void MainWindow::updateActions() {
    const RunInstance *cur = current_;
    const DebugSession *d = session();
    const auto s = d ? d->state() : DebugSession::State::Idle;
    const bool paused = s == DebugSession::State::Stopped;
    const bool continues = startContinues();
    const bool any = isRunning();
    const bool haveTarget =
        currentEditor() || (project_ && project_->runIndex(project_->currentRun) >= 0);
    startAct_->setEnabled(haveTarget || continues);
    const int chosen = project_ ? project_->runIndex(project_->currentRun) : -1;
    // An attach configuration starts nothing, so there is nothing to Run.
    const bool attaches = chosen >= 0 && !project_->runConfigs[chosen].attach.isEmpty();
    runAct_->setEnabled(haveTarget && !attaches);
    debugAct_->setEnabled(haveTarget);
    resumeAct_->setEnabled(paused);
    // Run 'name' and Debug 'name', as PyCharm's menu says what they start.
    const QString title = targetTitle();
    const QString runText = title.isEmpty() ? tr("&Run") : tr("&Run '%1'").arg(title);
    const QString debugText = title.isEmpty() ? tr("&Debug") : tr("&Debug '%1'").arg(title);
    const QString startText = continues ? tr("&Continue") : tr("&Debug");
    if (startAct_->text() != startText || runAct_->text() != runText ||
        debugAct_->text() != debugText) {
        startAct_->setText(startText);
        runAct_->setText(runText);
        debugAct_->setText(debugText);
        applyToolIcons();  // F5's icon and every tooltip follow
    }
    stopAct_->setEnabled((cur && cur->isActive()) || activeRunCount() == 1);
    stopAllAct_->setEnabled(any);
    {
        // Pause pauses the run's main process (see its action).
        const DebugSession *root = cur ? cur->debugSession() : nullptr;
        pauseAct_->setEnabled(root && root->state() == DebugSession::State::Running);
    }
    for (QAction *a : {overAct_, intoAct_, outAct_, evalAct_}) a->setEnabled(paused);
    runToAct_->setEnabled(paused && currentEditor());
    rerunAct_->setEnabled(cur && !cur->closing);
    bpAct_->setEnabled(currentEditor() != nullptr);
    editBpAct_->setEnabled(currentEditor() != nullptr);
    // Read-only rather than disabled while their configuration runs.
    // Disabling a field that has the cursor makes Qt move focus and, on
    // macOS, reset the input method, and a field that is merely read-only
    // keeps its text out of all that. Another configuration's run leaves
    // them editable: they are not its settings.
    const RunInstance *target = runFor(selectedKey());
    const bool targetRunning = target && target->isActive();
    pythonEdit_->setReadOnly(targetRunning || (!project_ && any));
    argsEdit_->setReadOnly(targetRunning || attaches);
    if (runCombo_) runCombo_->setEnabled(project_ != nullptr);
    if (editRunAct_) editRunAct_->setEnabled(project_ != nullptr);
    // Switching projects mid-run would take the runs' files away from them.
    // Open Folder and Open Recent offer a new window then.
    closeProjectAct_->setEnabled(!any && project_);
    reopenTabAct_->setEnabled(!closedTabs_.isEmpty());
    EditorWidget *ed = currentEditor();
    saveAct_->setEnabled(ed != nullptr);
    saveAsAct_->setEnabled(ed && !libraryEditors_.contains(ed));
    languageAct_->setEnabled(ed != nullptr);
    saveAllAct_->setEnabled(std::any_of(editors_.cbegin(), editors_.cend(),
                                        [](EditorWidget *e) { return e->isModified(); }));
}

void MainWindow::updateTitle() {
    QString t = QStringLiteral("pybenchide");
    if (project_) t = project_->name() + " - " + t;
    if (EditorWidget *ed = currentEditor())
        t = QFileInfo(pathOf(ed)).fileName() + (ed->isModified() ? " *" : "") + " - " + t;
    const auto s = current_ ? current_->state() : DebugSession::State::Idle;
    if (s == DebugSession::State::Stopped) t += tr(" [paused]");
    else if (s != DebugSession::State::Idle) t += tr(" [running]");
    setWindowTitle(t);
}

void MainWindow::buildEditMenu() {
    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    edit->setObjectName("editMenu");
    connect(edit, &QMenu::aboutToShow, this, &MainWindow::syncEditActions);

    // The line edit with the focus, if the focus is in one: the menu then
    // edits what the person is typing in, not the editor behind it.
    auto focusedLine = []() -> QLineEdit * {
        return qobject_cast<QLineEdit *>(QApplication::focusWidget());
    };
    auto label = [&](QAction **slot, const QString &text, const char *name,
                     const QList<QKeySequence> &keys, auto onLine, auto onEditor) {
        auto *a = edit->addAction(text);
        a->setObjectName(QString::fromLatin1(name));
        a->setShortcuts(keys);
        a->setShortcutContext(Qt::WidgetShortcut);
        const QString id = QString::fromLatin1(name);
        connect(a, &QAction::triggered, this, [this, id, focusedLine, onLine, onEditor] {
            // With the focus in the project tree, Cut, Copy and Paste are
            // file operations, as in PyCharm.
            if (QApplication::focusWidget() == tree_) {
                if (id == QLatin1String("cut")) tree_->copySelection(true);
                else if (id == QLatin1String("copy")) tree_->copySelection(false);
                else if (id == QLatin1String("paste")) tree_->paste();
                return;
            }
            if (QLineEdit *le = focusedLine()) {
                onLine(le);
                return;
            }
            if (EditorWidget *ed = currentEditor()) {
                onEditor(ed);
                ed->setFocus(Qt::OtherFocusReason);
            }
        });
        *slot = a;
    };
    label(&undoAct_, tr("&Undo"), "undo", QKeySequence::keyBindings(QKeySequence::Undo),
          [](QLineEdit *le) { le->undo(); }, [](EditorWidget *ed) { ed->undoEdit(); });
    label(&redoAct_, tr("&Redo"), "redo", QKeySequence::keyBindings(QKeySequence::Redo),
          [](QLineEdit *le) { le->redo(); }, [](EditorWidget *ed) { ed->redoEdit(); });
    edit->addSeparator();
    label(&cutAct_, tr("Cu&t"), "cut", QKeySequence::keyBindings(QKeySequence::Cut),
          [](QLineEdit *le) { le->cut(); }, [](EditorWidget *ed) { ed->cut(); });
    label(&copyAct_, tr("&Copy"), "copy", QKeySequence::keyBindings(QKeySequence::Copy),
          [](QLineEdit *le) { le->copy(); }, [](EditorWidget *ed) { ed->copy(); });
    label(&pasteAct_, tr("&Paste"), "paste", QKeySequence::keyBindings(QKeySequence::Paste),
          [](QLineEdit *le) { le->paste(); }, [](EditorWidget *ed) { ed->paste(); });
    label(&selectAllAct_, tr("Select &All"), "selectAll",
          QKeySequence::keyBindings(QKeySequence::SelectAll),
          [](QLineEdit *le) { le->selectAll(); }, [](EditorWidget *ed) { ed->selectAll(); });
    edit->addSeparator();
    // Tab and Shift+Tab, as PyCharm's menu shows them. Not Cmd+] / Cmd+[ as
    // in anyeditqt: here Cmd+[ is Navigate → Back.
    label(&indentAct_, tr("&Indent"), "indent", {QKeySequence(Qt::Key_Tab)},
          [](QLineEdit *) {}, [](EditorWidget *ed) {
              if (!ed->isReadOnly()) ed->indentSelection();
          });
    label(&unindentAct_, tr("U&nindent"), "unindent", {QKeySequence(Qt::SHIFT | Qt::Key_Tab)},
          [](QLineEdit *) {}, [](EditorWidget *ed) {
              if (!ed->isReadOnly()) ed->unindentSelection();
          });

    auto bound = [&](QAction **slot, const QString &text, const char *name,
                     const QKeySequence &key, auto fn) {
        auto *a = edit->addAction(text, this, fn);
        a->setObjectName(QString::fromLatin1(name));
        a->setShortcut(key);
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        tabs_->addAction(a);
        *slot = a;
    };
    // Cmd+/ and Cmd+D are PyCharm's and VS Code's (Qt::CTRL is Cmd on a Mac).
    bound(&commentAct_, tr("Toggle &Comment"), "toggleComment",
          QKeySequence(Qt::CTRL | Qt::Key_Slash), [this] {
              EditorWidget *ed = currentEditor();
              if (!ed) return;
              const QString marker = editcmd::lineCommentFor(ed->mode());
              if (marker.isEmpty()) {
                  statusBar()->showMessage(
                      tr("No line comment for %1").arg(ed->mode().isEmpty() ? tr("plain text")
                                                                            : ed->mode()),
                      3000);
                  return;
              }
              editcmd::toggleComment(ed, marker);
          });
    bound(&duplicateAct_, tr("&Duplicate Line or Selection"), "duplicate",
          QKeySequence(Qt::CTRL | Qt::Key_D), [this] {
              if (EditorWidget *ed = currentEditor()) editcmd::duplicate(ed);
          });
    // PyCharm's: Shift+F6, and Cmd+Option+L on a Mac, Ctrl+Alt+L elsewhere.
    // Some Linux desktops lock the screen on that, so VS Code's as well. Not F2
    // for Rename: it would take it from the tables in plugin tabs.
    bound(&renameAct_, tr("Rena&me..."), "renameSymbol", QKeySequence(Qt::SHIFT | Qt::Key_F6),
          [this] {
              if (EditorWidget *ed = currentEditor()) renameSymbol(ed, ed->cursor());
          });
    bound(&reformatAct_, tr("Reformat Fi&le"), "reformatFile",
          QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_L), [this] { reformatFile(currentEditor()); });
    reformatAct_->setShortcuts({QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_L),
                                QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_F)});
    edit->addSeparator();
    // Find keys work with the focus in the editor tabs or in the bar itself,
    // so F3 steps from the search field too; nowhere else (Ctrl+F in a
    // terminal is the shell's forward-char).
    auto findAction = [&](QAction **slot, const QString &text, const char *name,
                          const QList<QKeySequence> &keys, auto fn) {
        auto *a = edit->addAction(text, this, fn);
        a->setObjectName(QString::fromLatin1(name));
        a->setShortcuts(keys);
        a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        tabs_->addAction(a);
        findBar_->addAction(a);
        *slot = a;
    };
    findAction(&findAct_, tr("&Find..."), "find", {QKeySequence(Qt::CTRL | Qt::Key_F)},
               [this] { showFind(false); });
    // PyCharm's Replace: Cmd+R on a Mac, Ctrl+R elsewhere.
    findAction(&replaceAct_, tr("R&eplace..."), "replace", {QKeySequence(Qt::CTRL | Qt::Key_R)},
               [this] { showFind(true); });
    // F3 / Shift+F3 everywhere, and the Mac's own Cmd+G / Cmd+Shift+G. Not
    // Qt's FindNext, which is Ctrl+G on Linux: that is Go to Line here.
    QList<QKeySequence> nextKeys{QKeySequence(Qt::Key_F3)};
    QList<QKeySequence> prevKeys{QKeySequence(Qt::SHIFT | Qt::Key_F3)};
#ifdef Q_OS_MACOS
    nextKeys << QKeySequence(Qt::CTRL | Qt::Key_G);
    prevKeys << QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G);
#endif
    findAction(&findNextAct_, tr("Find &Next"), "findNext", nextKeys, [this] {
        if (PluginTab *t = currentPluginTab()) {
            if (PluginDocument *d = t->document()) d->findNext(false);
            return;
        }
        if (findBar_->searchText().isEmpty()) {
            showFind(false);
            return;
        }
        findBar_->setEditor(currentEditor());
        findBar_->show();
        findBar_->findNext();
    });
    findAction(&findPrevAct_, tr("Find Pre&vious"), "findPrevious", prevKeys, [this] {
        if (PluginTab *t = currentPluginTab()) {
            if (PluginDocument *d = t->document()) d->findNext(true);
            return;
        }
        if (findBar_->searchText().isEmpty()) {
            showFind(false);
            return;
        }
        findBar_->setEditor(currentEditor());
        findBar_->show();
        findBar_->findPrevious();
    });
    // Cmd+Shift+F on a Mac, Ctrl+Shift+F elsewhere, as both IDEs. Window-wide:
    // it searches the project, not the tab in front.
    findInFilesAct_ = edit->addAction(tr("Find in Fi&les..."), this, [this] { showFindInFiles(); });
    findInFilesAct_->setObjectName("findInFiles");
    findInFilesAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    replaceInFilesAct_ = edit->addAction(tr("Replace in F&iles..."), this,
                                         [this] { showFindInFiles(true); });
    replaceInFilesAct_->setObjectName("replaceInFiles");
    replaceInFilesAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    edit->addSeparator();
    // PyCharm's: Cmd+L on a Mac, Ctrl+G elsewhere (also VS Code's).
#ifdef Q_OS_MACOS
    const QKeySequence lineKey(Qt::CTRL | Qt::Key_L);
#else
    const QKeySequence lineKey(Qt::CTRL | Qt::Key_G);
#endif
    bound(&goToLineAct_, tr("&Go to Line..."), "goToLine", lineKey,
          [this] { goToLineDialog(); });
}

// Greyed out says something: Cut with nothing selected would do nothing.
void MainWindow::syncEditActions() {
    // Find is for a plugin's document too.
    const bool document = currentPluginTab() && currentPluginTab()->document();
    if (QLineEdit *le = qobject_cast<QLineEdit *>(QApplication::focusWidget())) {
        const bool rw = !le->isReadOnly();
        undoAct_->setEnabled(rw && le->isUndoAvailable());
        redoAct_->setEnabled(rw && le->isRedoAvailable());
        cutAct_->setEnabled(rw && le->hasSelectedText());
        copyAct_->setEnabled(le->hasSelectedText());
        pasteAct_->setEnabled(rw && !QApplication::clipboard()->text().isEmpty());
        selectAllAct_->setEnabled(!le->text().isEmpty());
        for (QAction *a : {indentAct_, unindentAct_, commentAct_, duplicateAct_, renameAct_,
                           reformatAct_, goToLineAct_})
            a->setEnabled(false);
        // The search field is a line edit too: F3 from it still steps.
        const bool have = currentEditor() != nullptr;
        for (QAction *a : {findAct_, findNextAct_, findPrevAct_}) a->setEnabled(have || document);
        replaceAct_->setEnabled(have);
        return;
    }
    if (QApplication::focusWidget() == tree_) {
        const QStringList sel = tree_->selectedPaths();
        const bool cuttable = !sel.isEmpty() && !(sel.size() == 1 && sel.first() == tree_->root());
        for (QAction *a : {undoAct_, redoAct_, selectAllAct_, indentAct_, unindentAct_, commentAct_,
                           duplicateAct_, renameAct_, reformatAct_, goToLineAct_, findAct_,
                           replaceAct_, findNextAct_,
                           findPrevAct_})
            a->setEnabled(false);
        cutAct_->setEnabled(cuttable);
        copyAct_->setEnabled(!sel.isEmpty());
        pasteAct_->setEnabled(tree_->canPaste());
        return;
    }
    EditorWidget *ed = currentEditor();
    const bool have = ed != nullptr;
    const bool rw = have && !ed->isReadOnly();
    const bool sel = have && ed->hasSelection();
    undoAct_->setEnabled(rw && ed->canUndo());
    redoAct_->setEnabled(rw && ed->canRedo());
    cutAct_->setEnabled(rw && sel);
    copyAct_->setEnabled(sel);
    pasteAct_->setEnabled(rw && !QApplication::clipboard()->text().isEmpty());
    selectAllAct_->setEnabled(have);
    indentAct_->setEnabled(rw);
    unindentAct_->setEnabled(rw);
    commentAct_->setEnabled(rw && !editcmd::lineCommentFor(ed->mode()).isEmpty());
    duplicateAct_->setEnabled(rw);
    const bool python = rw && LanguageService::isPythonPath(pathOf(ed));
    renameAct_->setEnabled(python);
    reformatAct_->setEnabled(python);
    goToLineAct_->setEnabled(have);
    findAct_->setEnabled(have || document);
    replaceAct_->setEnabled(rw);
    findNextAct_->setEnabled(have || document);
    findPrevAct_->setEnabled(have || document);
}
