// src/mainwindow.cpp
//
// MainWindow: construction, docks, settings, fonts, appearance, close.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include "packagesview.h"
#include "filetypes.h"

#include "messagecolors.h"
#include "pluginimage.h"
#include "plugintab.h"
#include "structureview.h"

#include <QFontInfo>
#include <QTabBar>

#include "findinfiles.h"

namespace {
constexpr double kMinEditorPoints = 6;
constexpr double kMaxEditorPoints = 72;
}  // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setObjectName("pybenchide");
    resize(1280, 820);

    grammar_ = std::make_unique<aced::Grammar>();
    const QString corpus = findGrammarCorpus();
    if (corpus.isEmpty() || !grammar_->loadFile(corpus.toStdString())) grammar_.reset();

    auto *central = new QWidget(this);
    auto *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    // PyCharm's banner over a library file: where the debugger has taken you,
    // that it is not yours to edit, and the way to edit it anyway.
    libraryBar_ = new QFrame(central);
    libraryBar_->setObjectName("libraryBar");
    auto *barLayout = new QHBoxLayout(libraryBar_);
    barLayout->setContentsMargins(8, 4, 8, 4);
    libraryBarText_ = new QLabel(libraryBar_);
    libraryBarText_->setObjectName("libraryBarText");
    libraryBarText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    barLayout->addWidget(libraryBarText_, 1);
    auto *editAnyway = new QPushButton(tr("Edit Anyway"), libraryBar_);
    editAnyway->setObjectName("editAnyway");
    connect(editAnyway, &QPushButton::clicked, this,
            [this] { unlockLibraryEditor(currentEditor()); });
    barLayout->addWidget(editAnyway);
    libraryBar_->hide();
    centralLayout->addWidget(libraryBar_);
    // The file under the tab changed or went on disk. Same place and look as
    // the library bar; the two never apply to one tab at once in practice,
    // and if they do both show.
    diskBar_ = new QFrame(central);
    diskBar_->setObjectName("diskBar");
    auto *diskLayout = new QHBoxLayout(diskBar_);
    diskLayout->setContentsMargins(8, 4, 8, 4);
    diskBarText_ = new QLabel(diskBar_);
    diskBarText_->setObjectName("diskBarText");
    diskBarText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    diskLayout->addWidget(diskBarText_, 1);
    diskTake_ = new QPushButton(diskBar_);
    diskTake_->setObjectName("diskTake");
    diskKeep_ = new QPushButton(diskBar_);
    diskKeep_->setObjectName("diskKeep");
    connect(diskTake_, &QPushButton::clicked, this,
            [this] { resolveDiskBar(currentEditor(), true); });
    connect(diskKeep_, &QPushButton::clicked, this,
            [this] { resolveDiskBar(currentEditor(), false); });
    diskLayout->addWidget(diskTake_);
    diskLayout->addWidget(diskKeep_);
    diskBar_->hide();
    centralLayout->addWidget(diskBar_);
    // A project with requirements.txt or pyproject.toml and no venv.
    buildVenvBar(central, centralLayout);
    connect(&fileWatch_, &FileWatch::changed, this, &MainWindow::onDiskChanged);
    connect(&fileWatch_, &FileWatch::removed, this, &MainWindow::onDiskRemoved);
    // Back at the front: check everything, as PyCharm syncs on activation.
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState st) {
                if (st == Qt::ApplicationActive) fileWatch_.recheckAll();
            });
    tabs_ = new QTabWidget(central);
    tabs_->setDocumentMode(true);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    centralLayout->addWidget(tabs_, 1);
    // Under the text, as in anyeditqt (and Sublime, Qt Creator): one bar for
    // every tab, following whichever is in front. A sibling of the tabs, not
    // a toolbar, so it cannot be dragged off somewhere it makes no sense.
    findBar_ = new FindBar(central);
    findBar_->setObjectName("findBar");
    findBar_->hide();
    centralLayout->addWidget(findBar_);
    connect(findBar_, &FindBar::statusChanged, this, [this](const QString &t) {
        statusBar()->showMessage(t, t.isEmpty() ? 1 : 4000);
    });
    setCentralWidget(central);
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    tabs_->tabBar()->setObjectName("editorTabBar");
    tabs_->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tabs_->tabBar(), &QWidget::customContextMenuRequested, this, [this](const QPoint &p) {
        // On the tab clicked, which need not be the one in front.
        const std::unique_ptr<QMenu> menu(buildTabMenu(tabs_->tabBar()->tabAt(p)));
        if (menu) menu->exec(tabs_->tabBar()->mapToGlobal(p));
    });
    connect(tabs_, &QTabWidget::currentChanged, this, [this] {
        updateTitle();
        updateActions();
        updateLibraryBar();
        updateDiskBar();
        updateStatus();
        structureTimer_.start(0);
        if (findBar_) {
            findBar_->setEditor(currentEditor());
            if (findBar_->isVisible()) findBar_->refresh();
        }
        // The tree follows the editor, as PyCharm's Always Select Opened File.
        if (project_ && !restoring_)
            if (EditorWidget *ed = currentEditor()) tree_->revealPath(pathOf(ed));
    });
    defaultPython_ = DebugSession().python();
    confirmRerun_ = [this](const QString &title) {
        return QMessageBox::question(this, tr("Already running"),
                                     tr("'%1' is running. Stop it and start it again?").arg(title),
                                     QMessageBox::Yes | QMessageBox::Cancel,
                                     QMessageBox::Yes) == QMessageBox::Yes;
    };

    bpTimer_.setSingleShot(true);
    bpTimer_.setInterval(150);
    connect(&bpTimer_, &QTimer::timeout, this, &MainWindow::flushBreakpoints);

    // Before any editor exists, so the first tab already has the right
    // colours.
    appearance_ = appearance::saved();
    dark_ = appearance::apply(qApp, appearance_);
    palette_ = dark_ ? acedqt::Palette::tomorrowNight() : acedqt::Palette::dayfold();

    // Fonts before any widget exists, so nothing is laid out twice.
    baseUiFont_ = QApplication::font();
    QString settingsError;
    const bool settingsOk = settings_.load(&settingsError);
    QApplication::setFont(AppSettings::resolve(settings_.uiFontSpec(), baseUiFont_));
    connect(&settings_, &AppSettings::changed, this, [this] {
        applyAppSettings();
        statusBar()->showMessage(tr("Settings reloaded"), 4000);
    });
    connect(&settings_, &AppSettings::loadFailed, this, [this](const QString &m) {
        appendConsole(tr("[pybenchide] settings not applied: %1\n").arg(m), true);
        statusBar()->showMessage(tr("settings.json not applied; see the Console"), 8000);
    });

    connect(&claim_, &instances::Claim::raiseRequested, this, [this] {
        setWindowState(windowState() & ~Qt::WindowMinimized);
        show();
        raise();
        activateWindow();
        // Where the system lets no app put itself in front: the Dock icon
        // bounces, or the taskbar's flashes.
        QApplication::alert(this);
    });
    buildActions();
    buildDocks();
#ifndef Q_OS_MACOS
    for (QWidget *w : {static_cast<QWidget *>(tabs_), static_cast<QWidget *>(tree_)}) {
        auto *sc = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_P), w);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, [this] { showGoToFile(); });
    }
#endif
    if (!settingsOk)
        appendConsole(tr("[pybenchide] settings not applied: %1\n").arg(settingsError), true);
    applyFileTypes();  // no tabs yet: says so if settings.json names no such language

    assist_ = new CodeAssist(&lang_, [this] { return session(); },
                             [this] { return currentFrameId_; }, this);
    lspLabel_ = new QLabel(this);
    lspLabel_->setObjectName("languageServerStatus");
    statusBar()->addPermanentWidget(lspLabel_);
    buildStatus();
    stateLabel_ = new QLabel(tr("Idle"), this);
    statusBar()->addPermanentWidget(stateLabel_);
    // While Mute Breakpoints is on, so it is not forgotten.
    muteLabel_ = new QLabel(tr("Breakpoints muted"), this);
    muteLabel_->setObjectName("breakpointsMutedLabel");
    muteLabel_->setStyleSheet(messagecolors::errorStyle(palette()));
    muteLabel_->setVisible(muteAct_ && muteAct_->isChecked());
    statusBar()->addPermanentWidget(muteLabel_);
    assist_->setLaneTip([this](EditorWidget *ed, int row) { return breakpointTip(ed, row); });
    connect(&lang_, &LanguageService::stateChanged, this, [this](LspClient::State s) {
        updateLanguageStatus();
        structureTimer_.start(0);
        if (s == LspClient::State::Failed && !lang_.client()->lastError().isEmpty())
            appendConsole(tr("[pybenchide] language server: %1\n").arg(lang_.client()->lastError()),
                          true);
    });
    diagTimer_.setSingleShot(true);
    diagTimer_.setInterval(900);
    connect(&diagTimer_, &QTimer::timeout, this, [this] {
        refreshProblems();
        for (EditorWidget *ed : std::as_const(editors_)) showSquiggles(ed);
        updateLanguageStatus();
    });
    connect(&lang_, &LanguageService::linterStateChanged, this, [this](LspClient::State s) {
        updateLanguageStatus();
        if (s != LspClient::State::Failed) return;
        // Once each: the server restarts with every project, and without ruff
        // all that is missing is its warnings.
        const QString why = lang_.linterClient()->lastError();
        if (why.isEmpty() || linterErrors_.contains(why)) return;
        linterErrors_.insert(why);
        appendConsole(tr("[pybenchide] %1\n").arg(why), false);
    });
    connect(&lang_, &LanguageService::diagnosticsChanged, this, [this] { diagTimer_.start(); });
    if (!grammar_) statusBar()->showMessage(tr("No grammar corpus found: no syntax colouring"));

    loadSettings();
    updateActions();
    updateTitle();
}

MainWindow::~MainWindow() {
    // The runs' processes must not outlive the window, and their signals must
    // not reach widgets that are being torn down.
    for (RunInstance *inst : std::as_const(runs_)) {
        inst->disconnect(this);
        if (DebugSession *d = inst->anyDebugSession()) d->disconnect(this);
        if (inst->repl) inst->repl->disconnect(this);
    }
    current_ = nullptr;
    bpTimer_.stop();
    // ~QWidget closes the window AFTER this class's members are gone, and
    // closing moves focus: a Python or Args field with the cursor in it then
    // emits editingFinished, and saveSettings() would read the destroyed
    // editor map. The same for the project tree's signals.
    for (QObject *o : {static_cast<QObject *>(pythonEdit_), static_cast<QObject *>(argsEdit_),
                       static_cast<QObject *>(tree_), static_cast<QObject *>(tabs_),
                       static_cast<QObject *>(panel_), static_cast<QObject *>(&lang_),
                       static_cast<QObject *>(goToFile_)})
        if (o) o->disconnect(this);
}

// --- construction ----------------------------------------------------------

void MainWindow::buildDocks() {
    QMenu *view = menuBar()->findChild<QMenu *>("viewMenu");
    const QFont mono = terminalFont();
    auto dock = [&](const QString &title, const QString &name, QWidget *w,
                    Qt::DockWidgetArea area) {
        auto *d = new QDockWidget(title, this);
        d->setObjectName(name);
        d->setWidget(w);
        // Vertical: docks added to the same side stack top to bottom, all
        // visible at once, rather than becoming tabs.
        addDockWidget(area, d, Qt::Vertical);
        if (view) view->addAction(d->toggleViewAction());
        return d;
    };

    stack_ = new QListWidget(this);
    stack_->setObjectName("callStack");
    connect(stack_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < frames_.size()) selectFrame(row);
    });

    vars_ = new QTreeWidget(this);
    vars_->setObjectName("variables");
    vars_->setColumnCount(3);
    vars_->setHeaderLabels({tr("Name"), tr("Value"), tr("Type")});
    vars_->header()->setStretchLastSection(false);
    vars_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    vars_->setUniformRowHeights(true);
    connect(vars_, &QTreeWidget::itemExpanded, this, &MainWindow::fillChildren);
    vars_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(vars_, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint &p) { showVariableMenu(vars_, p); });

    auto *watchBox = new QWidget(this);
    auto *wl = new QVBoxLayout(watchBox);
    wl->setContentsMargins(0, 0, 0, 0);
    wl->setSpacing(2);
    watch_ = new QTreeWidget(watchBox);
    watch_->setObjectName("watch");
    watch_->setColumnCount(3);
    watch_->setHeaderLabels({tr("Expression"), tr("Value"), tr("Type")});
    watch_->header()->setStretchLastSection(false);
    watch_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    connect(watch_, &QTreeWidget::itemExpanded, this, &MainWindow::fillChildren);
    watch_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(watch_, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint &p) { showVariableMenu(watch_, p); });
    connect(watch_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int col) {
        if (col == 0 && !it->parent()) evaluateWatch(it);
    });
    auto *del = new QShortcut(QKeySequence::Delete, watch_);
    del->setContext(Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, [this] {
        QTreeWidgetItem *it = watch_->currentItem();
        while (it && it->parent()) it = it->parent();
        if (!it) return;
        ++watchGen_;  // its answers may still be in flight
        delete it;
        saveSettings();
    });
    watchInput_ = new QLineEdit(watchBox);
    watchInput_->setObjectName("watchInput");
    watchInput_->setPlaceholderText(tr("Add watch expression and press Enter"));
    connect(watchInput_, &QLineEdit::returnPressed, this, [this] {
        addWatch(watchInput_->text());
        watchInput_->clear();
    });
    wl->addWidget(watch_);
    wl->addWidget(watchInput_);
    // Right column, top to bottom: what is in scope, what is being watched,
    // how execution got here.
    QDockWidget *varsDock = dock(tr("Variables"), "variablesDock", vars_, Qt::RightDockWidgetArea);
    QDockWidget *watchDock = dock(tr("Watch"), "watchDock", watchBox, Qt::RightDockWidgetArea);
    // The process box over the frames, as PyCharm's Frames view has its
    // thread box: one entry per process of the selected run, shown only when
    // there is more than one (a run that started children).
    auto *stackBox = new QWidget(this);
    auto *sl = new QVBoxLayout(stackBox);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->setSpacing(2);
    processBox_ = new QComboBox(stackBox);
    processBox_->setObjectName("processBox");
    processBox_->setToolTip(tr("The process the panes show. A process that pauses takes them "
                               "unless the one shown is paused too."));
    processBox_->hide();
    connect(processBox_, &QComboBox::activated, this, [this](int i) {
        if (!current_) return;
        auto *d = reinterpret_cast<DebugSession *>(processBox_->itemData(i).value<quintptr>());
        if (current_->processes().contains(d)) focusProcess(current_, d);
    });
    sl->addWidget(processBox_);
    sl->addWidget(stack_);
    QDockWidget *stackDock =
        dock(tr("Call Stack"), "callStackDock", stackBox, Qt::RightDockWidgetArea);

    // Messages: what pybenchide itself has to say (settings, the language
    // server, files it could not open). A program's output goes to its own
    // run tab.
    console_ = new QPlainTextEdit(this);
    console_->setObjectName("console");
    console_->setReadOnly(true);
    console_->setFont(mono);
    console_->setMaximumBlockCount(20000);

    debugLog_ = new QPlainTextEdit(this);
    debugLog_->setObjectName("debugLog");
    debugLog_->setReadOnly(true);
    debugLog_->setFont(mono);
    debugLog_->setMaximumBlockCount(20000);
    debugLog_->hide();  // a tab only while traffic logging is on

    // One dock with a tab widget, not tabified docks: those can be dragged
    // apart, and a tab widget has close buttons and a corner + button. The
    // dock keeps the console's object name, so a saved layout still applies.
    panel_ = new QTabWidget(this);
    panel_->setObjectName("bottomPanel");
    panel_->setDocumentMode(true);
    panel_->setTabsClosable(true);
    panel_->setMovable(false);
    panel_->addTab(console_, tr("Messages"));
    if (QWidget *b = panel_->tabBar()->tabButton(0, QTabBar::RightSide)) b->hide();
    panel_->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);

    // Problems: the language server's diagnostics, every open file's. Always
    // there, like the Console.
    problems_ = new QTreeWidget(this);
    problems_->setObjectName("problems");
    problems_->setColumnCount(3);
    problems_->setHeaderLabels({tr("Where"), tr("Problem"), tr("Source")});
    problems_->header()->setStretchLastSection(false);
    problems_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    problems_->header()->resizeSection(0, 260);
    panel_->addTab(problems_, tr("Problems"));
    panel_->tabBar()->setTabButton(1, QTabBar::RightSide, nullptr);
    // References: filled by Find References, closable.
    refs_ = new QTreeWidget(this);
    refs_->setObjectName("references");
    refs_->setColumnCount(2);
    refs_->setHeaderLabels({tr("Where"), tr("Line")});
    refs_->header()->setStretchLastSection(true);
    refs_->header()->resizeSection(0, 260);
    refs_->hide();
    for (QTreeWidget *t : {problems_, refs_}) {
        t->setUniformRowHeights(true);
        connect(t, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it) {
            const QString path = it->data(0, kPathRole).toString();
            if (path.isEmpty()) return;
            jumpTo(path, {it->data(0, kRowRole).toInt(), it->data(0, kColRole).toInt()});
        });
    }
    auto *plus = new QToolButton(panel_);
    plus->setObjectName("newTerminalButton");
    plus->setText(QStringLiteral("+"));
    plus->setAutoRaise(true);
    plus->setToolTip(tr("New terminal"));
    connect(plus, &QToolButton::clicked, this, [this] { newTerminal(); });
    panel_->setCornerWidget(plus, Qt::TopRightCorner);
    connect(panel_, &QTabWidget::tabCloseRequested, this, &MainWindow::closePanelTab);
    // Bringing a run's tab forward (its output or its terminal) selects that
    // run, as clicking a session's tab in PyCharm's Debug window does.
    connect(panel_, &QTabWidget::currentChanged, this, [this](int i) {
        if (RunInstance *inst = runForWidget(panel_->widget(i))) selectRun(inst);
    });
    QDockWidget *panelDock = dock(tr("Output"), "consoleDock", panel_, Qt::BottomDockWidgetArea);
    panelDock->toggleViewAction()->setText(tr("Bottom Panel"));

    tree_ = new ProjectTree(this);
    treeDock_ = dock(tr("Project"), "projectDock", tree_, Qt::LeftDockWidgetArea);
    treeDock_->hide();  // until a project is open
    buildStructure();
    // Full height on the left, as PyCharm's Project window: the console
    // stops at its edge instead of running underneath it.
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    connect(tree_, &ProjectTree::fileOpenRequested, this, [this](const QString &p) {
        openAssociated(p);
    });
    connect(tree_, &ProjectTree::editorRequested, this, [this](const QString &p) {
        openPath(p);
    });
    connect(tree_, &ProjectTree::debugRequested, this, &MainWindow::debugFile);
    connect(tree_, &ProjectTree::runRequested, this, &MainWindow::runFile);
    connect(tree_, &ProjectTree::pathRenamed, this, &MainWindow::onPathRenamed);
    connect(tree_, &ProjectTree::pathRemoved, this, &MainWindow::onPathRemoved);
    tree_->setOpenIn([this](QMenu *menu, const QString &path) {
        for (const PluginManifest &m : plugins(path))
            menu->addAction(tr("Open in %1").arg(QString(m.name).replace(QLatin1Char('&'), QLatin1String("&&"))),
                            this, [this, id = m.id, path] { openInPlugin(id, path); })
                ->setObjectName(QStringLiteral("treeOpenIn:") + m.id);
    });
    tree_->setOpensElsewhere([this](const QString &p) {
        const QString how = filetypes::valueFor(p, settings_.fileOpeners());
        return !how.isEmpty() && how != filetypes::kOpenInEditor;
    });
    tree_->setUnsavedQuery([this](const QStringList &paths) {
        QStringList out;
        for (auto it = editors_.cbegin(); it != editors_.cend(); ++it) {
            if (!it.value()->isModified()) continue;
            for (const QString &p : paths) {
                const QString c = QDir::cleanPath(p);
                if (it.key() == c || it.key().startsWith(c + QLatin1Char('/'))) {
                    out << it.key();
                    break;
                }
            }
        }
        return out;
    });
    connect(tree_, &ProjectTree::statusMessage, this,
            [this](const QString &m) { statusBar()->showMessage(m, 4000); });
    connect(tree_, &ProjectTree::errorOccurred, this, [this](const QString &m) {
        appendConsole(tr("[pybenchide] %1\n").arg(m), true);
        statusBar()->showMessage(m, 8000);
    });
    resizeDocks({varsDock}, {460}, Qt::Horizontal);
    resizeDocks({varsDock, watchDock, stackDock}, {320, 160, 150}, Qt::Vertical);
}

void MainWindow::loadSettings() {
    QSettings s = appState();
    loadAppRunSettings();
    trafficAct_->setChecked(s.value("logTraffic", false).toBool());
    {
        const QSignalBlocker block(runInTermAct_);  // not a save mid-load
        runInTermAct_->setChecked(s.value("runInTerminal", false).toBool());
        const QSignalBlocker block2(stepIntoLibAct_);
        stepIntoLibAct_->setChecked(s.value("stepIntoLibraries", false).toBool());
        const QSignalBlocker block3(subProcAct_);
        subProcAct_->setChecked(s.value("attachSubprocesses", true).toBool());
        const QSignalBlocker block4(wrapAct_);
        wrapAct_->setChecked(s.value("wordWrap", false).toBool());
    }
    editorZoom_ = s.value("editorZoom", 0).toInt();
    if (s.contains("geometry")) restoreGeometry(s.value("geometry").toByteArray());
    if (s.contains("state")) restoreState(s.value("state").toByteArray());
    // The saved dock layout may show the Project dock; with no project yet,
    // it stays hidden.
    treeDock_->hide();
}

void MainWindow::loadAppRunSettings() {
    QSettings s = appState();
    restoring_ = true;
    pythonEdit_->setText(s.value("python").toString());
    argsEdit_->setText(s.value("args").toString());
    argsOwner_.clear();
    setWatches(s.value("watches").toStringList());
    restoring_ = false;
    if (runCombo_) rebuildRunCombo();
    updatePythonPlaceholder();
}

void MainWindow::saveSettings() {
    if (restoring_) return;  // half-restored state is not worth keeping
    QSettings s = appState();
    s.setValue("logTraffic", trafficAct_->isChecked());
    s.setValue("runInTerminal", runInTermAct_->isChecked());
    s.setValue("stepIntoLibraries", stepIntoLibAct_->isChecked());
    s.setValue("attachSubprocesses", subProcAct_->isChecked());
    if (project_) {
        captureWorkspace();
        QString err;
        if (!project_->save(&err) && !err.isEmpty())
            appendConsole(tr("[pybenchide] cannot save project settings: %1\n").arg(err), true);
        return;
    }
    s.setValue("python", pythonEdit_->text());
    s.setValue("args", argsEdit_->text());
    s.setValue("watches", watchExpressions());
}

QStringList MainWindow::watchExpressions() const {
    QStringList out;
    for (int i = 0; i < watch_->topLevelItemCount(); ++i) out << watch_->topLevelItem(i)->text(0);
    return out;
}

void MainWindow::setWatches(const QStringList &expressions) {
    const bool was = restoring_;
    restoring_ = true;  // addWatch() saves; not one entry at a time
    ++watchGen_;
    watch_->clear();
    for (const QString &w : expressions) addWatch(w);
    restoring_ = was;
}

void MainWindow::updatePythonPlaceholder() {
    // What runs when the field is empty: the project's venv, if it has one,
    // else the session's default.
    const QString venv = project_ ? project_->detectedPython() : QString();
    pythonEdit_->setPlaceholderText(venv.isEmpty() ? defaultPython_ : venv);
    if (packages_) packages_->setInterpreter(projectPython());
}

QString MainWindow::projectPython() const {
    QString python = project_ ? project_->effectivePython() : QString();
    if (python.isEmpty()) python = pythonEdit_->text().trimmed();
    if (python.isEmpty()) python = defaultPython_;
    return DebugSession::interpreterPath(python);
}

void MainWindow::setTrafficLogging(bool on) {
    // The runs' DAP traffic is connected once per session (wireEngines())
    // and checks the action as it goes; debugpy's own log directory is read
    // at each start.
    disconnect(lspTrafficConn_);
    for (PluginTab *t : pluginTabs()) t->setTrafficLogged(on);
    const int logIndex = panel_->indexOf(debugLog_);
    if (on) {
        if (logIndex < 0)
            panel_->insertTab(panel_->indexOf(problems_) + 1, debugLog_, tr("Debugger Log"));
        lspTrafficConn_ = connect(lang_.client(), &LspClient::traffic, this,
                                  [this](bool out, const QByteArray &json) {
                                      appendLog(QString::fromUtf8(out ? "LSP >>> " : "LSP <<< ") +
                                                QString::fromUtf8(json) + "\n");
                                  });
    } else {
        if (logIndex >= 0) panel_->removeTab(logIndex);  // kept, with its text
    }
    saveSettings();
}

void MainWindow::closeEvent(QCloseEvent *e) {
    QStringList dirty;
    for (int i = 0; i < tabs_->count(); ++i) {
        auto *ed = qobject_cast<EditorWidget *>(tabs_->widget(i));
        if (ed && ed->isModified()) dirty << tabs_->tabText(i);
    }
    if (!dirty.isEmpty()) {
        const auto b = QMessageBox::question(
            this, tr("Unsaved changes"),
            tr("Discard unsaved changes to %1?").arg(dirty.join(", ")),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
        if (b != QMessageBox::Discard) {
            e->ignore();
            return;
        }
    }
    if (!mayClosePlugins(pluginTabs())) {
        e->ignore();
        return;
    }
    stopAll();
    // Politely, so that one can close its database; there is no event loop
    // after this to do it later.
    for (PluginTab *t : pluginTabs()) t->client()->stopAndWait(1500);
    for (TerminalTab *t : terminals()) t->terminate();
    QSettings s = appState();
    s.setValue("geometry", saveGeometry());
    s.setValue("state", saveState());
    saveSettings();
    e->accept();
}

// --- files -----------------------------------------------------------------

QFont MainWindow::editorFont() const {
    QFont f = AppSettings::resolve(settings_.editorFontSpec(),
                                   AppSettings::defaultFixedFont());
    if (editorZoom_ != 0)
        f.setPointSizeF(std::clamp(QFontInfo(f).pointSizeF() + editorZoom_, kMinEditorPoints,
                                   kMaxEditorPoints));
    return f;
}

void MainWindow::zoomCurrent(int by) {
    PluginTab *t = currentPluginTab();
    if (PluginImage *i = t ? t->image() : nullptr) {
        if (by > 0) i->zoomIn();
        else if (by < 0) i->zoomOut();
        else i->setZoom(1);
        return;
    }
    setEditorZoom(by ? editorZoom_ + by : 0);
}

void MainWindow::setEditorZoom(int points) {
    // The settings' own size is the one Actual Size goes back to. Stopped at
    // the limits, so that zooming back starts at once.
    const double base = QFontInfo(AppSettings::resolve(
                                      settings_.editorFontSpec(),
                                      AppSettings::defaultFixedFont()))
                            .pointSizeF();
    points = std::clamp(points, std::min(0, int(kMinEditorPoints - base)),
                        std::max(0, int(kMaxEditorPoints - base)));
    if (points != editorZoom_) {
        editorZoom_ = points;
        appState().setValue("editorZoom", points);
        const QFont f = editorFont();
        for (EditorWidget *e : std::as_const(editors_)) e->setEditorFont(f);
        for (PluginTab *t : pluginTabs()) t->setEditorFont(f);
    }
    statusBar()->showMessage(tr("Editor font: %1 pt").arg(editorFont().pointSizeF()), 3000);
}

QFont MainWindow::terminalFont() const {
    return AppSettings::resolve(settings_.terminalFontSpec(),
                                AppSettings::defaultFixedFont());
}

void MainWindow::applyFonts() {
    QApplication::setFont(AppSettings::resolve(settings_.uiFontSpec(), baseUiFont_));
    const QFont ed = editorFont();
    for (EditorWidget *e : std::as_const(editors_)) e->setEditorFont(ed);
    for (PluginTab *t : pluginTabs()) t->setEditorFont(ed);
    const QFont term = terminalFont();
    for (QWidget *w : {static_cast<QWidget *>(console_), static_cast<QWidget *>(debugLog_)})
        w->setFont(term);
    for (RunInstance *inst : std::as_const(runs_)) {
        if (inst->console) inst->console->setFont(term);
        if (inst->repl) inst->repl->setFont(term);
    }
    for (TerminalTab *t : terminals()) t->setTerminalFont(term);
    for (PluginTab *t : pluginTabs()) t->setTerminalFont(term);
    if (findFiles_) findFiles_->setResultFont(term);
}

// --- evaluate expression ---------------------------------------------------

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    auto *ed = watched ? qobject_cast<EditorWidget *>(watched->parent()) : nullptr;
    if (!ed || !editors_.values().contains(ed)) return QMainWindow::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease: {
        // Cmd+click (Ctrl+click off the Mac): go to definition, as PyCharm and
        // VS Code. Qt reports Cmd as ControlModifier on a Mac.
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() != Qt::LeftButton || !(me->modifiers() & Qt::ControlModifier) ||
            !LanguageService::isPythonPath(pathOf(ed)))
            break;
        if (event->type() == QEvent::MouseButtonPress)
            goToDefinition(ed, ed->positionForPoint(me->position()));
        return true;
    }
    // Tooltips (diagnostics, hover values and docs) are CodeAssist's.
    default:
        break;
    }
    return QMainWindow::eventFilter(watched, event);
}

// --- variable context menu and View Value ----------------------------------

void MainWindow::setAppearance(appearance::Mode m) {
    appearance_ = m;
    appearance::save(m);
    for (QAction *a : appearanceGroup_->actions())
        a->setChecked(a->data().toInt() == static_cast<int>(m));
    applyEditorColors(appearance::apply(qApp, m));
}

void MainWindow::applyEditorColors(bool dark) {
    dark_ = dark;
    updateLibraryBar();
    updateDiskBar();
    applyToolIcons();
    palette_ = dark ? acedqt::Palette::tomorrowNight() : acedqt::Palette::dayfold();
    for (EditorWidget *ed : std::as_const(editors_)) ed->setEditorPalette(palette_);
    for (TerminalTab *t : terminals()) applyTerminalColors(t);
    for (RunInstance *inst : std::as_const(runs_))
        if (inst->links) inst->links->setDark(dark);
    if (structure_) structure_->setDark(dark);
    for (PluginTab *t : pluginTabs()) t->setLook({grammar_.get(), palette_, editorFont(), terminalFont(), dark});
    if (muteLabel_)
        muteLabel_->setStyleSheet(QStringLiteral("color: %1").arg(messagecolors::error(dark).name()));
    for (EditorWidget *ed : std::as_const(editors_)) showSquiggles(ed);
    // The band behind the line the debugger stopped on is the palette's too.
    for (Decoration &d : decorations_) {
        if (!d.editor || !d.highlightId) continue;
        const int row = d.editor->rowHighlightRow(d.highlightId);
        d.editor->removeRowHighlight(d.highlightId);
        d.highlightId = row >= 0 ? d.editor->addRowHighlight(row, palette_.executionLineColor()) : 0;
    }
}

bool MainWindow::event(QEvent *e) {
    if ((e->type() == QEvent::ApplicationPaletteChange || e->type() == QEvent::ThemeChange) &&
        appearance_ == appearance::Mode::System) {
        // Only while following the desktop: with Light or Dark the palette
        // change came from apply() itself.
        const bool now = appearance::systemIsDark();
        if (now != dark_) applyEditorColors(now);
    }
    return QMainWindow::event(e);
}
