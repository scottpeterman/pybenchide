// src/newprojectdialog.cpp
#include "newprojectdialog.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTimer>
#include <QVBoxLayout>

#include "interpreterpicker.h"
#include "interpreterprobe.h"
#include "messagecolors.h"

using namespace projectsetup;

NewProjectDialog::NewProjectDialog(Mode mode, const QString &folder, QWidget *parent)
    : QDialog(parent), mode_(mode) {
    setObjectName("newProjectDialog");
    const bool create = mode == Mode::NewProject;
    setWindowTitle(create ? tr("New Project") : tr("Create Virtual Environment"));
    auto *outer = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    outer->addLayout(form);

    if (create) {
        auto *locRow = new QHBoxLayout;
        location_ = new QLineEdit(QDir::toNativeSeparators(folder), this);
        location_->setObjectName("npLocation");
        auto *browse = new QPushButton(tr("Browse..."), this);
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString d = QFileDialog::getExistingDirectory(this, tr("Location"),
                                                                location_->text());
            if (!d.isEmpty()) location_->setText(QDir::toNativeSeparators(d));
        });
        locRow->addWidget(location_, 1);
        locRow->addWidget(browse);
        // A row holding a layout gets no buddy, so the & would show: the
        // label is made here, pointed at the field.
        auto *locLabel = new QLabel(tr("&Location:"), this);
        locLabel->setBuddy(location_);
        form->addRow(locLabel, locRow);
        name_ = new QLineEdit(this);
        name_->setObjectName("npName");
        // The first free "untitled", "untitled1", ...
        QString n = QStringLiteral("untitled");
        for (int i = 1; QFileInfo::exists(QDir(folder).filePath(n)); ++i)
            n = QStringLiteral("untitled%1").arg(i);
        name_->setText(n);
        form->addRow(tr("&Name:"), name_);
    } else {
        venvRoot_ = folder;
        auto *where = new QLabel(QDir::toNativeSeparators(folder), this);
        where->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(tr("Project:"), where);
    }

    auto *interpRow = new QHBoxLayout;
    interp_ = new QLineEdit(this);
    interp_->setObjectName("npInterpreter");
    interp_->setPlaceholderText(defaultPython());
    picker_ = new InterpreterPicker(interp_, [this] { return projectFolder(); }, this);
    interpRow->addWidget(interp_, 1);
    interpRow->addWidget(picker_);
    auto *interpLabel = new QLabel(tr("Base &interpreter:"), this);
    interpLabel->setBuddy(interp_);
    form->addRow(interpLabel, interpRow);
    interpInfo_ = new QLabel(this);
    interpInfo_->setObjectName("npInterpreterInfo");
    form->addRow(QString(), interpInfo_);
    probe_ = new InterpreterProbe(this);
    connect(probe_, &InterpreterProbe::finished, this, [this](const InterpreterProbe::Info &i) {
        interpInfo_->setText(InterpreterProbe::describe(i, false));
    });
    auto *probeTimer = new QTimer(this);
    probeTimer->setSingleShot(true);
    probeTimer->setInterval(300);
    connect(probeTimer, &QTimer::timeout, this, [this] {
        const QString t = interp_->text().trimmed();
        probe_->probe(t.isEmpty() ? defaultPython() : t);
    });
    connect(interp_, &QLineEdit::textChanged, probeTimer, qOverload<>(&QTimer::start));

    auto *env = new QGroupBox(tr("Environment"), this);
    auto *envLayout = new QVBoxLayout(env);
    auto *venvRow = new QHBoxLayout;
    newVenv_ = new QRadioButton(tr("A new &venv in the project, named"), env);
    newVenv_->setObjectName("npNewVenv");
    newVenv_->setChecked(true);
    venvName_ = new QLineEdit(QStringLiteral("venv"), env);
    venvName_->setObjectName("npVenvName");
    venvName_->setMaximumWidth(140);
    venvRow->addWidget(newVenv_);
    venvRow->addWidget(venvName_);
    venvRow->addStretch(1);
    envLayout->addLayout(venvRow);
    asIs_ = new QRadioButton(tr("This interpreter &as it is"), env);
    asIs_->setObjectName("npAsIs");
    envLayout->addWidget(asIs_);
    asIs_->setVisible(create);
    auto *group = new QButtonGroup(this);
    group->addButton(newVenv_);
    group->addButton(asIs_);
    uv_ = new QCheckBox(tr("Use &uv instead of venv and pip"), env);
    uv_->setObjectName("npUv");
    uv_->setVisible(!findOnPath(QStringLiteral("uv")).isEmpty());
    envLayout->addWidget(uv_);
    reqs_ = new QCheckBox(tr("Install &requirements.txt"), env);
    reqs_->setObjectName("npRequirements");
    reqs_->setChecked(true);
    envLayout->addWidget(reqs_);
    proj_ = new QCheckBox(tr("Install the &project from pyproject.toml (pip install -e .)"), env);
    proj_->setObjectName("npInstallProject");
    envLayout->addWidget(proj_);
    outer->addWidget(env);

    git_ = new QCheckBox(tr("&git init, with a Python .gitignore"), this);
    git_->setObjectName("npGit");
    git_->setChecked(!findOnPath(QStringLiteral("git")).isEmpty());
    git_->setVisible(create && !findOnPath(QStringLiteral("git")).isEmpty());
    outer->addWidget(git_);
    main_ = new QCheckBox(tr("&main.py, as the first run configuration"), this);
    main_->setObjectName("npMain");
    main_->setChecked(true);
    main_->setVisible(create);
    outer->addWidget(main_);

    note_ = new QLabel(this);
    note_->setObjectName("npNote");
    note_->setWordWrap(true);
    outer->addWidget(note_);
    error_ = new QLabel(this);
    error_->setObjectName("npError");
    error_->setStyleSheet(messagecolors::errorStyle(palette()));
    error_->setWordWrap(true);
    outer->addWidget(error_);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    ok_ = buttons->addButton(create ? tr("&Create") : tr("&Create venv"),
                             QDialogButtonBox::AcceptRole);
    ok_->setObjectName("npCreate");
    ok_->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(buttons);

    for (QLineEdit *e : {location_, name_, venvName_, interp_})
        if (e) connect(e, &QLineEdit::textChanged, this, &NewProjectDialog::update);
    for (QAbstractButton *b : std::initializer_list<QAbstractButton *>{newVenv_, asIs_, uv_})
        connect(b, &QAbstractButton::toggled, this, &NewProjectDialog::update);
    setMinimumWidth(560);
    update();
    probeTimer->start(0);
}

NewProjectDialog::~NewProjectDialog() = default;

QString NewProjectDialog::projectFolder() const {
    if (mode_ == Mode::CreateVenv) return venvRoot_;
    const QString loc = QDir::fromNativeSeparators(location_->text().trimmed());
    const QString n = name_->text().trimmed();
    if (loc.isEmpty() || n.isEmpty()) return {};
    return QDir::cleanPath(QDir(loc).absoluteFilePath(n));
}

Options NewProjectDialog::options() const {
    // isVisibleTo(this), not isVisible(): what the dialog offers, whether or
    // not it is on screen (tests answer it unshown).
    Options o;
    o.folder = projectFolder();
    o.baseInterpreter = interp_->text().trimmed();
    o.createVenv = newVenv_->isChecked();
    o.venvName = venvName_->text().trimmed();
    o.useUv = uv_->isVisibleTo(this) && uv_->isChecked();
    o.installRequirements = reqs_->isVisibleTo(this) && reqs_->isChecked();
    o.installProject = proj_->isVisibleTo(this) && proj_->isChecked();
    o.gitInit = git_->isVisibleTo(this) && git_->isChecked();
    o.mainPy = main_->isVisibleTo(this) && main_->isChecked();
    return o;
}

void NewProjectDialog::update() {
    const QString folder = projectFolder();
    const QDir d(folder);
    const bool exists = !folder.isEmpty() && QFileInfo(folder).isDir();
    const bool venv = newVenv_->isChecked();
    venvName_->setEnabled(venv);

    // What the folder has decides what is offered.
    const bool hasReqs = exists && QFileInfo::exists(d.filePath("requirements.txt"));
    const bool hasPyproject = exists && QFileInfo::exists(d.filePath("pyproject.toml"));
    reqs_->setVisible(hasReqs);
    proj_->setVisible(hasPyproject);
    if (mode_ == Mode::NewProject) {
        const bool hasGit = exists && QFileInfo::exists(d.filePath(".git"));
        git_->setText(hasGit ? tr("Add a Python .gitignore (the folder is a git repository)")
                             : tr("&git init, with a Python .gitignore"));
        const bool hasMain = exists && QFileInfo::exists(d.filePath("main.py"));
        main_->setText(hasMain ? tr("Make the existing main.py the first run configuration")
                               : tr("&main.py, as the first run configuration"));
    }

    QString note;
    if (mode_ == Mode::NewProject && exists) {
        note = QFileInfo::exists(d.filePath(".pybenchide"))
                   ? tr("%1 is already a project. Its settings are kept.")
                   : tr("%1 exists. Its files are kept.");
        note = note.arg(QDir::toNativeSeparators(folder));
    } else if (mode_ == Mode::NewProject && !folder.isEmpty()) {
        note = tr("Creates %1").arg(QDir::toNativeSeparators(folder));
    }
    if (venv && exists && QFileInfo::exists(d.filePath(venvName_->text().trimmed())))
        note += (note.isEmpty() ? QString() : QStringLiteral(" ")) +
                tr("A %1 folder is already there; venv adds to it.")
                    .arg(venvName_->text().trimmed());
    if (!venv)
        note += (note.isEmpty() ? QString() : QStringLiteral(" ")) +
                tr("The project runs under the base interpreter; nothing is installed into it "
                   "unless checked above.");
    note_->setText(note);
    note_->setVisible(!note.isEmpty());

    QString err;
    if (mode_ == Mode::NewProject) {
        const QString loc = QDir::fromNativeSeparators(location_->text().trimmed());
        if (loc.isEmpty() || !QFileInfo(loc).isDir())
            err = tr("The location must be an existing folder.");
        else if (!isValidProjectName(name_->text()))
            err = tr("Give the project a name, without slashes.");
    }
    if (err.isEmpty() && venv && !isValidVenvName(venvName_->text().trimmed()))
        err = tr("The venv's name can have letters, digits, dots, dashes and underscores.");
    error_->setText(err);
    error_->setVisible(!err.isEmpty());
    ok_->setEnabled(err.isEmpty());
}
