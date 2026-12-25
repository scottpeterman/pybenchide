// src/settingsdialog.cpp
#include "settingsdialog.h"

#include "filetypespage.h"
#include "interpreterpicker.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include "project.h"

namespace {

const char *kDefaultFamily = QT_TRANSLATE_NOOP("SettingsDialog", "System default");

QLabel *hint(const QString &text, QWidget *parent) {
    auto *l = new QLabel(text, parent);
    l->setWordWrap(true);
    QFont f = l->font();
    f.setPointSizeF(f.pointSizeF() * 0.92);
    l->setFont(f);
    l->setForegroundRole(QPalette::PlaceholderText);
    return l;
}

QLabel *statusLabel(QWidget *parent, const char *name) {
    auto *l = new QLabel(parent);
    l->setObjectName(QString::fromLatin1(name));
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->setWordWrap(true);
    return l;
}

QString familyOf(const QComboBox *c) {
    const QString t = c->currentText().trimmed();
    if (t.isEmpty() || t == SettingsDialog::tr(kDefaultFamily)) return QString();
    return t;
}

// Where Browse starts: the field's own folder when it names one that exists.
QString startDir(const QString &field, const QString &fallback) {
    QString f = field.trimmed();
    if (f.startsWith(QLatin1String("~/"))) f = QDir::homePath() + f.mid(1);
    if (!f.isEmpty()) {
        const QFileInfo fi(f);
        if (fi.isAbsolute() && fi.dir().exists()) return fi.absolutePath();
    }
    return fallback.isEmpty() ? QDir::homePath() : fallback;
}

}  // namespace

SettingsDialog::SettingsDialog(const Global &g, const ProjectPart &p, QWidget *parent)
    : QDialog(parent), initialGlobal_(g), initialProject_(p) {
    setObjectName("settingsDialog");
    setWindowTitle(tr("Settings"));

    browse_ = [this](const QString &title, const QString &start) {
        // Not resolved: a venv's bin/python is a link to the base interpreter,
        // and following it would pick the base, without the venv's packages.
        return QFileDialog::getOpenFileName(this, title, start, QString(), nullptr,
                                            QFileDialog::DontResolveSymlinks);
    };

    toolsProbe_ = new InterpreterProbe(this);
    noProjectProbe_ = new InterpreterProbe(this);
    projectProbe_ = new InterpreterProbe(this);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName("settingsTabs");
    tabs_->addTab(buildGlobal(g), tr("Global"));
    tabs_->addTab(buildProject(p), tr("Project"));
    fileTypes_ = new FileTypesPage(g.values.fileOpeners, g.values.fileTypes, g.languages, g.plugins, this);
    fileTypes_->setBrowseHandler([this] {
#if defined(Q_OS_MACOS)
        const QString start = QStringLiteral("/Applications");
#elif defined(Q_OS_WIN)
        const QString start = qEnvironmentVariable("ProgramFiles");
#else
        const QString start = QStringLiteral("/usr/bin");
#endif
        return browse_(tr("Choose Program"), start);
    });
    tabs_->addTab(fileTypes_, tr("File Types"));

    error_ = new QLabel(this);
    error_->setObjectName("settingsError");
    error_->setWordWrap(true);
    error_->setStyleSheet(QStringLiteral("color: #c0392b;"));
    error_->hide();

    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (apply()) accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            [this] { apply(); });

    auto *col = new QVBoxLayout(this);
    col->addWidget(tabs_, 1);
    col->addWidget(error_);
    col->addWidget(buttons);
    resize(640, 600);

    checkAll();
}

QWidget *SettingsDialog::buildGlobal(const Global &g) {
    auto *page = new QWidget(this);
    auto *col = new QVBoxLayout(page);

    // --- Python ---------------------------------------------------------------
    auto *py = new QGroupBox(tr("Python"), page);
    auto *pyForm = new QFormLayout(py);
    pyForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    tools_ = new QLineEdit(g.values.toolsPython, py);
    tools_->setObjectName("settingsToolsPython");
    tools_->setPlaceholderText(tr("Not set: each project's interpreter runs them"));
    toolsBrowse_ = new QPushButton(tr("Browse..."), py);
    toolsBrowse_->setObjectName("settingsToolsBrowse");
    auto *toolsRow = new QHBoxLayout;
    toolsRow->addWidget(tools_, 1);
    toolsRow->addWidget(toolsBrowse_);
    const QString root = initialProject_.open ? initialProject_.root : QString();
    auto *toolsPick = new InterpreterPicker(tools_, [root] { return root; }, py);
    toolsPick->setObjectName("settingsToolsPicker");
    toolsRow->addWidget(toolsPick);
    toolsStatus_ = statusLabel(py, "settingsToolsStatus");
    auto *toolsBox = new QVBoxLayout;
    toolsBox->addLayout(toolsRow);
    toolsBox->addWidget(toolsStatus_);
    toolsBox->addWidget(hint(tr("Runs debugpy, jedi-language-server and ruff, so none has to be "
                                "installed in a project's venv. Scripts still run under the "
                                "project's interpreter."),
                             py));
    pyForm->addRow(tr("Tools interpreter:"), toolsBox);

    noProject_ = new QLineEdit(g.noProjectPython, py);
    noProject_->setObjectName("settingsNoProjectPython");
    noProject_->setPlaceholderText(g.defaultPython);
    auto *noProjectBrowse = new QPushButton(tr("Browse..."), py);
    noProjectBrowse->setObjectName("settingsNoProjectBrowse");
    auto *npRow = new QHBoxLayout;
    npRow->addWidget(noProject_, 1);
    npRow->addWidget(noProjectBrowse);
    auto *npPick = new InterpreterPicker(noProject_, [] { return QString(); }, py);
    npPick->setObjectName("settingsNoProjectPicker");
    npRow->addWidget(npPick);
    noProjectStatus_ = statusLabel(py, "settingsNoProjectStatus");
    auto *npBox = new QVBoxLayout;
    npBox->addLayout(npRow);
    npBox->addWidget(noProjectStatus_);
    npBox->addWidget(hint(tr("Runs loose files, opened with no project. The toolbar's Python "
                             "box shows it then."),
                          py));
    pyForm->addRow(tr("Without a project:"), npBox);
    col->addWidget(py);

    connect(toolsBrowse_, &QPushButton::clicked, this, [this] {
        browseInto(tools_, tr("Tools interpreter"), QString());
    });
    connect(noProjectBrowse, &QPushButton::clicked, this, [this] {
        browseInto(noProject_, tr("Interpreter without a project"), QString());
    });
    connect(tools_, &QLineEdit::editingFinished, this, [this] { checkAll(); });
    connect(noProject_, &QLineEdit::editingFinished, this,
            [this] { check(noProjectProbe_, noProject_, noProjectStatus_, false); });

    // --- Look -----------------------------------------------------------------
    auto *look = new QGroupBox(tr("Appearance and fonts"), page);
    auto *lookForm = new QFormLayout(look);
    appearance_ = new QComboBox(look);
    appearance_->setObjectName("settingsAppearance");
    appearance_->addItem(tr("System"), static_cast<int>(appearance::Mode::System));
    appearance_->addItem(tr("Light"), static_cast<int>(appearance::Mode::Light));
    appearance_->addItem(tr("Dark"), static_cast<int>(appearance::Mode::Dark));
    appearance_->setCurrentIndex(appearance_->findData(static_cast<int>(g.appearance)));
    lookForm->addRow(tr("Appearance:"), appearance_);

    const auto addFont = [&](const QString &label, const AppSettings::FontSpec &spec,
                             QComboBox **family, QDoubleSpinBox **size, const char *name) {
        fontRow(look, spec, family, size);
        (*family)->setObjectName(QStringLiteral("settingsFont_%1").arg(QLatin1String(name)));
        (*size)->setObjectName(QStringLiteral("settingsSize_%1").arg(QLatin1String(name)));
        auto *row = new QHBoxLayout;
        row->addWidget(*family, 1);
        row->addWidget(*size);
        lookForm->addRow(label, row);
    };
    addFont(tr("Interface font:"), g.values.ui, &uiFamily_, &uiSize_, "ui");
    addFont(tr("Editor font:"), g.values.editor, &editorFamily_, &editorSize_, "editor");
    addFont(tr("Terminal font:"), g.values.terminal, &termFamily_, &termSize_, "terminal");
    lookForm->addRow(QString(), hint(tr("The terminal font is also the Messages, Debugger "
                                        "log and REPL line's. System default and a size of "
                                        "Default follow the platform."),
                                     look));
    col->addWidget(look);

    // --- Startup --------------------------------------------------------------
    auto *start = new QGroupBox(tr("Startup"), page);
    auto *startCol = new QVBoxLayout(start);
    splash_ = new QCheckBox(tr("Show the splash at startup"), start);
    splash_->setObjectName("settingsSplash");
    splash_->setChecked(g.values.splash);
    startCol->addWidget(splash_);
    col->addWidget(start);

    // --- The file -------------------------------------------------------------
    auto *fileRow = new QHBoxLayout;
    fileRow->addWidget(hint(QDir::toNativeSeparators(g.settingsPath), page), 1);
    auto *openFile = new QPushButton(tr("Open settings.json"), page);
    openFile->setObjectName("settingsOpenFile");
    connect(openFile, &QPushButton::clicked, this, [this] {
        emit openSettingsFileRequested();
        reject();
    });
    fileRow->addWidget(openFile);
    col->addLayout(fileRow);
    col->addStretch(1);
    return page;
}

QWidget *SettingsDialog::buildProject(const ProjectPart &p) {
    auto *page = new QWidget(this);
    auto *col = new QVBoxLayout(page);

    if (!p.open) {
        auto *none = new QLabel(tr("No project is open.\n\nOpen a folder as a project (File > "
                                   "Open Folder...) to set its interpreter and what the tree "
                                   "and Find in Files leave out."),
                                page);
        none->setObjectName("settingsNoProject");
        none->setWordWrap(true);
        none->setAlignment(Qt::AlignCenter);
        col->addStretch(1);
        col->addWidget(none);
        col->addStretch(2);
        return page;
    }

    auto *title = new QLabel(QStringLiteral("<b>%1</b>").arg(p.name.toHtmlEscaped()), page);
    col->addWidget(title);
    col->addWidget(hint(QDir::toNativeSeparators(p.root), page));

    auto *py = new QGroupBox(tr("Python"), page);
    auto *pyForm = new QFormLayout(py);
    pyForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    projectPy_ = new QLineEdit(p.interpreter, py);
    projectPy_->setObjectName("settingsProjectPython");
    projectPy_->setPlaceholderText(p.detected.isEmpty() ? initialGlobal_.defaultPython
                                                        : QDir::toNativeSeparators(p.detected));
    projectBrowse_ = new QPushButton(tr("Browse..."), py);
    projectBrowse_->setObjectName("settingsProjectBrowse");
    auto *row = new QHBoxLayout;
    row->addWidget(projectPy_, 1);
    row->addWidget(projectBrowse_);
    auto *projPick = new InterpreterPicker(projectPy_, [root = p.root] { return root; }, py);
    projPick->setObjectName("settingsProjectPicker");
    row->addWidget(projPick);
    projectStatus_ = statusLabel(py, "settingsProjectStatus");
    auto *box = new QVBoxLayout;
    box->addLayout(row);
    box->addWidget(projectStatus_);
    box->addWidget(hint(p.detected.isEmpty()
                            ? tr("Runs the project's scripts. Empty: %1, or a .venv/ or venv/ "
                                 "made in the project later.")
                                  .arg(initialGlobal_.defaultPython)
                            : tr("Runs the project's scripts. Empty: the project's own venv, "
                                 "shown greyed."),
                        py));
    pyForm->addRow(tr("Interpreter:"), box);
    col->addWidget(py);

    connect(projectBrowse_, &QPushButton::clicked, this, [this] {
        // A venv in the project is the likely pick: start inside it.
        QString start = initialProject_.root;
        for (const char *v : {".venv", "venv"}) {
#ifdef Q_OS_WIN
            const QString bin = initialProject_.root + "/" + v + "/Scripts";
#else
            const QString bin = initialProject_.root + "/" + v + "/bin";
#endif
            if (QFileInfo(bin).isDir()) {
                start = bin;
                break;
            }
        }
        browseInto(projectPy_, tr("Project interpreter"), start);
    });
    connect(projectPy_, &QLineEdit::editingFinished, this,
            [this] { check(projectProbe_, projectPy_, projectStatus_, false); });

    auto *ex = new QGroupBox(tr("Left out of the tree and Find in Files"), page);
    auto *exCol = new QVBoxLayout(ex);
    exclude_ = new QPlainTextEdit(ex);
    exclude_->setObjectName("settingsExclude");
    exclude_->setPlainText(p.exclude.join('\n'));
    exclude_->setTabChangesFocus(true);
    exclude_->setMinimumHeight(140);
    exCol->addWidget(exclude_);
    auto *exRow = new QHBoxLayout;
    exRow->addWidget(hint(tr("One name or wildcard per line, matched against each file and "
                             "folder name: .git, *.pyc. Folders holding a pyvenv.cfg are left "
                             "out of Find in Files whatever they are called."),
                          ex),
                     1);
    auto *defaults = new QPushButton(tr("Restore Defaults"), ex);
    defaults->setObjectName("settingsExcludeDefaults");
    connect(defaults, &QPushButton::clicked, this,
            [this] { exclude_->setPlainText(Project::defaultExcludes().join('\n')); });
    exRow->addWidget(defaults, 0, Qt::AlignTop);
    exCol->addLayout(exRow);
    col->addWidget(ex, 1);

    col->addWidget(hint(tr("Saved in %1").arg(QDir::toNativeSeparators(p.projectFile)), page));
    return page;
}

void SettingsDialog::fontRow(QWidget *parent, const AppSettings::FontSpec &spec,
                             QComboBox **family, QDoubleSpinBox **size) {
    auto *c = new QComboBox(parent);
    c->setEditable(true);
    c->setInsertPolicy(QComboBox::NoInsert);
    c->addItem(tr(kDefaultFamily));
    c->addItems(QFontDatabase::families());
    if (spec.family.isEmpty()) {
        c->setCurrentIndex(0);
    } else {
        const int i = c->findText(spec.family, Qt::MatchFixedString);
        if (i >= 0) c->setCurrentIndex(i);
        else c->setEditText(spec.family);  // not installed here; kept as written
    }
    auto *s = new QDoubleSpinBox(parent);
    s->setRange(0, 72);
    s->setDecimals(1);
    s->setSingleStep(0.5);
    s->setSuffix(tr(" pt"));
    s->setSpecialValueText(tr("Default"));
    s->setValue(spec.size);
    *family = c;
    *size = s;
}

void SettingsDialog::browseInto(QLineEdit *field, const QString &title, const QString &fallbackDir) {
    const QString picked = browse_(title, startDir(field->text(), fallbackDir));
    if (picked.isEmpty()) return;
    field->setText(QDir::toNativeSeparators(picked));
    emit field->editingFinished();
}

bool SettingsDialog::toolsSet() const { return !tools_->text().trimmed().isEmpty(); }

void SettingsDialog::checkAll() {
    check(toolsProbe_, tools_, toolsStatus_, true);
    check(noProjectProbe_, noProject_, noProjectStatus_, false);
    if (projectPy_) check(projectProbe_, projectPy_, projectStatus_, false);
}

void SettingsDialog::check(InterpreterProbe *probe, QLineEdit *field, QLabel *status,
                           bool isTools) {
    QString what = field->text().trimmed();
    QString note;
    if (isTools && what.isEmpty()) {
        probe->cancel();
        status->setText(tr("Not set"));
        return;
    }
    if (what.isEmpty()) {
        // What an empty field runs.
        if (field == projectPy_ && !initialProject_.detected.isEmpty()) {
            what = initialProject_.detected;
            note = tr(" (the project's venv)");
        } else {
            what = initialGlobal_.defaultPython;
            note = tr(" (%1)").arg(what);
        }
    }
    // An interpreter that runs the tools itself has to have them.
    const bool needTools = isTools || !toolsSet();
    status->setText(tr("Checking..."));
    probe->disconnect(this);
    connect(probe, &InterpreterProbe::finished, this,
            [status, needTools, note](const InterpreterProbe::Info &info) {
                status->setText(InterpreterProbe::describe(info, needTools) + note);
            });
    probe->probe(what, field == projectPy_ ? initialProject_.root : QString());
}

bool SettingsDialog::isChecking() const {
    return toolsProbe_->isRunning() || noProjectProbe_->isRunning() || projectProbe_->isRunning();
}

SettingsDialog::Global SettingsDialog::global() const {
    Global g = initialGlobal_;
    g.values.toolsPython = tools_->text().trimmed();
    g.values.ui = {familyOf(uiFamily_), uiSize_->value()};
    g.values.editor = {familyOf(editorFamily_), editorSize_->value()};
    g.values.terminal = {familyOf(termFamily_), termSize_->value()};
    g.values.splash = splash_->isChecked();
    g.values.fileOpeners = fileTypes_->openers();
    g.values.fileTypes = fileTypes_->types();
    g.appearance = static_cast<appearance::Mode>(appearance_->currentData().toInt());
    g.noProjectPython = noProject_->text().trimmed();
    return g;
}

SettingsDialog::ProjectPart SettingsDialog::project() const {
    ProjectPart p = initialProject_;
    if (!p.open) return p;
    p.interpreter = projectPy_->text().trimmed();
    QStringList ex;
    for (const QString &line : exclude_->toPlainText().split('\n')) {
        const QString t = line.trimmed();
        if (!t.isEmpty() && !ex.contains(t)) ex << t;
    }
    p.exclude = ex;
    return p;
}

bool SettingsDialog::apply() {
    QString err;
    err = fileTypes_->problem();
    const bool ok = err.isEmpty() && (apply_ ? apply_(&err) : true);
    if (ok) fileTypes_->setClean();
    error_->setText(err);
    error_->setVisible(!ok && !err.isEmpty());
    return ok;
}
