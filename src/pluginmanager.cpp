// src/pluginmanager.cpp
#include "pluginmanager.h"

#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

PluginManager::PluginManager(QWidget *parent) : QDialog(parent) {
    setObjectName("pluginManager");
    setWindowTitle(tr("Manage Plugins"));
    auto *outer = new QVBoxLayout(this);
    list_ = new QTreeWidget(this);
    list_->setObjectName("pluginList");
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setHeaderLabels({tr("Plugin"), tr("Version"), tr("Packages"), tr("From")});
    outer->addWidget(list_, 1);
    about_ = new QLabel(this);
    about_->setObjectName("pluginAbout");
    about_->setTextFormat(Qt::PlainText);
    about_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    about_->setWordWrap(true);
    outer->addWidget(about_);

    const auto make = [this](const QString &text, const char *name, QHBoxLayout *row) {
        auto *b = new QPushButton(text, this);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoDefault(false);
        row->addWidget(b);
        return b;
    };
    auto *row = new QHBoxLayout;
    auto *zip = make(tr("Add from &Zip..."), "pluginAddZip", row);
    auto *folder = make(tr("Add from &Folder..."), "pluginAddFolder", row);
    auto *link = make(tr("&Link Folder..."), "pluginLink", row);
    link->setToolTip(tr("Uses a plugin where it is, for one you are working on. Restart in its "
                        "tab picks up an edit."));
    row->addStretch(1);
    outer->addLayout(row);
    row = new QHBoxLayout;
    open_ = make(tr("&Open"), "pluginOpen", row);
    rebuild_ = make(tr("Re&build Packages..."), "pluginRebuild", row);
    remove_ = make(tr("&Remove..."), "pluginRemove", row);
    row->addStretch(1);
    auto *close = make(tr("Close"), "pluginClose", row);
    outer->addLayout(row);

    connect(zip, &QPushButton::clicked, this, &PluginManager::addZip);
    connect(folder, &QPushButton::clicked, this, &PluginManager::addFolder);
    connect(link, &QPushButton::clicked, this, &PluginManager::linkFolder);
    connect(close, &QPushButton::clicked, this, &PluginManager::close);
    connect(open_, &QPushButton::clicked, this, [this] {
        if (const Row *r = current()) Q_EMIT openPlugin(QString(r->plugin.id));
    });
    connect(rebuild_, &QPushButton::clicked, this, [this] {
        if (const Row *r = current()) Q_EMIT rebuild(QString(r->dir));
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        if (const Row *r = current()) Q_EMIT remove(QString(r->dir));
    });
    connect(list_, &QTreeWidget::currentItemChanged, this, [this] { updateButtons(); });
    connect(list_, &QTreeWidget::itemActivated, this, [this] {
        if (open_->isEnabled()) open_->click();
    });
    resize(760, 380);
    updateButtons();
}

QPushButton *PluginManager::button(const char *name) const {
    return findChild<QPushButton *>(QString::fromLatin1(name));
}

const PluginManager::Row *PluginManager::current() const {
    const int i = list_->indexOfTopLevelItem(list_->currentItem());
    return i >= 0 && i < rows_.size() ? &rows_[i] : nullptr;
}

void PluginManager::select(const QString &dir) {
    for (int i = 0; i < rows_.size(); ++i)
        if (rows_[i].dir == dir) list_->setCurrentItem(list_->topLevelItem(i));
}

void PluginManager::setRows(const QVector<Row> &rows) {
    const QString before = current() ? current()->dir : QString();
    list_->clear();
    rows_ = rows;
    for (const Row &r : rows_) {
        const bool ok = r.error.isEmpty();
        auto *item = new QTreeWidgetItem(
            list_, {ok ? r.plugin.name : QDir(r.dir).dirName(), r.plugin.version,
                    ok ? PluginStore::describe(r.env) : tr("Can't be used"),
                    r.linked     ? tr("Linked: %1").arg(QDir::toNativeSeparators(r.dir))
                    : r.shadowed ? tr("Added, but the linked one is used")
                                 : tr("Added")});
        item->setToolTip(3, QDir::toNativeSeparators(r.dir));
        if (ok && !r.env.own) item->setToolTip(2, r.plugin.requires_.join(QLatin1Char('\n')));
    }
    for (int c = 0; c < 3; ++c) {
        list_->resizeColumnToContents(c);
        list_->setColumnWidth(c, list_->columnWidth(c) + 14);
    }
    if (!rows_.isEmpty()) list_->setCurrentItem(list_->topLevelItem(0));
    select(before);
    updateButtons();
}

void PluginManager::updateButtons() {
    const Row *r = current();
    const bool ok = r && r->error.isEmpty();
    open_->setEnabled(ok);
    // One in a linked plugin's own folder is its author's to change.
    rebuild_->setEnabled(ok && !r->env.own && r->env.state != PluginStore::Env::NotNeeded);
    remove_->setEnabled(r != nullptr);
    remove_->setText(r && r->linked ? tr("&Unlink") : tr("&Remove..."));
    about_->setText(!r                      ? tr("No plugins yet. Add one from a zip or a folder.")
                    : !r->error.isEmpty() ? r->error
                                          : r->plugin.description);
}
