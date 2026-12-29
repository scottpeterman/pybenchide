// src/mainwindow_runs.cpp
//
// MainWindow: run configurations, run instances, launch, stop, pause, REPL.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"
#include "envvars.h"
#include "runargs.h"

QString MainWindow::selectedKey() const {
    if (project_) {
        const int i = project_->runIndex(project_->currentRun);
        if (i >= 0) return project_->runConfigs[i].name;
    }
    // Current File: in a project Start turns it into a configuration, named
    // as ensureRunConfig() would name it; without one the key is the path.
    EditorWidget *ed = currentEditor();
    if (!ed) return QString();
    if (project_) {
        const int i = project_->runIndexForFile(pathOf(ed));
        return i >= 0 ? project_->runConfigs[i].name : QString();
    }
    return pathOf(ed);
}

bool MainWindow::resolveTarget(Target *t) {
    EditorWidget *ed = currentEditor();
    // What to run. With a project, the selected configuration; Current File
    // runs the tab in front and makes it the selection, as PyCharm does, so
    // the next start runs it again from whatever tab is in front then.
    std::optional<Project::RunConfig> config;
    if (project_) {
        storeArgs();
        if (project_->runIndex(project_->currentRun) < 0) {
            if (!ed) {
                statusBar()->showMessage(tr("Open a Python file to run"), 5000);
                return false;
            }
            const int i = project_->ensureRunConfigForFile(pathOf(ed), argsEdit_->text());
            selectRunConfig(project_->runConfigs[i].name);
        }
        config = project_->runConfigs[project_->runIndex(project_->currentRun)];
        // A module is not checked: it may be installed in the venv
        // (python -m pytest) rather than be a folder in the project.
        if (config->module.isEmpty() && config->attach.isEmpty() && !QFileInfo(config->script).isFile()) {
            const QString m = tr("%1: no such script: %2")
                                  .arg(config->name, QDir::toNativeSeparators(config->script));
            appendConsole(tr("[pybenchide] %1\n").arg(m), true);
            statusBar()->showMessage(m, 8000);
            return false;
        }
    } else if (!ed) {
        statusBar()->showMessage(tr("Open a Python file to run"), 5000);
        return false;
    }

    // Run what is on screen. Python reads the file from disk, and a
    // breakpoint on a line that only exists in the buffer would never bind.
    for (EditorWidget *e : std::as_const(editors_))
        if (e->isModified() && !saveEditor(e)) return false;

    t->python = pythonEdit_->text().trimmed();
    t->args = argsEdit_->text();
    t->cwd.clear();
    if (project_) {
        saveSettings();  // the fields as typed, into project.json
        t->python = project_->effectivePython(*config);
        t->cwd = project_->effectiveCwd(*config);
        t->script = config->script;
        t->module = config->module;
        t->attach = config->attach;
        t->remoteRoot = config->remoteRoot;
        t->args = config->args;
        t->key = config->name;
        t->title = config->name;
        // Read now, at every start, so an edit to the .env file needs no
        // trip through the dialog. A file that is missing stops the run:
        // starting without the variables it holds is the worse surprise.
        envvars::Resolved env;
        QString err;
        const QString shown = config->envFile.isEmpty()
                                  ? QString()
                                  : QDir::toNativeSeparators(
                                        QDir(project_->root()).relativeFilePath(config->envFile));
        if (!envvars::resolve(config->env, config->envFile, shown, &env, &err)) {
            const QString m = tr("%1: %2").arg(config->name, err);
            appendConsole(tr("[pybenchide] %1\n").arg(m), true);
            statusBar()->showMessage(m, 8000);
            return false;
        }
        t->env = env.vars;
        t->envSources = env.sources;
        t->envWarnings = env.warnings;
    } else {
        t->script = pathOf(ed);
        t->module.clear();
        t->key = t->script;
        t->title = QFileInfo(t->script).fileName();
    }
    if (t->python.isEmpty()) t->python = defaultPython_;
    return true;
}

QString MainWindow::targetTitle() const {
    if (project_) {
        const int i = project_->runIndex(project_->currentRun);
        if (i >= 0) return project_->runConfigs[i].name;
    }
    EditorWidget *ed = currentEditor();
    return ed ? QFileInfo(pathOf(ed)).fileName() : QString();
}

bool MainWindow::startContinues() const {
    // Continue only the run the toolbar's box is showing. With another
    // configuration chosen there, the button debugs that one, so a second
    // debug run can start while the first is paused. Without a project the
    // box always says Current File, and a paused run is continued.
    if (!pausedSession()) return false;
    return !project_ || selectedKey() == current_->key();
}

void MainWindow::startOrContinue() {
    if (startContinues()) {
        pausedSession()->resume();
        return;
    }
    launch(RunInstance::Mode::Debug);
}

void MainWindow::rerun() {
    if (!current_) return;
    const RunInstance::Mode mode = current_->mode();
    const QString key = current_->key();
    if (project_) {
        // The configuration as it is now, which may have been edited since.
        if (project_->runIndex(key) < 0) {
            statusBar()->showMessage(tr("%1 is no longer a run configuration").arg(key), 5000);
            return;
        }
        if (project_->currentRun != key) selectRunConfig(key);
    } else if (!openPath(key)) {
        return;  // without a project the key is the script
    }
    launch(mode, false);
}

void MainWindow::launch(RunInstance::Mode mode, bool ask) {
    Target t;
    if (!resolveTarget(&t)) return;
    if (!t.attach.isEmpty() && mode == RunInstance::Mode::Run) {
        statusBar()->showMessage(tr("%1 attaches to a program that is running: use Debug").arg(t.title), 5000);
        return;
    }
    RunInstance *inst = runFor(t.key);
    if (inst && inst->isActive()) {
        // One instance per configuration, as PyCharm's default: starting it
        // again means stop, then start.
        if (ask && (!confirmRerun_ || !confirmRerun_(t.title))) return;
        QPointer<RunInstance> guard(inst);
        auto conn = std::make_shared<QMetaObject::Connection>();
        *conn = connect(inst, &RunInstance::terminated, this, [this, guard, conn, mode, t] {
            disconnect(*conn);
            // After the terminated handlers have run, so the old run is over
            // in every view before the new one starts.
            QTimer::singleShot(0, this, [this, guard, mode, t] {
                if (guard && !guard->closing && !guard->isActive()) startRun(guard, mode, t);
            });
        });
        inst->stop();
        return;
    }
    if (!inst) inst = createRun(t.key, t.title);
    startRun(inst, mode, t);
}

RunInstance *MainWindow::createRun(const QString &key, const QString &title) {
    auto *inst = new RunInstance(key, title, this);
    runs_ << inst;

    const QFont mono = terminalFont();
    inst->box = new QWidget(panel_);
    inst->box->setObjectName("runTab");
    auto *l = new QVBoxLayout(inst->box);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(2);
    inst->console = new QPlainTextEdit(inst->box);
    inst->console->setObjectName("runConsole");
    inst->console->setReadOnly(true);
    inst->console->setFont(mono);
    inst->console->setMaximumBlockCount(20000);
    inst->links = new OutputLinks(inst->console);
    inst->links->setDark(dark_);
    connect(inst->links, &OutputLinks::activated, this, &MainWindow::openOutputLink);
    inst->repl = new QLineEdit(inst->box);
    inst->repl->setObjectName("repl");
    inst->repl->setFont(mono);
    inst->repl->setPlaceholderText(tr("Evaluate in the selected frame (while paused)"));
    inst->repl->hide();  // a Debug run's
    l->addWidget(inst->console);
    l->addWidget(inst->repl);
    connect(inst->repl, &QLineEdit::returnPressed, this, [this, inst] { runRepl(inst); });
    {
        // Added without selecting it: startRun() does that once the run is
        // configured, so the panes never follow a run that has not started.
        const QSignalBlocker block(panel_);
        const int idx = panel_->addTab(inst->box, title);
        panel_->setTabToolTip(idx, key);
    }

    connect(inst, &RunInstance::stateChanged, this,
            [this, inst](DebugSession::State s) { onRunState(inst, s); });
    connect(inst, &RunInstance::output, this, [this, inst](const QString &text, bool isError) {
        // No tab is raised for stderr: logging writes its INFO lines there,
        // and each one took the panel from the terminal being typed in. A run
        // that fails comes to the front when it ends: onTerminated().
        appendRun(inst, text, isError);
    });
    connect(inst, &RunInstance::errorOccurred, this, [this, inst](const QString &m) {
        appendRun(inst, tr("[pybenchide] %1\n").arg(m), true);
        statusBar()->showMessage(tr("%1: %2").arg(inst->title(), m), 8000);
    });
    connect(inst, &RunInstance::terminated, this,
            [this, inst](int code, bool killed) { onTerminated(inst, code, killed); });
    return inst;
}

void MainWindow::wireEngines(RunInstance *inst) {
    // Each engine once, the first time it is made.
    if (DebugSession *d = inst->anyDebugSession(); d && !d->property("wired").toBool()) {
        wireProcess(inst, d);
        // The root's results only: every child gets the same lines, and the
        // dots in the editor are one set.
        connect(d, &DebugSession::breakpointsUpdated, this, &MainWindow::onBreakpointsUpdated);
        connect(inst, &RunInstance::processAdded, this, [this, inst](DebugSession *c) {
            wireProcess(inst, c);
            if (inst == current_) refreshProcessBox();
        });
        connect(inst, &RunInstance::processRemoved, this,
                [this, inst](DebugSession *, bool wasFocus) { onProcessRemoved(inst, wasFocus); });
        d->setTerminalLauncher([this, inst](const QStringList &args, const QString &cwd,
                                            const QStringList &env, const QString &,
                                            QString *error) {
            return launchInTerminal(inst, args, cwd, env, error) != nullptr;
        });
    }
    if (RunProcess *r = inst->runProcess(); r && !r->property("wired").toBool()) {
        r->setProperty("wired", true);
        r->setTerminalLauncher([this, inst](const QStringList &args, const QString &cwd,
                                            const QStringList &env, const QString &,
                                            QString *error) {
            return launchInTerminal(inst, args, cwd, env, error);
        });
    }
}

void MainWindow::wireProcess(RunInstance *inst, DebugSession *d) {
    if (d->property("wired").toBool()) return;
    d->setProperty("wired", true);
    connect(d, &DebugSession::stopped, this,
            [this, inst, d](const QString &r, const QString &desc,
                            const QVector<DebugSession::StackFrame> &f) {
                onStopped(inst, d, r, desc, f);
            });
    connect(d, &DebugSession::resumed, this, [this, inst, d] { onResumed(inst, d); });
    // Read as each message passes, so turning logging on or off reaches runs
    // already going. With more than one run, each line says whose; a child's
    // says which process too.
    connect(d->client(), &DapClient::traffic, this,
            [this, inst, d](bool out, const QByteArray &json) {
                if (!trafficAct_->isChecked()) return;
                QString prefix = QString::fromUtf8(out ? ">>> " : "<<< ");
                if (d->isChild())
                    prefix = QStringLiteral("[%1 %2] ").arg(inst->title(), d->label()) + prefix;
                else if (runs_.size() > 1)
                    prefix = QStringLiteral("[%1] ").arg(inst->title()) + prefix;
                appendLog(prefix + QString::fromUtf8(json) + "\n");
            });
}

void MainWindow::startRun(RunInstance *inst, RunInstance::Mode mode, const Target &t) {
    inst->prepare(mode);
    wireEngines(inst);
    inst->setTitle(t.title);
    inst->repl->setVisible(mode == RunInstance::Mode::Debug);

    if (DebugSession *d = inst->debugSession()) {
        // Every open file's breakpoints, as they are now. Later changes reach
        // it through flushBreakpoints(), with every other debug run's.
        for (auto it = editors_.cbegin(); it != editors_.cend(); ++it)
            d->setBreakpoints(it.key(), sourceBreakpoints(it.value()));
        d->setPython(t.python);
        d->setExtraEnv(t.env);
        d->setToolsPython(settings_.toolsPython());
        d->setRunInTerminal(runInTermAct_->isChecked());
        d->setJustMyCode(!stepIntoLibAct_->isChecked());
        d->setSubProcess(subProcAct_->isChecked());
        d->setExceptionFilters(exceptionFilters());
        // AppLocalDataLocation: ~/Library/Application Support/pybenchide on a
        // Mac, ~/.local/share/pybenchide on Linux.
        d->setDebugpyLogDir(debugpyLogAct_->isChecked()
                                ? QStandardPaths::writableLocation(
                                      QStandardPaths::AppLocalDataLocation) +
                                      "/debugpy-logs"
                                : QString());
    } else if (RunProcess *r = inst->runProcess()) {
        r->setPython(t.python);
        r->setExtraEnv(t.env);
        r->setRunInTerminal(runInTermAct_->isChecked());
    }

    // The cursor out of Python and Args before they turn read-only, so no
    // half-finished edit or input-method composition is left open in them.
    if (QWidget *f = QApplication::focusWidget(); f == pythonEdit_ || f == argsEdit_)
        if (EditorWidget *ed = currentEditor()) ed->setFocus(Qt::OtherFocusReason);
    inst->startPython = pythonEdit_->text();
    inst->startArgs = argsEdit_->text();
    inst->fieldsSet = true;

    const int idx = panel_->indexOf(inst->box);
    if (idx >= 0)
        panel_->setTabToolTip(idx, !t.attach.isEmpty() ? tr("Attached to %1").arg(t.attach)
                                   : t.module.isEmpty() ? QDir::toNativeSeparators(t.script)
                                                      : QStringLiteral("python -m %1").arg(t.module));
    selectRun(inst);
    appendRun(inst,
              tr("\n--- %1 %2 %3\n")
                  .arg(!t.attach.isEmpty() ? tr("attach")
                       : mode == RunInstance::Mode::Debug ? tr("debug") : tr("run"),
                       t.title, t.args),
              false);
    // Names only: values can be passwords, and this panel is on screen.
    if (!t.envSources.isEmpty())
        appendRun(inst, tr("[pybenchide] env: %1\n").arg(t.envSources.join(QStringLiteral(", "))),
                  false);
    for (const QString &w : t.envWarnings)
        appendRun(inst, tr("[pybenchide] env: skipped %1\n").arg(w), true);
    inst->links->setBaseDir(t.cwd.isEmpty() ? QFileInfo(t.script).absolutePath() : t.cwd);
    inst->links->setRemoteRoot(t.remoteRoot);
    QString host;
    int port = 0;
    if (Project::splitAddress(t.attach, &host, &port))
        inst->attachTo(host, port, t.cwd, t.remoteRoot);
    else if (!t.attach.isEmpty())
        inst->attachTo(t.attach, 0, {}, {});  // says what is wrong with it
    else if (t.module.isEmpty())
        inst->start(t.script, runargs::split(t.args), t.cwd);
    else
        inst->startModule(t.module, runargs::split(t.args), t.cwd);
    updateRunTab(inst);
}

void MainWindow::debugFile(const QString &path) {
    if (!openPath(path)) return;
    if (project_) {
        storeArgs();
        const int i =
            project_->ensureRunConfigForFile(DebugSession::normalizePath(path), QString());
        selectRunConfig(project_->runConfigs[i].name);
    }
    launch(RunInstance::Mode::Debug);
}

void MainWindow::runFile(const QString &path) {
    if (!openPath(path)) return;
    if (project_) {
        storeArgs();
        const int i =
            project_->ensureRunConfigForFile(DebugSession::normalizePath(path), QString());
        selectRunConfig(project_->runConfigs[i].name);
    }
    launch(RunInstance::Mode::Run);
}

RunInstance *MainWindow::runFor(const QString &key) const {
    if (key.isEmpty()) return nullptr;
    for (RunInstance *inst : runs_)
        if (inst->key() == key && !inst->closing) return inst;
    return nullptr;
}

RunInstance *MainWindow::runForWidget(QWidget *w) const {
    if (!w) return nullptr;
    for (RunInstance *inst : runs_)
        if (!inst->closing && (w == inst->box || w == inst->terminal.data())) return inst;
    return nullptr;
}

bool MainWindow::isRunning() const { return activeRunCount() > 0; }

int MainWindow::activeRunCount() const {
    int n = 0;
    for (RunInstance *inst : runs_)
        if (inst->isActive()) ++n;
    return n;
}

QList<DebugSession *> MainWindow::liveDebugSessions() const {
    QList<DebugSession *> out;
    for (RunInstance *inst : runs_)
        if (DebugSession *d = inst->debugSession(); d && d->isActive()) out << d;
    return out;
}

void MainWindow::selectRun(RunInstance *inst) {
    if (inst && inst->closing) inst = nullptr;
    if (inst != current_) {
        if (current_) current_->selectedFrame = std::max(0, stack_->currentRow());
        clearExecution();
        clearPausedViews();
        current_ = inst;
        // The box shows the selected run's configuration, so Debug, Run and
        // Args all mean the run being looked at.
        if (inst && project_ && project_->runIndex(inst->key()) >= 0 &&
            project_->currentRun != inst->key())
            selectRunConfig(inst->key());
        if (inst && inst->activeSession() &&
            inst->activeSession()->state() == DebugSession::State::Stopped && !inst->frames.isEmpty())
            showPaused(inst);
        // The other run's Evaluate result means nothing here.
        if (evalDialog_) evalDialog_->resultTree()->clear();
    }
    if (inst && inst->box && panel_->currentWidget() != inst->box &&
        panel_->currentWidget() != inst->terminal.data())
        panel_->setCurrentWidget(inst->box);
    refreshProcessBox();
    applyToolIcons();
    updateStateLabel();
    updateActions();
    updateTitle();
}

void MainWindow::removeRun(RunInstance *inst) {
    if (!inst) return;
    if (inst == current_) {
        clearExecution();
        clearPausedViews();
        current_ = nullptr;
    }
    runs_.removeAll(inst);
    const int i = panel_->indexOf(inst->box);
    if (i >= 0) panel_->removeTab(i);
    inst->disconnect(this);
    if (DebugSession *d = inst->anyDebugSession()) d->disconnect(this);
    if (inst->box) inst->box->deleteLater();
    inst->deleteLater();
    // The run tab that comes forward in its place selects its run; with none,
    // the most recent run still there.
    if (!current_) {
        RunInstance *next = runForWidget(panel_->currentWidget());
        if (!next && !runs_.isEmpty()) next = runs_.last();
        if (next) {
            const QSignalBlocker block(panel_);  // keep the tab the user is on
            selectRun(next);
        }
    }
    updateStateLabel();
    updateActions();
    updateTitle();
}

void MainWindow::updateRunTab(RunInstance *inst) {
    const int i = panel_->indexOf(inst->box);
    if (i < 0) return;
    using toolicons::Kind;
    const auto s = inst->state();
    QIcon icon;
    if (s == DebugSession::State::Stopped)
        icon = toolicons::icon(Kind::Pause, dark_);
    else
        icon = toolicons::icon(inst->isDebug() ? Kind::Debug : Kind::Start, dark_);
    if (s == DebugSession::State::Idle)
        // Greyed: there, with its output, but not running.
        icon = QIcon(icon.pixmap(QSize(16, 16), devicePixelRatioF(), QIcon::Disabled));
    panel_->setTabIcon(i, icon);
    panel_->setTabText(i, inst->title());
}

void MainWindow::rebuildStopMenu() {
    stopMenu_->clear();
    for (RunInstance *inst : std::as_const(runs_)) {
        if (!inst->isActive()) continue;
        QAction *a = stopMenu_->addAction(tr("Stop '%1'").arg(inst->title()), this,
                                          [inst] { inst->stop(); });
        a->setIcon(toolicons::icon(inst->isDebug() ? toolicons::Kind::Debug
                                                   : toolicons::Kind::Start,
                                   dark_));
    }
    if (stopMenu_->isEmpty()) {
        stopMenu_->addAction(tr("(nothing running)"))->setEnabled(false);
        return;
    }
    stopMenu_->addSeparator();
    stopMenu_->addAction(stopAllAct_);
}

void MainWindow::rebuildRunCombo() {

    const QSignalBlocker block(runCombo_);
    runCombo_->clear();
    if (project_) {
        for (const Project::RunConfig &c : std::as_const(project_->runConfigs)) {
            runCombo_->addItem(c.name, c.name);
            const int i = runCombo_->count() - 1;
            if (c.script.isEmpty()) {
                runCombo_->setItemData(i, c.attach.isEmpty() ? QStringLiteral("python -m %1").arg(c.module)
                                                             : tr("Attach to %1").arg(c.attach),
                                       Qt::ToolTipRole);
                continue;
            }
            const bool missing = !QFileInfo(c.script).isFile();
            runCombo_->setItemData(i,
                                   missing ? tr("%1 (missing)").arg(QDir::toNativeSeparators(c.script))
                                           : QDir::toNativeSeparators(project_->relative(c.script)),
                                   Qt::ToolTipRole);
        }
        if (!project_->runConfigs.isEmpty()) runCombo_->insertSeparator(runCombo_->count());
    }
    runCombo_->addItem(tr("Current File"), kCurrentFileItem);
    runCombo_->setItemData(runCombo_->count() - 1, tr("The tab in front"), Qt::ToolTipRole);
    if (project_) {
        runCombo_->insertSeparator(runCombo_->count());
        runCombo_->addItem(tr("Edit Configurations..."), kEditConfigsItem);
    }
    const int cur = project_ ? project_->runIndex(project_->currentRun) : -1;
    runCombo_->setCurrentIndex(cur >= 0 ? runCombo_->findData(project_->currentRun)
                                        : runCombo_->findData(kCurrentFileItem));
}

void MainWindow::storeArgs() {
    if (!project_) return;
    const int i = project_->runIndex(argsOwner_);
    if (i >= 0 && !project_->runConfigs[i].attach.isEmpty()) return;
    if (i >= 0)
        project_->runConfigs[i].args = argsEdit_->text();
    else
        project_->args = argsEdit_->text();
}

void MainWindow::loadArgs() {
    if (!project_) return;
    const int i = project_->runIndex(project_->currentRun);
    argsOwner_ = i >= 0 ? project_->currentRun : QString();
    const bool was = restoring_;
    restoring_ = true;
    // A program that is running has its arguments. updateActions() makes the
    // field read-only.
    const bool attach = i >= 0 && !project_->runConfigs[i].attach.isEmpty();
    argsEdit_->setText(attach ? QString() : i >= 0 ? project_->runConfigs[i].args : project_->args);
    argsEdit_->setPlaceholderText(attach   ? tr("none: it is running already")
                                  : i >= 0 ? tr("arguments for %1").arg(project_->currentRun)
                                         : tr("script arguments"));
    restoring_ = was;
}

void MainWindow::selectRunConfig(const QString &name) {
    if (!project_) return;
    storeArgs();  // the field's text to the configuration it belonged to
    project_->currentRun = project_->runIndex(name) >= 0 ? name : QString();
    rebuildRunCombo();
    loadArgs();
    saveSettings();
    updateActions();
}

bool MainWindow::editRunConfigs() {
    if (!project_) return false;
    storeArgs();
    EditorWidget *ed = currentEditor();
    const QString newScript =
        ed && !libraryEditors_.contains(ed) ? pathOf(ed) : QString();
    RunConfigDialog dlg(*project_, newScript, this);
    if (dlg.exec() != QDialog::Accepted) return false;
    const auto configs = dlg.configs();
    const QString sel = dlg.selectedName();
    if (configs == project_->runConfigs && sel == project_->currentRun) return false;
    project_->runConfigs = configs;
    // The one selected in the dialog becomes the one Start runs; with none
    // left, Current File.
    project_->currentRun = project_->runIndex(sel) >= 0 ? sel : QString();
    rebuildRunCombo();
    loadArgs();
    saveSettings();
    updateActions();
    return true;
}

void MainWindow::stopDebugging() {
    RunInstance *target = current_ && current_->isActive() ? current_.data() : nullptr;
    if (!target && activeRunCount() == 1)
        for (RunInstance *inst : std::as_const(runs_))
            if (inst->isActive()) target = inst;
    if (target) target->stop();
}

void MainWindow::stopAll() {
    for (RunInstance *inst : std::as_const(runs_)) inst->stop();
}

void MainWindow::onRunState(RunInstance *inst, DebugSession::State s) {
    if (s == DebugSession::State::Idle && inst->fieldsSet) {
        inst->fieldsSet = false;
        // The fields are read-only while their configuration runs. If they
        // changed anyway, put them back -- but only while they still show
        // this run's configuration; another's are not this run's to touch.
        if (selectedKey() == inst->key()) {
            const auto check = [this, inst](QLineEdit *f, const QString &was, const char *name) {
                if (f->text() == was) return;
                appendRun(inst,
                          tr("[pybenchide] %1 changed during the run (\"%2\" became \"%3\"); "
                             "put back\n")
                              .arg(QLatin1String(name), was, f->text()),
                          true);
                f->setText(was);
            };
            check(pythonEdit_, inst->startPython, "Python");
            check(argsEdit_, inst->startArgs, "Args");
            saveSettings();
        }
    }
    updateRunTab(inst);
    if (inst == current_) {
        applyToolIcons();
        refreshProcessBox();
    }
    updateStateLabel();
    updateActions();
    updateTitle();
}

void MainWindow::updateStateLabel() {
    static const char *names[] = {"Idle", "Starting", "Running", "Paused"};
    const RunInstance *cur = current_;
    QString t = tr(names[static_cast<int>(cur ? cur->state() : DebugSession::State::Idle)]);
    if (cur) t = QStringLiteral("%1: %2").arg(cur->title(), t);
    const int others = activeRunCount() - (cur && cur->isActive() ? 1 : 0);
    if (others > 0) t += tr(" (+%1 running)").arg(others);
    stateLabel_->setText(t);
}

void MainWindow::onStopped(RunInstance *inst, DebugSession *d, const QString &reason,
                           const QString &description,
                           const QVector<DebugSession::StackFrame> &frames) {
    if (reason == QLatin1String("breakpoint") && !frames.isEmpty())
        removeIfOnce(frames.first().path, frames.first().line - 1);
    QString msg = tr("Paused: %1").arg(reason);
    if (!description.isEmpty() && description != reason) msg += " - " + description;
    if (d->isChild()) msg = QStringLiteral("%1: %2").arg(d->label(), msg);
    if (reason == "exception") appendRun(inst, msg + "\n", true);
    updateRunTab(inst);
    // Within a run, the same rule as between runs below: the process that
    // pauses takes the panes unless the one they show is paused too. Then it
    // waits in the process box.
    // A process being stepped counts as paused here: it is about to stop
    // again, and the user is following it.
    DebugSession *shown = inst->activeSession();
    if (shown && shown != d &&
        (shown->state() == DebugSession::State::Stopped || shown->isStepping())) {
        statusBar()->showMessage(tr("%1 paused too: %2").arg(inst->title(), msg), 8000);
        if (inst == current_) refreshProcessBox();
        updateStateLabel();
        updateActions();
        return;
    }
    inst->setFocus(d);
    inst->frames = frames;
    inst->selectedFrame = 0;
    // A run that pauses takes the panes, as in PyCharm, unless the one
    // selected now is paused too: that one is being looked at, so this one
    // only says so.
    const bool keepCurrent = current_ && current_ != inst && current_->activeSession() &&
                             current_->activeSession()->state() == DebugSession::State::Stopped;
    if (keepCurrent) {
        statusBar()->showMessage(tr("%1 paused too: %2").arg(inst->title(), msg), 8000);
        updateStateLabel();
        return;
    }
    if (inst != current_) {
        selectRun(inst);  // shows its frames
    } else {
        clearExecution();
        clearPausedViews();
        showPaused(inst);
        refreshProcessBox();
        updateActions();
    }
    statusBar()->showMessage(runs_.size() > 1 ? QStringLiteral("%1: %2").arg(inst->title(), msg)
                                              : msg);
    raise();
    activateWindow();
}

void MainWindow::showPaused(RunInstance *inst) {
    const auto &frames = inst->frames;
    frames_ = frames;
    {
        const QSignalBlocker block(stack_);
        stack_->clear();
        for (int i = 0; i < frames.size(); ++i) {
            const auto &f = frames[i];
            const QString where = f.path.isEmpty()
                                      ? tr("(no source)")
                                      : QStringLiteral("%1:%2").arg(QFileInfo(f.path).fileName())
                                            .arg(f.line);
            auto *item = new QListWidgetItem(QStringLiteral("%1    %2").arg(f.name, where), stack_);
            item->setData(kFrameRole, f.id);
            // Library frames greyed, as PyCharm does, so the user's own stand
            // out in a deep stack.
            if (f.path.isEmpty() || isLibraryPath(f.path)) {
                item->setForeground(stack_->palette().color(QPalette::Disabled, QPalette::Text));
                item->setData(kLibraryRole, true);
            }
            item->setToolTip(f.path);
        }
    }
    if (frames.isEmpty()) return;
    const int row = std::clamp(inst->selectedFrame, 0, int(frames.size()) - 1);
    {
        const QSignalBlocker block(stack_);
        stack_->setCurrentRow(row);  // blocked: selectFrame below, once
    }
    selectFrame(row);
}

void MainWindow::onResumed(RunInstance *inst, DebugSession *d) {
    updateRunTab(inst);
    if (d != inst->activeSession()) {
        // Another process of the run went on; the panes show something else.
        if (inst == current_) refreshProcessBox();
        return;
    }
    inst->frames.clear();
    if (inst == current_) {
        clearExecution();
        clearPausedViews();
        statusBar()->clearMessage();
        refreshProcessBox();
    }
    // A step resumes too, but the panes stay with this process until it
    // stops again, however long that takes. After Continue, another paused
    // process of the run takes them at once.
    if (d->isStepping()) return;
    DebugSession *next = inst->pausedProcess();
    if (next && next != d) focusProcess(inst, next);
}

void MainWindow::focusProcess(RunInstance *inst, DebugSession *d) {
    inst->setFocus(d);
    inst->frames = d->lastFrames();
    inst->selectedFrame = 0;
    if (inst == current_) {
        clearExecution();
        clearPausedViews();
        if (!inst->frames.isEmpty()) showPaused(inst);
        refreshProcessBox();
        updateStateLabel();
        updateActions();
    }
}

void MainWindow::onProcessRemoved(RunInstance *inst, bool wasFocus) {
    if (wasFocus) {
        // The process the panes showed has gone (a worker that finished, or
        // was ended while paused). Another paused one takes them, else they
        // are left empty with the focus back on the root.
        inst->frames.clear();
        if (inst == current_) {
            clearExecution();
            clearPausedViews();
        }
        if (DebugSession *next = inst->pausedProcess()) {
            focusProcess(inst, next);
            return;
        }
    }
    if (inst == current_) {
        refreshProcessBox();
        updateActions();
    }
    updateRunTab(inst);
}

void MainWindow::refreshProcessBox() {
    const QSignalBlocker block(processBox_);
    processBox_->clear();
    const QList<DebugSession *> procs =
        current_ ? current_->processes() : QList<DebugSession *>();
    if (procs.size() <= 1) {
        processBox_->hide();
        return;
    }
    DebugSession *shown = current_->activeSession();
    for (DebugSession *d : procs) {
        QString state;
        switch (d->state()) {
        case DebugSession::State::Stopped: state = tr("paused"); break;
        case DebugSession::State::Running: state = tr("running"); break;
        case DebugSession::State::Starting: state = tr("starting"); break;
        case DebugSession::State::Idle: state = tr("ended"); break;
        }
        QString name = d->label();
        if (!d->isChild() && d->debuggeePid() > 0)
            name = tr("%1 (pid %2)").arg(name).arg(d->debuggeePid());
        processBox_->addItem(QStringLiteral("%1 - %2").arg(name, state),
                             QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(d)));
        if (d->state() == DebugSession::State::Stopped)
            processBox_->setItemIcon(processBox_->count() - 1,
                                     toolicons::icon(toolicons::Kind::Pause, dark_));
        if (d == shown) processBox_->setCurrentIndex(processBox_->count() - 1);
    }
    processBox_->show();
}

void MainWindow::onTerminated(RunInstance *inst, int exitCode, bool killed) {
    inst->frames.clear();
    if (inst == current_) {
        clearExecution();
        clearPausedViews();
    }
    // Unverified dots go back to plain ones once no debugger is left to say.
    if (liveDebugSessions().isEmpty()) resetBreakpointKinds();
    inst->setFocus(nullptr);
    if (inst == current_) refreshProcessBox();
    if (inst->closing) {
        removeRun(inst);
        return;
    }
    // A killed run's "exit code" is the signal number, not the script's
    // answer; printing it as one read like the script had failed.
    QString msg = killed ? tr("stopped (killed by pybenchide)")
                         : tr("exited with code %1").arg(exitCode);
    if (const DebugSession *d = inst->debugSession(); d && d->isRemote()) {
        using End = DebugSession::RemoteEnd;
        switch (d->remoteEnd()) {
        case End::Detached: msg = tr("disconnected; the program goes on"); break;
        case End::ProgramEnded: msg = tr("the program ended"); break;
        case End::Lost: msg = tr("the connection was lost"); break;
        case End::None: msg = tr("not attached"); break;
        }
    }
    appendRun(inst, QStringLiteral("--- %1\n").arg(msg), !killed && exitCode != 0);
    // The selected run failed: its traceback is worth seeing even with a
    // terminal in front. One that ran in a terminal has it there.
    if (!killed && exitCode != 0 && inst == current_ && !inst->terminal)
        panel_->setCurrentWidget(inst->box);
    const QString status = msg.left(1).toUpper() + msg.mid(1);
    statusBar()->showMessage(runs_.size() > 1 ? QStringLiteral("%1: %2").arg(inst->title(), msg)
                                              : status,
                             8000);
    updateRunTab(inst);
}

void MainWindow::clearExecution() {
    syncingMarkers_ = true;
    for (const Decoration &d : decorations_) {
        if (!d.editor) continue;
        if (d.markerId) d.editor->removeLineMarker(d.markerId);
        if (d.highlightId) d.editor->removeRowHighlight(d.highlightId);
    }
    syncingMarkers_ = false;
    decorations_.clear();
}

void MainWindow::clearPausedViews() {
    ++varsGen_;
    ++watchGen_;
    ++evalGen_;
    // The result's children came from references that end with the pause.
    if (evalDialog_) evalDialog_->resultTree()->clear();
    frames_.clear();
    currentFrameId_ = 0;
    {
        const QSignalBlocker block(stack_);
        stack_->clear();
    }
    vars_->clear();
    const QSignalBlocker block(watch_);
    for (int i = 0; i < watch_->topLevelItemCount(); ++i) {
        QTreeWidgetItem *it = watch_->topLevelItem(i);
        qDeleteAll(it->takeChildren());
        it->setText(1, QString());
        it->setText(2, QString());
    }
}

void MainWindow::runRepl(RunInstance *inst) {
    const QString expr = inst->repl->text().trimmed();
    if (expr.isEmpty()) return;
    inst->repl->clear();
    appendRun(inst, QStringLiteral(">>> %1\n").arg(expr), false);
    DebugSession *d = inst->activeSession();
    if (!d || d->state() != DebugSession::State::Stopped) {
        appendRun(inst, tr("not paused\n"), true);
        return;
    }
    // The frame selected in the call stack, when this run is the one shown;
    // its top frame otherwise.
    const int frame = inst == current_ ? currentFrameId_
                                       : (inst->frames.isEmpty() ? 0 : inst->frames.first().id);
    QPointer<RunInstance> guard(inst);
    d->evaluate(expr, frame, "repl", [this, guard](DebugSession::EvalResult r) {
        if (guard && !r.result.isEmpty()) appendRun(guard, r.result + "\n", !r.ok);
    });
}

// --- appearance --------------------------------------------------------------
