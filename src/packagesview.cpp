// src/packagesview.cpp
#include "packagesview.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <memory>

#include "messagecolors.h"
#include "projectsetup.h"

PackagesView::PackagesView(QWidget *parent) : QWidget(parent) {
    const auto make = [this](const QString &text, const char *name) {
        auto *b = new QPushButton(text, this);
        b->setObjectName(QString::fromLatin1(name));
        return b;
    };
    auto *col = new QVBoxLayout(this);
    col->setContentsMargins(6, 4, 6, 4);
    col->setSpacing(4);

    auto *top = new QHBoxLayout;
    about_ = new QLabel(this);
    about_->setObjectName("packagesAbout");
    about_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    about_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    top->addWidget(about_, 1);
    venv_ = make(tr("Create venv..."), "packagesVenv");
    top->addWidget(venv_);
    filter_ = new QLineEdit(this);
    filter_->setObjectName("packagesFilter");
    filter_->setPlaceholderText(tr("Filter"));
    filter_->setClearButtonEnabled(true);
    filter_->setMaximumWidth(200);
    top->addWidget(filter_);
    updates_ = make(tr("Check for Updates"), "packagesUpdates");
    updates_->setToolTip(tr("Asks PyPI for the latest version of each"));
    top->addWidget(updates_);
    refresh_ = make(tr("Refresh"), "packagesRefresh");
    top->addWidget(refresh_);
    col->addLayout(top);

    list_ = new QTreeWidget(this);
    list_->setObjectName("packagesList");
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list_->setHeaderLabels({tr("Package"), tr("Version"), tr("Latest"), tr("Summary")});
    list_->header()->setStretchLastSection(true);
    list_->setColumnWidth(Name, 210);
    list_->setColumnWidth(Version, 110);
    list_->setColumnWidth(Latest, 110);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    col->addWidget(list_, 1);

    auto *bottom = new QHBoxLayout;
    install_ = new QLineEdit(this);
    install_->setObjectName("packagesInstallField");
    install_->setPlaceholderText(tr("Install: httpx, \"rich>=13\", -r requirements.txt, -e ."));
    bottom->addWidget(install_, 1);
    installButton_ = make(tr("Install"), "packagesInstall");
    bottom->addWidget(installButton_);
    upgrade_ = make(tr("Upgrade"), "packagesUpgrade");
    bottom->addWidget(upgrade_);
    uninstall_ = make(tr("Uninstall..."), "packagesUninstall");
    bottom->addWidget(uninstall_);
    col->addLayout(bottom);
    says_ = new QLabel(this);
    says_->setObjectName("packagesSays");
    says_->setWordWrap(true);
    says_->hide();
    col->addWidget(says_);

    connect(filter_, &QLineEdit::textChanged, this, &PackagesView::applyFilter);
    connect(refresh_, &QPushButton::clicked, this, &PackagesView::refresh);
    connect(updates_, &QPushButton::clicked, this, &PackagesView::checkForUpdates);
    connect(venv_, &QPushButton::clicked, this, &PackagesView::createVenvRequested);
    connect(install_, &QLineEdit::textChanged, this, &PackagesView::sync);
    connect(install_, &QLineEdit::returnPressed, this, &PackagesView::installTyped);
    connect(installButton_, &QPushButton::clicked, this, &PackagesView::installTyped);
    connect(upgrade_, &QPushButton::clicked, this, &PackagesView::upgradeSelected);
    connect(uninstall_, &QPushButton::clicked, this, &PackagesView::uninstallSelected);
    connect(list_, &QTreeWidget::itemSelectionChanged, this, &PackagesView::sync);
    connect(list_, &QWidget::customContextMenuRequested, this, [this](const QPoint &p) {
        if (!list_->itemAt(p)) return;
        const std::unique_ptr<QMenu> menu(buildMenu());
        menu->exec(list_->viewport()->mapToGlobal(p));
    });
    auto *del = new QShortcut(QKeySequence(Qt::Key_Delete), list_);
    del->setContext(Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, &PackagesView::uninstallSelected);

    confirm_ = [this](const QString &text) {
        return QMessageBox::question(this, tr("Uninstall"), text,
                                     QMessageBox::Yes | QMessageBox::Cancel,
                                     QMessageBox::Cancel) == QMessageBox::Yes;
    };

    timeout_.setSingleShot(true);
    timeout_.setInterval(30000);
    connect(&timeout_, &QTimer::timeout, &lister_, &QProcess::kill);
    const auto listingEnded = [this](bool ran) {
        timeout_.stop();
        packages::Listing l;
        if (ran) l = packages::parseListing(lister_.readAllStandardOutput());
        const QString err = QString::fromUtf8(lister_.readAllStandardError()).trimmed();
        if (!ran) l.error = QFileInfo::exists(python_) ? tr("cannot be run") : tr("was not found");
        else if (!l.error.isEmpty() && !err.isEmpty()) l.error = err.section('\n', -1);
        fill(l);
        Q_EMIT listed();
    };
    connect(&lister_, &QProcess::finished, this, [listingEnded] { listingEnded(true); });
    connect(&lister_, &QProcess::errorOccurred, this, [listingEnded](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) listingEnded(false);
    });
    connect(&checker_, &QProcess::finished, this, [this](int code) {
        bool ok = false;
        const auto latest = packages::parseOutdated(checker_.readAllStandardOutput(), &ok);
        if (code != 0 || !ok) {
            const QString err = QString::fromUtf8(checker_.readAllStandardError()).trimmed();
            say(tr("Could not check for updates: %1").arg(err.isEmpty() ? tr("no answer") : err.section('\n', -1)), true);
        } else {
            latest_ = latest;
            fill(listing_);
            say(latest.isEmpty() ? tr("Everything is up to date")
                 : latest.size() == 1 ? tr("1 package can be upgraded")
                                      : tr("%1 packages can be upgraded").arg(latest.size()));
        }
        sync();
        Q_EMIT checked();
    });
    connect(&checker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        say(tr("Could not check for updates: %1").arg(checker_.errorString()), true);
        sync();
        Q_EMIT checked();
    });
    sync();
}

PackagesView::~PackagesView() {
    for (QProcess *p : {&lister_, &checker_}) {
        p->disconnect(this);
        if (p->state() == QProcess::NotRunning) continue;
        p->kill();
        p->waitForFinished(1000);
    }
}

QPushButton *PackagesView::button(const char *name) const {
    return findChild<QPushButton *>(QString::fromLatin1(name));
}

packages::Tool PackagesView::tool() const {
    return packages::toolFor(listing_, python_, projectsetup::findOnPath(QStringLiteral("uv")));
}

// --- listing -----------------------------------------------------------------

void PackagesView::setInterpreter(const QString &python) {
    if (python == python_) return;
    python_ = python;
    latest_.clear();
    listing_ = {};
    list_->clear();
    say(QString());
    refresh();
}

void PackagesView::refresh() {
    stale_ = true;
    if (isVisible()) startListing();
    else sync();
}

void PackagesView::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (stale_) startListing();
}

void PackagesView::startListing() {
    stale_ = false;
    for (QProcess *p : {&lister_, &checker_}) {
        if (p->state() == QProcess::NotRunning) continue;
        // Its answer would be about what was there before.
        const QSignalBlocker quiet(p);
        p->kill();
        p->waitForFinished(1000);
    }
    if (python_.isEmpty()) return;
    lister_.start(python_, {QStringLiteral("-c"), packages::listScript()});
    timeout_.start();
    sync();
}

void PackagesView::fill(const packages::Listing &l) {
    const QStringList selected = selectedNames();
    listing_ = l;
    list_->clear();
    QList<QTreeWidgetItem *> items, newest;  // the ones to upgrade go first
    for (const packages::Package &p : l.all) {
        const QString latest = latest_.value(packages::normalized(p.name));
        const bool newer = !latest.isEmpty() && latest != p.version;
        auto *i = new QTreeWidgetItem({p.name, p.version, newer ? latest : QString(), p.summary});
        QStringList tip{tr("%1 %2").arg(p.name, p.version)};
        if (!p.editable.isEmpty()) {
            const QUrl from(p.editable);
            const QString dir = from.isLocalFile() ? QDir::toNativeSeparators(from.toLocalFile()) : p.editable;
            i->setText(Summary, tr("Editable, from %1").arg(dir));
            tip << i->text(Summary);
        }
        if (!p.neededBy.isEmpty()) tip << tr("Needed by %1").arg(p.neededBy.join(", "));
        // Plain: a summary is somebody else's text.
        i->setToolTip(Name, "<p style='white-space:pre-wrap'>" + tip.join('\n').toHtmlEscaped() + "</p>");
        if (newer) {
            QFont bold = list_->font();
            bold.setBold(true);
            i->setFont(Latest, bold);
        }
        (newer ? newest : items) << i;
    }
    items = newest + items;
    list_->addTopLevelItems(items);
    for (QTreeWidgetItem *i : std::as_const(items)) i->setSelected(selected.contains(i->text(Name)));
    applyFilter();
    sync();
}

void PackagesView::applyFilter() {
    const QString want = filter_->text().trimmed();
    for (int n = 0; n < list_->topLevelItemCount(); ++n) {
        QTreeWidgetItem *i = list_->topLevelItem(n);
        const bool hide = !want.isEmpty() && !i->text(Name).contains(want, Qt::CaseInsensitive) &&
                          !i->text(Summary).contains(want, Qt::CaseInsensitive);
        i->setHidden(hide);
        // Uninstall must not take what can't be seen.
        if (hide) i->setSelected(false);
    }
}

void PackagesView::checkForUpdates() {
    const QStringList c = packages::outdatedCommand(tool());
    if (c.isEmpty() || isChecking() || busy_) return;
    say(tr("Asking PyPI..."));
    checker_.start(c.first(), c.mid(1));
    sync();
}

// --- changing ----------------------------------------------------------------

QStringList PackagesView::selectedNames() const {
    QStringList out;
    for (const QTreeWidgetItem *i : list_->selectedItems()) out << i->text(Name);
    out.sort(Qt::CaseInsensitive);
    return out;
}

void PackagesView::installTyped() {
    const QStringList c = packages::installCommand(tool(), packages::installArguments(install_->text()));
    if (c.isEmpty() || !installButton_->isEnabled()) return;
    Q_EMIT commandRequested(c);
}

void PackagesView::installed(const QStringList &command) {
    if (command == packages::installCommand(tool(), packages::installArguments(install_->text())))
        install_->clear();
}

void PackagesView::upgradeSelected() {
    if (!upgrade_->isEnabled()) return;
    QStringList names;
    for (const QString &n : selectedNames())
        // PyPI's would take the place of the one being worked on.
        if (const packages::Package *p = listing_.find(n); p && p->editable.isEmpty()) names << n;
    if (!names.isEmpty()) Q_EMIT commandRequested(packages::installCommand(tool(), names, true));
}

void PackagesView::uninstallSelected() {
    const QStringList names = selectedNames();
    if (names.isEmpty() || !uninstall_->isEnabled()) return;
    QStringList needed;
    for (const QString &n : names) {
        const packages::Package *p = listing_.find(n);
        QStringList by = p ? p->neededBy : QStringList();
        for (const QString &going : names) by.removeAll(going);
        if (!by.isEmpty()) needed << tr("%1 is needed by %2.").arg(n, by.join(", "));
    }
    QString text = names.size() == 1 ? tr("Uninstall %1?").arg(names.first())
                                     : tr("Uninstall these %1 packages?\n\n%2").arg(names.size()).arg(names.join(", "));
    if (!needed.isEmpty()) text += "\n\n" + needed.join('\n');
    if (confirm_(text)) Q_EMIT commandRequested(packages::uninstallCommand(tool(), names));
}

QMenu *PackagesView::buildMenu() {
    auto *menu = new QMenu(this);
    const QStringList names = selectedNames();
    menu->addAction(tr("Upgrade"), this, &PackagesView::upgradeSelected)->setEnabled(upgrade_->isEnabled());
    menu->addAction(tr("Uninstall..."), this, &PackagesView::uninstallSelected)->setEnabled(uninstall_->isEnabled());
    menu->addSeparator();
    menu->addAction(tr("Copy as Requirements"), this, [this, names] {
        QStringList lines;
        for (const QString &n : names)
            if (const packages::Package *p = listing_.find(n)) lines << p->name + "==" + p->version;
        QApplication::clipboard()->setText(lines.join('\n'));
    })->setObjectName("packagesCopy");
    if (names.size() == 1)
        menu->addAction(tr("Open on PyPI"), this, [name = names.first()] {
            QDesktopServices::openUrl(QUrl("https://pypi.org/project/" + packages::normalized(name) + "/"));
        });
    return menu;
}

void PackagesView::setBusy(bool busy) {
    busy_ = busy;
    if (busy) say(QString());
    sync();
}

// --- what it says ----------------------------------------------------------------

void PackagesView::say(const QString &text, bool isError) {
    says_->setText(text);
    says_->setStyleSheet(isError ? messagecolors::errorStyle(palette()) : QString());
    says_->setVisible(!text.isEmpty());
}

void PackagesView::sync() {
    const QString shown = QDir::toNativeSeparators(python_);
    const bool have = listing_.error.isEmpty() && !listing_.version.isEmpty();
    const packages::Tool t = have ? tool() : packages::Tool();
    QString text;
    if (python_.isEmpty()) text = tr("No interpreter");
    else if (isListing()) text = tr("Reading the packages of %1...").arg(shown);
    else if (!listing_.error.isEmpty()) text = tr("%1: %2").arg(shown, listing_.error);
    else if (have) {
        text = tr("Python %1 \u00b7 %2 packages \u00b7 %3").arg(listing_.version).arg(listing_.all.size()).arg(shown);
        if (listing_.managed)
            text = tr("The system's Python, which takes no packages: use a virtual environment \u00b7 ") + text;
        else if (!listing_.environment)
            text = tr("Not a virtual environment \u00b7 ") + text;
        else if (t.kind == packages::Tool::None)
            text = tr("No pip here, and no uv on PATH, to change it with \u00b7 ") + text;
    }
    about_->setText(text);
    about_->setToolTip(shown);
    venv_->setVisible(have && !listing_.environment);

    const bool can = have && !busy_ && !isListing() && !listing_.managed && t.kind != packages::Tool::None;
    const QList<QTreeWidgetItem *> selected = list_->selectedItems();
    bool upgradable = false;
    for (const QTreeWidgetItem *i : selected)
        if (const packages::Package *p = listing_.find(i->text(Name)); p && p->editable.isEmpty()) upgradable = true;
    install_->setEnabled(have && !listing_.managed && t.kind != packages::Tool::None);
    installButton_->setEnabled(can && !install_->text().trimmed().isEmpty());
    upgrade_->setEnabled(can && upgradable);
    uninstall_->setEnabled(can && !selected.isEmpty());
    updates_->setEnabled(have && !busy_ && !isListing() && !isChecking() && t.kind != packages::Tool::None);
    refresh_->setEnabled(!python_.isEmpty() && !busy_ && !isListing());
}
