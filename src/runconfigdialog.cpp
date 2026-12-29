// src/runconfigdialog.cpp
#include "runconfigdialog.h"

#include "appsettings.h"

#include "interpreterpicker.h"
#include "envvars.h"
#include "messagecolors.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QPlainTextEdit>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>

RunConfigDialog::RunConfigDialog(const Project &project, const QString &newScript,
                                 QWidget *parent)
    : QDialog(parent), project_(project), newScript_(newScript), configs_(project.runConfigs) {
    setWindowTitle(tr("Run/Debug Configurations"));
    setObjectName("runConfigDialog");
    resize(760, 380);

    auto *left = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    auto *bar = new QHBoxLayout;
    auto *addBtn = new QPushButton(tr("Add"), left);
    addBtn->setObjectName("addRunConfig");
    copyBtn_ = new QPushButton(tr("Copy"), left);
    copyBtn_->setObjectName("copyRunConfig");
    removeBtn_ = new QPushButton(tr("Remove"), left);
    removeBtn_->setObjectName("removeRunConfig");
    bar->addWidget(addBtn);
    bar->addWidget(copyBtn_);
    bar->addWidget(removeBtn_);
    bar->addStretch(1);
    leftLayout->addLayout(bar);
    list_ = new QListWidget(left);
    list_->setObjectName("runConfigList");
    leftLayout->addWidget(list_, 1);

    form_ = new QWidget(this);
    auto *form = new QFormLayout(form_);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    const auto withBrowse = [this](QLineEdit *edit, auto fn) {
        auto *row = new QWidget(form_);
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(edit, 1);
        auto *b = new QToolButton(row);
        b->setText(QStringLiteral("..."));
        connect(b, &QToolButton::clicked, this, fn);
        h->addWidget(b);
        return row;
    };
    name_ = new QLineEdit(form_);
    name_->setObjectName("runName");
    kind_ = new QComboBox(form_);
    kind_->setObjectName("runKind");
    kind_->addItem(tr("Script"));
    kind_->addItem(tr("Module (python -m)"));
    kind_->addItem(tr("Attach to a running program"));
    script_ = new QLineEdit(form_);
    script_->setObjectName("runScript");
    script_->setPlaceholderText(tr("script, relative to the project root"));
    module_ = new QLineEdit(form_);
    module_->setObjectName("runModule");
    module_->setPlaceholderText(tr("module name: sc2, or sc2.tools.probe"));
    address_ = new QLineEdit(form_);
    address_->setObjectName("runAddress");
    address_->setPlaceholderText(tr("host:port, such as localhost:5678"));
    remote_ = new QLineEdit(form_);
    remote_->setObjectName("runRemote");
    remote_->setPlaceholderText(tr("the same folder there, such as /app; blank if the path is the same"));
    attachNote_ = new QLabel(tr("Start the program with: python -m debugpy --listen 5678 app.py\n"
                                "That port has no password. Leave it on localhost, and reach another "
                                "machine's through ssh -L 5678:localhost:5678 host"),
                             form_);
    attachNote_->setWordWrap(true);
    attachNote_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    args_ = new QLineEdit(form_);
    args_->setObjectName("runArgs");
    args_->setPlaceholderText(tr("script arguments"));
    cwd_ = new QLineEdit(form_);
    cwd_->setObjectName("runCwd");
    cwd_->setPlaceholderText(tr("project root"));
    interp_ = new QLineEdit(form_);
    interp_->setObjectName("runInterpreter");
    const QString projPython = project_.effectivePython();
    interp_->setPlaceholderText(projPython.isEmpty() ? tr("the project's interpreter")
                                                     : tr("project: %1").arg(projPython));
    form->addRow(tr("Name:"), name_);
    form->addRow(tr("Run:"), kind_);
    scriptRow_ = withBrowse(script_, [this] { browseScript(); });
    form->addRow(tr("Script:"), scriptRow_);
    form->addRow(tr("Module:"), module_);
    form->addRow(tr("Address:"), address_);
    form->addRow(tr("Parameters:"), args_);
    cwdRow_ = withBrowse(cwd_, [this] { browseCwd(); });
    form->addRow(tr("Working directory:"), cwdRow_);
    form->addRow(tr("Remote folder:"), remote_);
    form->addRow(attachNote_);
    {
        auto *row = new QWidget(form_);
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        h->addWidget(interp_, 1);
        auto *pick = new InterpreterPicker(interp_, [root = project_.root()] { return root; }, row);
        pick->setObjectName("runInterpreterPicker");
        h->addWidget(pick);
        form->addRow(tr("Interpreter:"), row);
        interpRow_ = row;
    }
    env_ = new QPlainTextEdit(form_);
    env_->setObjectName("runEnv");
    env_->setPlaceholderText(tr("KEY=VALUE, one per line"));
    env_->setTabChangesFocus(true);
    env_->setLineWrapMode(QPlainTextEdit::NoWrap);
    env_->setFixedHeight(env_->fontMetrics().lineSpacing() * 5 + 12);
    env_->setFont(AppSettings::defaultFixedFont());
    form->addRow(tr("Environment:"), env_);
    envFile_ = new QLineEdit(form_);
    envFile_->setObjectName("runEnvFile");
    envFile_->setPlaceholderText(tr("none; a .env file, read at every start"));
    envFile_->setToolTip(tr("KEY=VALUE lines, # comments, optional export and quotes.\n"
                            "Read each time the configuration starts. Variables typed\n"
                            "above win over the same names here. Keep secrets here,\n"
                            "out of git, rather than above."));
    envFileRow_ = withBrowse(envFile_, [this] { browseEnvFile(); });
    form->addRow(tr("Env file:"), envFileRow_);

    auto *split = new QSplitter(this);
    split->addWidget(left);
    split->addWidget(form_);
    split->setStretchFactor(1, 1);
    split->setSizes({240, 520});

    error_ = new QLabel(this);
    error_->setObjectName("runConfigError");
    error_->setStyleSheet(messagecolors::errorStyle(palette()));
    error_->hide();
    buttons_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    auto *outer = new QVBoxLayout(this);
    outer->addWidget(split, 1);
    outer->addWidget(error_);
    outer->addWidget(buttons_);

    for (const Project::RunConfig &c : configs_) list_->addItem(c.name);
    connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
        store();
        load(row);
    });
    for (QLineEdit *e : {name_, script_, module_, address_, remote_, args_, cwd_, interp_, envFile_})
        connect(e, &QLineEdit::textEdited, this, [this] { store(); });
    connect(env_, &QPlainTextEdit::textChanged, this, [this] { store(); });
    connect(kind_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (loading_) return;
        // A package's __main__.py switched to Module: its name, filled in.
        if (i == Module && module_->text().trimmed().isEmpty())
            module_->setText(project_.moduleForMain(stored(script_->text())));
        showKind(i);
        store();
    });
    connect(addBtn, &QPushButton::clicked, this, &RunConfigDialog::addConfig);
    connect(copyBtn_, &QPushButton::clicked, this, &RunConfigDialog::copyConfig);
    connect(removeBtn_, &QPushButton::clicked, this, &RunConfigDialog::removeConfig);
    connect(buttons_, &QDialogButtonBox::accepted, this, [this] {
        if (validate()) accept();
    });
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);

    const int cur = project_.runIndex(project_.currentRun);
    list_->setCurrentRow(cur >= 0 ? cur : (configs_.isEmpty() ? -1 : 0));
    load(list_->currentRow());
}

QString RunConfigDialog::selectedName() const {
    const int r = list_->currentRow();
    return r >= 0 && r < configs_.size() ? configs_[r].name : QString();
}

void RunConfigDialog::select(const QString &name) {
    for (int i = 0; i < configs_.size(); ++i)
        if (configs_[i].name == name) list_->setCurrentRow(i);
}

QString RunConfigDialog::shown(const QString &abs) const {
    return abs.isEmpty() ? QString() : QDir::toNativeSeparators(project_.relative(abs));
}

QString RunConfigDialog::stored(const QString &typed) const {
    const QString t = QDir::fromNativeSeparators(typed.trimmed());
    if (t.isEmpty()) return {};
    return QDir::cleanPath(QDir::isAbsolutePath(t) ? t : project_.root() + QLatin1Char('/') + t);
}

void RunConfigDialog::load(int row) {
    row_ = row;
    loading_ = true;
    const bool have = row >= 0 && row < configs_.size();
    const Project::RunConfig c = have ? configs_[row] : Project::RunConfig{};
    name_->setText(c.name);
    const int kind = !c.attach.isEmpty() ? Attach : !c.module.isEmpty() ? Module : Script;
    kind_->setCurrentIndex(kind);
    showKind(kind);
    address_->setText(c.attach);
    remote_->setText(c.remoteRoot);
    script_->setText(shown(c.script));
    module_->setText(c.module);
    args_->setText(c.args);
    cwd_->setText(shown(c.cwd));
    interp_->setText(c.interpreter);
    env_->setPlainText(c.env.join(QLatin1Char('\n')));
    envFile_->setText(shown(c.envFile));
    loading_ = false;
    updateEnabled();
}

void RunConfigDialog::store() {
    if (loading_ || row_ < 0 || row_ >= configs_.size()) return;
    Project::RunConfig &c = configs_[row_];
    c.name = name_->text().trimmed();
    c.attach.clear();
    c.remoteRoot.clear();
    if (kind_->currentIndex() == Attach) {
        c.attach = address_->text().trimmed();
        c.remoteRoot = remote_->text().trimmed();
        c.script.clear();
        c.module.clear();
    } else if (kind_->currentIndex() == Module) {
        c.module = module_->text().trimmed();
        c.script.clear();
    } else {
        c.script = stored(script_->text());
        c.module.clear();
    }
    c.args = args_->text();
    c.cwd = stored(cwd_->text());
    c.interpreter = interp_->text().trimmed();
    c.env.clear();
    for (const QString &line : env_->toPlainText().split(QLatin1Char('\n'))) {
        const QString t = line.trimmed();
        if (!t.isEmpty()) c.env << t;
    }
    c.envFile = stored(envFile_->text());
    if (QListWidgetItem *it = list_->item(row_)) it->setText(c.name.isEmpty() ? tr("(unnamed)") : c.name);
    error_->hide();
}

void RunConfigDialog::showKind(int kind) {
    auto *form = qobject_cast<QFormLayout *>(form_->layout());
    const auto show = [form](QWidget *w, bool on) {
        w->setVisible(on);
        if (QWidget *label = form->labelForField(w)) label->setVisible(on);
    };
    const bool attach = kind == Attach;
    show(scriptRow_, kind == Script);
    show(module_, kind == Module);
    for (QWidget *w : {static_cast<QWidget *>(address_), static_cast<QWidget *>(remote_),
                       static_cast<QWidget *>(attachNote_)})
        show(w, attach);
    // It is running already, with what it was started with.
    for (QWidget *w : {static_cast<QWidget *>(args_), interpRow_, static_cast<QWidget *>(env_), envFileRow_})
        show(w, !attach);
    if (auto *l = qobject_cast<QLabel *>(form->labelForField(cwdRow_)))
        l->setText(attach ? tr("Local folder:") : tr("Working directory:"));
    args_->setPlaceholderText(kind == Module ? tr("module arguments") : tr("script arguments"));
}

void RunConfigDialog::updateEnabled() {
    const bool have = row_ >= 0 && row_ < configs_.size();
    form_->setEnabled(have);
    copyBtn_->setEnabled(have);
    removeBtn_->setEnabled(have);
}

namespace {
QString uniqueIn(const QVector<Project::RunConfig> &all, const QString &base) {
    const auto taken = [&all](const QString &n) {
        for (const auto &c : all)
            if (c.name == n) return true;
        return false;
    };
    const QString b = base.trimmed().isEmpty() ? QStringLiteral("Unnamed") : base.trimmed();
    if (!taken(b)) return b;
    for (int n = 2;; ++n) {
        const QString c = QStringLiteral("%1 (%2)").arg(b).arg(n);
        if (!taken(c)) return c;
    }
}
}  // namespace

void RunConfigDialog::addConfig() {
    store();
    Project::RunConfig c;
    c.script = newScript_;
    c.name = uniqueIn(configs_, newScript_.isEmpty() ? QStringLiteral("Unnamed")
                                                     : QFileInfo(newScript_).completeBaseName());
    configs_.append(c);
    list_->addItem(c.name);
    list_->setCurrentRow(configs_.size() - 1);
    name_->setFocus();
    name_->selectAll();
}

void RunConfigDialog::copyConfig() {
    store();
    if (row_ < 0 || row_ >= configs_.size()) return;
    Project::RunConfig c = configs_[row_];
    c.name = uniqueIn(configs_, c.name);
    configs_.append(c);
    list_->addItem(c.name);
    list_->setCurrentRow(configs_.size() - 1);
}

void RunConfigDialog::removeConfig() {
    if (row_ < 0 || row_ >= configs_.size()) return;
    const int r = row_;
    row_ = -1;  // nothing to store from the fields while the row goes
    configs_.remove(r);
    delete list_->takeItem(r);
    const int next = configs_.isEmpty() ? -1 : std::min(r, int(configs_.size()) - 1);
    list_->setCurrentRow(next);
    load(next);
}

bool RunConfigDialog::validate() {
    store();
    QSet<QString> seen;
    for (int i = 0; i < configs_.size(); ++i) {
        const Project::RunConfig &c = configs_[i];
        QString why;
        if (c.name.isEmpty())
            why = tr("A configuration has no name.");
        else if (seen.contains(c.name))
            why = tr("Two configurations are named \"%1\".").arg(c.name);
        else if (!c.attach.isEmpty()) {
            if (!Project::splitAddress(c.attach, nullptr, nullptr))
                why = tr("\"%1\": \"%2\" is not an address (host:port).").arg(c.name, c.attach);
        } else if (c.module.isEmpty() && c.script.isEmpty())
            why = tr("\"%1\" has no script, module or address.").arg(c.name);
        else if (!c.module.isEmpty() &&
                 !QRegularExpression(QStringLiteral(
                      "^[A-Za-z_][A-Za-z0-9_]*(\\.[A-Za-z_][A-Za-z0-9_]*)*$"))
                      .match(c.module)
                      .hasMatch())
            why = tr("\"%1\": \"%2\" is not a module name (dotted, like sc2.tools.probe).")
                      .arg(c.name, c.module);
        if (why.isEmpty()) {
            // Every typed line a variable: a typo here would otherwise only
            // show as a skipped line in the Output at the next start.
            const envvars::Parsed own = envvars::parseLines(c.env);
            if (!own.warnings.isEmpty())
                why = tr("\"%1\": Environment %2.").arg(c.name, own.warnings.first());
        }
        seen.insert(c.name);
        if (!why.isEmpty()) {
            list_->setCurrentRow(i);
            error_->setText(why);
            error_->show();
            return false;
        }
    }
    error_->hide();
    return true;
}

void RunConfigDialog::browseScript() {
    const QString start = script_->text().isEmpty() ? project_.root() : stored(script_->text());
    const QString f = QFileDialog::getOpenFileName(this, tr("Script"), start,
                                                   tr("Python (*.py);;All files (*)"));
    if (f.isEmpty()) return;
    script_->setText(shown(f));
    store();
}

void RunConfigDialog::browseEnvFile() {
    const QString start = envFile_->text().isEmpty() ? project_.root() : stored(envFile_->text());
    // All files: .env has no extension, and the file dialog hides dotfiles
    // unless a filter lets them through.
    QFileDialog dlg(this, tr("Env file"), start);
    dlg.setFileMode(QFileDialog::ExistingFile);
    dlg.setFilter(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty()) return;
    envFile_->setText(shown(dlg.selectedFiles().first()));
    store();
}

void RunConfigDialog::browseCwd() {
    const QString start = cwd_->text().isEmpty() ? project_.root() : stored(cwd_->text());
    const QString d = QFileDialog::getExistingDirectory(this, tr("Working directory"), start);
    if (d.isEmpty()) return;
    cwd_->setText(shown(d));
    store();
}
