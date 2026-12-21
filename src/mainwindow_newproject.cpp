// src/mainwindow_newproject.cpp
//
// MainWindow: File > New Project, File > Create Virtual Environment, the bar
// that offers a venv for a project with requirements.txt or pyproject.toml
// and none, and the Setup tab that runs python -m venv and pip (or uv) in the
// bottom panel. Phase 11 of ROADMAP.md; the work itself is in
// src/projectsetup.*, the dialog in src/newprojectdialog.*.
#include "mainwindow_p.h"

#include <QStandardPaths>

#include "interpreterpicker.h"
#include "newprojectdialog.h"
#include "projectsetup.h"

namespace {
// Where File > New Project starts: the parent of the last one made, else home.
QString newProjectParent() {
    QSettings s;
    const QString last = s.value("newProject/parent").toString();
    return !last.isEmpty() && QFileInfo(last).isDir() ? last : QDir::homePath();
}
}  // namespace

bool MainWindow::runNewProjectDialog(NewProjectDialog *dlg) {
    return npHandler_ ? npHandler_(dlg) : dlg->exec() == QDialog::Accepted;
}

void MainWindow::newProject() {
    if (isRunning()) {
        statusBar()->showMessage(tr("Stop the running programs first"), 5000);
        return;
    }
    NewProjectDialog dlg(NewProjectDialog::Mode::NewProject, newProjectParent(), this);
    if (!runNewProjectDialog(&dlg)) return;
    const projectsetup::Options o = dlg.options();
    QString err;
    if (!projectsetup::createSkeleton(o, &err) || !projectsetup::writeProject(o, &err)) {
        appendConsole(tr("[pybenchide] New Project: %1\n").arg(err), true);
        QMessageBox::warning(this, tr("New Project"), err);
        return;
    }
    QSettings().setValue("newProject/parent", QFileInfo(o.folder).absolutePath());
    if (!openProject(o.folder)) return;
    const QString main = QDir(o.folder).filePath("main.py");
    if (o.mainPy && QFileInfo::exists(main) && !editorForPath(main)) openPath(main);
    startProjectSetup(o);
}

void MainWindow::createVenv() {
    if (!project_) return;
    if (setupTerm_ && setupTerm_->running()) {
        panel_->setCurrentWidget(setupTerm_);
        return;
    }
    NewProjectDialog dlg(NewProjectDialog::Mode::CreateVenv, project_->root(), this);
    if (!runNewProjectDialog(&dlg)) return;
    startProjectSetup(dlg.options());
}

bool MainWindow::startProjectSetup(const projectsetup::Options &o) {
    const QDir d(o.folder);
    const QVector<QStringList> steps =
        projectsetup::setupSteps(o, QFileInfo::exists(d.filePath("requirements.txt")),
                                 QFileInfo::exists(d.filePath("pyproject.toml")));
    if (steps.isEmpty()) return false;
    if (setupTerm_ && setupTerm_->running()) {
        appendConsole(tr("[pybenchide] a setup is already running\n"), true);
        return false;
    }
    // The runner is written once per session, next to nothing of the
    // project's: it is the app's, not the project's.
    if (setupRunner_.isEmpty()) {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
        const QString path = QDir(dir).filePath(
            QStringLiteral("pybenchide-setup-%1.py").arg(QCoreApplication::applicationPid()));
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            appendConsole(tr("[pybenchide] cannot write %1\n").arg(path), true);
            return false;
        }
        f.write(projectsetup::runnerScript().toUtf8());
        setupRunner_ = path;
    }
    // The base interpreter runs the runner: it is the one Python that has to
    // be there, since the venv is made from it.
    const QString python = o.baseInterpreter.trimmed().isEmpty()
                               ? projectsetup::defaultPython()
                               : o.baseInterpreter.trimmed();

    auto *t = new TerminalTab(panel_);
    t->setProperty("setupTerminal", true);
    applyTerminalColors(t);
    const QString name = tr("Setup");
    int idx;
    if (setupTerm_) {
        // The last Setup tab's place, not its process.
        idx = panel_->indexOf(setupTerm_);
        const QSignalBlocker block(panel_);
        panel_->insertTab(idx, t, name);
        panel_->removeTab(idx + 1);
        setupTerm_->deleteLater();
    } else {
        idx = panel_->addTab(t, name);
    }
    setupTerm_ = t;
    panel_->setTabToolTip(idx, QDir::toNativeSeparators(o.folder));
    panel_->setCurrentIndex(idx);
    if (QDockWidget *dock = qobject_cast<QDockWidget *>(panel_->parentWidget()))
        dock->show();
    QString err;
    const QStringList env{QStringLiteral("PYBENCHIDE_SETUP_STEPS=") +
                              projectsetup::stepsJson(steps),
                          QStringLiteral("PYTHONUNBUFFERED=1")};
    if (!t->start(python, {setupRunner_}, env, o.folder, &err)) {
        panel_->setTabText(panel_->indexOf(t), tr("Setup (failed)"));
        appendConsole(tr("[pybenchide] cannot start %1: %2\n").arg(python, err), true);
        updateVenvBar();
        Q_EMIT projectSetupFinished(-1);
        return false;
    }
    const QString root = o.folder;
    connect(t, &TerminalTab::finished, this, [this, t, name, root](int code) {
        const int i = panel_->indexOf(t);
        if (i >= 0)
            panel_->setTabText(i, code == 0 ? tr("%1 (done)").arg(name)
                                            : tr("%1 (exited %2)").arg(name).arg(code));
        if (project_ && project_->root() == DebugSession::normalizePath(root)) {
            updatePythonPlaceholder();
            // Jedi has to see the new venv's packages.
            if (code == 0) restartLanguageServer();
        }
        statusBar()->showMessage(code == 0 ? tr("Project setup done")
                                           : tr("Project setup stopped: exit code %1").arg(code),
                                 6000);
        updateVenvBar();
        updateActions();
        Q_EMIT projectSetupFinished(code);
    });
    updateVenvBar();
    return true;
}

QWidget *MainWindow::venvBar() const { return venvBar_; }

bool MainWindow::projectNeedsVenv() const {
    if (!project_) return false;
    if (!project_->interpreter.trimmed().isEmpty() || !project_->detectedPython().isEmpty())
        return false;
    const QDir d(project_->root());
    return QFileInfo::exists(d.filePath("requirements.txt")) ||
           QFileInfo::exists(d.filePath("pyproject.toml"));
}

void MainWindow::updateVenvBar() {
    if (!venvBar_) return;
    const bool setupRunning = setupTerm_ && setupTerm_->running();
    const bool show = project_ && projectNeedsVenv() && !setupRunning &&
                      !venvBarDismissed_.contains(project_->root());
    if (show) {
        const QDir d(project_->root());
        const QString what = QFileInfo::exists(d.filePath("requirements.txt"))
                                 ? QStringLiteral("requirements.txt")
                                 : QStringLiteral("pyproject.toml");
        venvBarText_->setText(
            tr("This project has %1 but no virtual environment, and no interpreter is set.")
                .arg(what));
        venvBar_->setStyleSheet(dark_ ? QStringLiteral("QFrame#venvBar { background: #1f3a52; }"
                                                       " QLabel#venvBarText { color: #cfe4f7; }")
                                      : QStringLiteral("QFrame#venvBar { background: #e3f0fb; }"
                                                       " QLabel#venvBarText { color: #0d3a5c; }"));
    }
    venvBar_->setVisible(show);
    if (createVenvAct_) createVenvAct_->setEnabled(project_ != nullptr && !setupRunning);
}

void MainWindow::buildVenvBar(QWidget *central, QBoxLayout *layout) {
    venvBar_ = new QFrame(central);
    venvBar_->setObjectName("venvBar");
    auto *row = new QHBoxLayout(venvBar_);
    row->setContentsMargins(8, 4, 8, 4);
    venvBarText_ = new QLabel(venvBar_);
    venvBarText_->setObjectName("venvBarText");
    row->addWidget(venvBarText_, 1);
    auto *create = new QPushButton(tr("Create venv..."), venvBar_);
    create->setObjectName("venvBarCreate");
    connect(create, &QPushButton::clicked, this, [this] { createVenv(); });
    row->addWidget(create);
    auto *dismiss = new QPushButton(tr("Dismiss"), venvBar_);
    dismiss->setObjectName("venvBarDismiss");
    connect(dismiss, &QPushButton::clicked, this, [this] {
        if (project_) venvBarDismissed_.insert(project_->root());
        updateVenvBar();
    });
    row->addWidget(dismiss);
    venvBar_->hide();
    layout->addWidget(venvBar_);
}

InterpreterPicker *MainWindow::addInterpreterPicker(QLineEdit *field, QWidget *parent) {
    return new InterpreterPicker(
        field, [this] { return project_ ? project_->root() : QString(); }, parent);
}
