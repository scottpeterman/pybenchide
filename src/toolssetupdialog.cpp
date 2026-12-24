// src/toolssetupdialog.cpp
#include "toolssetupdialog.h"

#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "interpreterprobe.h"
#include "messagecolors.h"
#include "projectsetup.h"
#include "terminaltab.h"
#include "toolssetup.h"

using toolssetup::Tier;

namespace {
constexpr int kPython = Qt::UserRole + 1;
}

ToolsSetupDialog::ToolsSetupDialog(const QString &venvDir, const InterpreterFinder::Roots &roots,
                                   QWidget *parent)
    : QDialog(parent), venvDir_(venvDir), roots_(roots) {
    setObjectName("toolsSetupDialog");
    setWindowTitle(tr("Set Up Python Tools"));
    auto *outer = new QVBoxLayout(this);

    auto *intro = new QLabel(
        tr("Debugging, code completion and error checking need three Python packages: "
           "debugpy, jedi-language-server and ruff. Pick a Python and pybenchide installs them in an environment "
           "of its own, once. Your projects keep their own Python and need nothing installed."),
        this);
    intro->setWordWrap(true);
    outer->addWidget(intro);

    stack_ = new QStackedWidget(this);
    outer->addWidget(stack_, 1);
    auto *listPage = new QWidget(stack_);
    auto *lp = new QVBoxLayout(listPage);
    lp->setContentsMargins(0, 0, 0, 0);
    list_ = new QTreeWidget(listPage);
    list_->setObjectName("toolsPythons");
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setHeaderLabels({tr("Python"), tr("Location"), tr("Note")});
    list_->header()->setStretchLastSection(true);
    list_->setMinimumHeight(90);
    lp->addWidget(list_, 1);
    auto *row = new QHBoxLayout;
    browse_ = new QPushButton(tr("&Browse..."), listPage);
    again_ = new QPushButton(tr("&Search Again"), listPage);
    for (QPushButton *b : {browse_, again_}) {
        b->setAutoDefault(false);
        row->addWidget(b);
    }
    row->addStretch(1);
    auto *get = new QLabel(tr("No Python? <a href=\"https://www.python.org/downloads/\">Get it "
                              "from python.org</a>, then search again."),
                           listPage);
    get->setOpenExternalLinks(true);
    row->addWidget(get);
    lp->addLayout(row);
    plugins_ = new QCheckBox(listPage);
    plugins_->setObjectName("toolsPlugins");
    plugins_->setChecked(true);
    plugins_->hide();
    lp->addWidget(plugins_);
    stack_->addWidget(listPage);
    outputPage_ = new QWidget(stack_);
    (new QVBoxLayout(outputPage_))->setContentsMargins(0, 0, 0, 0);
    stack_->addWidget(outputPage_);

    where_ = new QLabel(this);
    where_->setObjectName("toolsWhere");
    where_->setWordWrap(true);
    outer->addWidget(where_);
    status_ = new QLabel(this);
    status_->setObjectName("toolsStatus");
    status_->setWordWrap(true);
    outer->addWidget(status_);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    close_ = new QPushButton(tr("Not Now"), this);
    close_->setAutoDefault(false);
    install_ = new QPushButton(tr("&Install"), this);
    install_->setDefault(true);
    buttons->addWidget(close_);
    buttons->addWidget(install_);
    outer->addLayout(buttons);

    connect(browse_, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(
            this, tr("Python Interpreter"), QDir::homePath(), QString(), nullptr,
            QFileDialog::DontResolveSymlinks);
        if (!f.isEmpty()) addPython(f);
    });
    finder_ = new InterpreterFinder(this);
    connect(again_, &QPushButton::clicked, this, [this] { finder_->scan(QString(), roots_); });
    connect(finder_, &InterpreterFinder::updated, this, &ToolsSetupDialog::rebuild);
    connect(finder_, &InterpreterFinder::finished, this, &ToolsSetupDialog::rebuild);
    probe_ = new InterpreterProbe(this);
    connect(probe_, &InterpreterProbe::finished, this, [this](const InterpreterProbe::Info &i) {
        for (auto &c : browsed_) {
            if (c.path != i.asked) continue;
            c.probed = true;
            c.ok = i.ok;
            c.version = i.version;
        }
        rebuild();
    });
    connect(list_, &QTreeWidget::itemClicked, this, [this] { userPicked_ = true; });
    connect(list_, &QTreeWidget::currentItemChanged, this, [this] { updateButtons(); });
    connect(list_, &QTreeWidget::itemActivated, this, [this] {
        if (install_->isEnabled()) install();
    });
    connect(install_, &QPushButton::clicked, this, [this] {
        if (done_)
            accept();
        else
            install();
    });
    connect(close_, &QPushButton::clicked, this, &ToolsSetupDialog::reject);

    // A Pi's 7" panel is 800x480.
    QSize size(720, 440);
    if (const QScreen *s = QGuiApplication::primaryScreen())
        size = size.boundedTo(s->availableSize() - QSize(40, 60));
    resize(size);
    finder_->scan(QString(), roots_);
}

ToolsSetupDialog::~ToolsSetupDialog() {
    // Closed with an install running (the app is quitting): the terminal's
    // own destructor ends the process, and must not call back in here.
    if (term_) term_->disconnect(this);
    finder_->disconnect(this);
    probe_->disconnect(this);
}

void ToolsSetupDialog::setPluginPackages(const QStringList &requires_) {
    pluginPackages_ = requires_;
    plugins_->setText(tr("Also install the packages &plugins need: %1")
                          .arg(toolssetup::packageNames(requires_)));
    plugins_->setToolTip(requires_.join(QLatin1Char('\n')));
    plugins_->setVisible(!requires_.isEmpty());
}

void ToolsSetupDialog::setStatus(const QString &text, bool bad) {
    status_->setText(text);
    status_->setStyleSheet(
        bad ? messagecolors::errorStyle(palette()) : QString());
    status_->setVisible(!text.isEmpty());
}

void ToolsSetupDialog::addPython(const QString &path) {
    const QString p = QDir::cleanPath(QDir::fromNativeSeparators(path));
    // One question at a time: an earlier one not yet answered is dropped.
    browsed_.erase(std::remove_if(browsed_.begin(), browsed_.end(),
                                  [&](const auto &c) { return c.path == p || !c.probed; }),
                   browsed_.end());
    InterpreterFinder::Candidate c;
    c.path = p;
    browsed_.prepend(c);
    userPicked_ = true;
    rebuild();
    list_->setCurrentItem(list_->topLevelItem(0));
    probe_->probe(p);
}

void ToolsSetupDialog::rebuild() {
    if (installing_ || done_) return;
    const QString before = selectedPython();
    QVector<InterpreterFinder::Candidate> all = browsed_;
    for (const auto &c : finder_->results()) {
        // The tools venv itself cannot be made from itself.
        if (c.path.startsWith(venvDir_ + QLatin1Char('/'))) continue;
        if (std::none_of(browsed_.cbegin(), browsed_.cend(),
                         [&](const auto &b) { return b.path == c.path; }))
            all << c;
    }
    QVector<QString> versions;
    {
        const QSignalBlocker block(list_);
        list_->clear();
        for (const auto &c : std::as_const(all)) {
            const Tier tier = toolssetup::tierFor(c.version);
            const bool usable = tier == Tier::Tested || tier == Tier::Untested;
            auto *item = new QTreeWidgetItem(
                list_, {c.ok ? c.version : c.probed ? QStringLiteral("?") : QStringLiteral("..."),
                        QDir::toNativeSeparators(c.path),
                        c.probed ? toolssetup::tierNote(tier, c.version) : tr("checking...")});
            item->setData(0, kPython, c.path);
            item->setToolTip(1, QDir::toNativeSeparators(c.path));
            // One being checked stays selectable, so Browse can select it.
            if (c.probed && !usable) item->setFlags(Qt::NoItemFlags);
            versions << (usable ? c.version : QString());
        }
        list_->resizeColumnToContents(0);
        list_->resizeColumnToContents(1);
        int row = -1;
        if (userPicked_)
            for (int i = 0; i < all.size(); ++i)
                if (all[i].path == before && (!all[i].probed || !versions[i].isEmpty())) row = i;
        if (row < 0) row = toolssetup::preferred(versions);
        list_->setCurrentItem(row < 0 ? nullptr : list_->topLevelItem(row));
    }
    if (finder_->isScanning())
        setStatus(tr("Looking for Python on this machine..."));
    else if (toolssetup::preferred(versions) < 0)
        setStatus(tr("No Python that can run the tools was found. Install one, then search again."),
                  true);
    else
        setStatus(QString());
    updateButtons();
}

QString ToolsSetupDialog::selectedPython() const {
    const QTreeWidgetItem *i = list_->currentItem();
    return i ? i->data(0, kPython).toString() : QString();
}

void ToolsSetupDialog::updateButtons() {
    const QTreeWidgetItem *i = list_->currentItem();
    const bool usable = i && (i->flags() & Qt::ItemIsEnabled) &&
                        toolssetup::tierFor(i->text(0)) != Tier::Unknown;
    again_->setEnabled(!finder_->isScanning());
    if (done_) {
        install_->setText(tr("&Done"));
        install_->setEnabled(true);
        close_->hide();
    } else {
        install_->setEnabled(usable && !installing_);
        close_->setText(installing_ ? tr("Cancel") : tr("Not Now"));
    }
    const QString dir = QDir::toNativeSeparators(venvDir_);
    where_->setText(QFileInfo::exists(venvDir_ + QStringLiteral("/pyvenv.cfg")) && !done_ &&
                            !installing_
                        ? tr("Installs in %1, replacing the environment already there.").arg(dir)
                        : tr("Installs in %1.").arg(dir));
    where_->setVisible(!done_);
}

void ToolsSetupDialog::install() {
    const QString python = selectedPython();
    if (installing_ || done_ || python.isEmpty()) return;
    QString err;
    if (before_ && !before_(&err)) {
        setStatus(err, true);
        return;
    }
    QDir().mkpath(QFileInfo(venvDir_).absolutePath());
    const QString runner = projectsetup::writeRunner(&err);
    delete term_;
    term_ = new TerminalTab(outputPage_);
    if (style_) style_(term_);
    outputPage_->layout()->addWidget(term_);
    stack_->setCurrentWidget(outputPage_);
    installing_ = true;
    const QStringList extra = plugins_->isChecked() ? pluginPackages_ : QStringList();
    setStatus(tr("Installing. This downloads about %1 MB and can take a minute.")
                  .arg(extra.isEmpty() ? 20 : 30));
    updateButtons();
    connect(term_, &TerminalTab::finished, this, &ToolsSetupDialog::finishInstall,
            Qt::QueuedConnection);
    const QStringList env{QStringLiteral("PYBENCHIDE_SETUP_STEPS=") +
                              projectsetup::stepsJson(toolssetup::steps(python, venvDir_)),
                          QStringLiteral("PYBENCHIDE_SETUP_EXTRA=") +
                              projectsetup::stepsJson(toolssetup::pluginSteps(venvDir_, extra)),
                          QStringLiteral("PYTHONUNBUFFERED=1"),
                          QStringLiteral("PIP_DISABLE_PIP_VERSION_CHECK=1")};
    if (runner.isEmpty() ||
        !term_->start(python, {runner}, env, QFileInfo(venvDir_).absolutePath(), &err)) {
        installing_ = false;
        showList(tr("Cannot start %1: %2").arg(QDir::toNativeSeparators(python), err));
        if (notInstalled_) notInstalled_();
        Q_EMIT installFinished(false);
    }
}

void ToolsSetupDialog::finishInstall(int code) {
    if (!installing_) return;
    installing_ = false;
    const bool extraFailed = code == projectsetup::kExtraFailed;
    bool ok = code == 0 || extraFailed;
    if (ok) {
        const QFileInfo fi(venvDir_);
        QString err;
        ok = !installed_ ||
             installed_(projectsetup::venvPython(fi.absolutePath(), fi.fileName()), &err);
        done_ = ok;
        if (ok && extraFailed)
            setStatus(tr("Debugging, code completion and error checking are set up, but the "
                         "plugins' packages did not install. The output above says why. Help > "
                         "Set Up Python Tools tries again."),
                      true);
        else if (ok)
            setStatus(tr("Ready. Debugging, code completion and error checking are set up."));
        else
            setStatus(tr("Installed, but the setting could not be saved: %1").arg(err), true);
    } else {
        setStatus(tr("The install failed (exit code %1). The output above says why.")
                      .arg(code),
                  true);
    }
    updateButtons();
    if (!ok) {
        // The output stays up; Install tries the same Python again.
        install_->setText(tr("&Try Again"));
        close_->setText(tr("Back"));
        if (notInstalled_) notInstalled_();
    }
    Q_EMIT installFinished(ok);
}

void ToolsSetupDialog::showList(const QString &message) {
    stack_->setCurrentIndex(0);
    install_->setText(tr("&Install"));
    rebuild();
    if (!message.isEmpty()) setStatus(message, true);
}

void ToolsSetupDialog::reject() {
    if (installing_) {
        installing_ = false;
        if (term_) {
            term_->disconnect(this);
            term_->terminate();
        }
        showList(tr("Stopped. Nothing was changed in the settings."));
        if (notInstalled_) notInstalled_();
        Q_EMIT installFinished(false);
        return;
    }
    if (!done_ && stack_->currentIndex() != 0) {
        showList(QString());
        return;
    }
    QDialog::reject();
}
