// src/mainwindow_plugins.cpp
//
// MainWindow: View > Plugins, adding, linking and removing them, and opening
// and closing their tabs. The files and venvs are PluginStore's, the questions
// PluginSetupDialog's and PluginManager's.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include <QCheckBox>

#include "pluginmanager.h"
#include "pluginsetupdialog.h"
#include "pluginstore.h"

namespace {

const char *kLinkedKey = "plugins/linked";

QString literal(QString s) { return s.replace(QLatin1Char('&'), QStringLiteral("&&")); }

}  // namespace

void MainWindow::buildPluginMenu(QMenu *view) {
    pluginMenu_ = view->addMenu(tr("&Plugins"));
    pluginMenu_->setObjectName("pluginMenu");
    // Read when it opens: plugin.json may have been edited since.
    connect(pluginMenu_, &QMenu::aboutToShow, this, &MainWindow::rebuildPluginMenu);
    rebuildPluginMenu();
}

PluginStore MainWindow::pluginStore() const {
    // Beside settings.json, which the tests move.
    return PluginStore(QFileInfo(settings_.path()).absolutePath() + "/plugins");
}

void MainWindow::rebuildPluginMenu() {
    pluginMenu_->clear();
    const auto add = [this](const PluginManifest &m, const QString &name, const QString &tip) {
        QAction *a = pluginMenu_->addAction(literal(name), this, [this, id = m.id] { openPlugin(id); });
        a->setObjectName(QStringLiteral("plugin:") + m.id);
        a->setEnabled(m.isValid());
        a->setToolTip(tip);
        a->setStatusTip(tip);
    };
    QSet<QString> seen;
    for (const QString &dir : linkedPlugins()) {
        QString error;
        const PluginManifest m = PluginManifest::load(dir, &error);
        seen << m.id;
        add(m, m.isValid() ? m.name : QDir(dir).dirName(), m.isValid() ? m.description : error);
    }
    for (const PluginManifest &m : pluginStore().installed())
        if (!seen.contains(m.id)) add(m, m.name, m.description);
    if (!pluginMenu_->isEmpty()) pluginMenu_->addSeparator();
    pluginMenu_->addAction(tr("&Manage Plugins..."), this, [this] { showPluginManager(); })
        ->setObjectName("managePlugins");
    pluginMenu_->setToolTipsVisible(true);
}

QStringList MainWindow::linkedPlugins() const {
    return appState().value(QLatin1String(kLinkedKey)).toStringList();
}

bool MainWindow::linkPlugin(const QString &dir, QString *error) {
    const PluginManifest m = PluginManifest::load(dir, error);
    if (!m.isValid()) return false;
    QStringList linked = linkedPlugins();
    for (const QString &other : std::as_const(linked)) {
        if (other == m.dir) return true;
        if (PluginManifest::load(other, nullptr).id != m.id) continue;
        // They would share a data folder.
        if (error)
            *error = tr("%1 has the same id (%2). Unlink it first.")
                         .arg(QDir::toNativeSeparators(other), m.id);
        return false;
    }
    linked << m.dir;
    appState().setValue(QLatin1String(kLinkedKey), linked);
    return true;
}

void MainWindow::unlinkPlugin(const QString &dir) {
    QStringList linked = linkedPlugins();
    linked.removeAll(dir);
    appState().setValue(QLatin1String(kLinkedKey), linked);
    statusBar()->showMessage(tr("Unlinked. The folder is as it was, and so is the plugin's data."),
                             6000);
}

PluginManifest MainWindow::findPlugin(const QString &id) const {
    for (const QString &dir : linkedPlugins()) {
        const PluginManifest m = PluginManifest::load(dir, nullptr);
        if (m.isValid() && m.id == id) return m;
    }
    for (const PluginManifest &m : pluginStore().installed())
        if (m.id == id) return m;
    return PluginManifest();
}

QString MainWindow::pluginPython() const {
    QString python = settings_.toolsPython();
    if (python.isEmpty()) python = pythonEdit_->text().trimmed();
    if (python.isEmpty()) python = defaultPython_;
    return DebugSession::interpreterPath(python);
}

bool MainWindow::pluginRunning(const QString &id) const {
    for (PluginTab *t : pluginTabs()) {
        const auto state = t->client()->state();
        if (t->plugin().id == id &&
            (state == JsonRpcProcess::State::Starting || state == JsonRpcProcess::State::Ready))
            return true;
    }
    return false;
}

PluginSetupDialog *MainWindow::pluginSetupDialog() const { return pluginSetup_; }

QWidget *MainWindow::pluginDialogParent() {
    // Over the manager, or it would open behind it.
    if (pluginManager_ && pluginManager_->isVisible()) return pluginManager_;
    return this;
}

PluginSetupDialog *MainWindow::newPluginSetup(PluginSetupDialog *d) {
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setTerminalStyler([this](TerminalTab *t) { applyTerminalColors(t); });
    // Its files and packages are in use while it runs; Windows will not even
    // move them then.
    const PluginManifest m = d->request().plugin;
    d->setBefore([this, m](QString *error) {
        if (!pluginRunning(m.id)) return true;
        *error = tr("Close the %1 tab first: what it runs from is being replaced.").arg(m.name);
        return false;
    });
    connect(d, &QDialog::finished, this, &MainWindow::refreshPluginManager);
    pluginSetup_ = d;
    d->open();
    return d;
}

PluginSetupDialog *MainWindow::installPluginPackages(const PluginManifest &plugin,
                                                     std::function<void()> then) {
    if (pluginSetup_) {
        pluginSetup_->raise();
        return nullptr;
    }
    PluginSetupDialog::Request r;
    r.kind = PluginSetupDialog::Request::Packages;
    r.plugin = plugin;
    r.python = pluginPython();
    const auto state = pluginStore().env(plugin).state;
    if (state == PluginStore::Env::Changed)
        r.note = tr("Its plugin.json asks for other packages than the ones installed.");
    else if (state == PluginStore::Env::Broken)
        r.note = tr("The Python its packages were installed with has gone.");
    auto *d = newPluginSetup(new PluginSetupDialog(pluginStore(), r, pluginDialogParent()));
    if (then) connect(d, &QDialog::accepted, this, std::move(then), Qt::QueuedConnection);
    return d;
}

PluginSetupDialog *MainWindow::addPlugin(const QString &from, QString *error) {
    if (pluginSetup_) {
        if (error) *error = tr("Another plugin is being set up.");
        return nullptr;
    }
    const PluginStore store = pluginStore();
    const PluginStore::Staged staged = store.stage(from, pluginPython(), error);
    if (!staged.isValid()) return nullptr;
    PluginSetupDialog::Request r;
    r.plugin = staged.plugin;
    r.python = pluginPython();
    r.install = !store.env(staged.plugin).usable();
    r.oldVersion = PluginManifest::load(store.appDir(staged.plugin.id), nullptr).version;
    QString linked;
    for (const QString &dir : linkedPlugins())
        if (PluginManifest::load(dir, nullptr).id == staged.plugin.id) linked = dir;
    if (!linked.isEmpty())
        r.note = tr("The one linked from %1 is unlinked. Its folder stays as it is.")
                     .arg(QDir::toNativeSeparators(linked));
    auto *d = newPluginSetup(new PluginSetupDialog(store, r, pluginDialogParent()));
    d->setCommit([this, store, staged, linked](QString *why) {
        if (!store.commit(staged, why)) return false;
        if (!linked.isEmpty()) unlinkPlugin(linked);
        return true;
    });
    connect(d, &QDialog::accepted, this, [this, id = staged.plugin.id] { openPlugin(id); },
            Qt::QueuedConnection);
    return d;
}

void MainWindow::addPluginFrom(const QString &path) {
    if (path.isEmpty()) return;
    QString error;
    // No wait cursor. macOS has none of its own, so Qt makes it from a picture,
    // and Qt 6.11.0 and 6.11.1 crash in that on recent macOS (QTBUG-147602).
    // The same goes for Qt::SizeAllCursor and a cursor made from a pixmap.
    if (addPlugin(path, &error)) return;
    QMessageBox box(QMessageBox::Warning, tr("Add Plugin"), error, QMessageBox::Ok, this);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}

void MainWindow::linkPluginDialog() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Link a Plugin's Folder"));
    if (dir.isEmpty() || pluginSetup_) return;
    PluginSetupDialog::Request r;
    QString error;
    r.kind = PluginSetupDialog::Request::Link;
    r.plugin = PluginManifest::load(dir, &error);
    if (!r.plugin.isValid()) {
        QMessageBox box(QMessageBox::Warning, tr("Link Plugin"), error, QMessageBox::Ok, this);
        box.setTextFormat(Qt::PlainText);
        box.exec();
        return;
    }
    r.python = pluginPython();
    r.install = !pluginStore().env(r.plugin).usable();
    auto *d = newPluginSetup(new PluginSetupDialog(pluginStore(), r, pluginDialogParent()));
    d->setCommit([this, dir](QString *why) { return linkPlugin(dir, why); });
    connect(d, &QDialog::accepted, this, [this, id = r.plugin.id] { openPlugin(id); },
            Qt::QueuedConnection);
}

bool MainWindow::removePlugin(const QString &id, bool withData, QString *error) {
    if (pluginRunning(id)) {
        if (error) *error = tr("Close its tab first.");
        return false;
    }
    return pluginStore().remove(id, withData, error);
}

void MainWindow::removePluginDialog(const QString &dir) {
    if (linkedPlugins().contains(dir)) {
        unlinkPlugin(dir);
        refreshPluginManager();
        return;
    }
    const PluginManifest m = PluginManifest::load(dir, nullptr);
    QWidget *over = pluginDialogParent();
    QMessageBox box(QMessageBox::Question, tr("Remove Plugin"),
                    tr("Remove %1 %2 and its packages?").arg(m.name, m.version),
                    QMessageBox::NoButton, over);
    box.setTextFormat(Qt::PlainText);
    QAbstractButton *yes = box.addButton(tr("Remove"), QMessageBox::DestructiveRole);
    box.setDefaultButton(box.addButton(QMessageBox::Cancel));
    auto *data = new QCheckBox(tr("Also delete its settings and what it has saved"), &box);
    box.setCheckBox(data);
    box.exec();
    if (box.clickedButton() != yes) return;
    QString error;
    if (!removePlugin(m.id, data->isChecked(), &error)) {
        QMessageBox bad(QMessageBox::Warning, tr("Remove Plugin"), error, QMessageBox::Ok, over);
        bad.setTextFormat(Qt::PlainText);
        bad.exec();
    }
    refreshPluginManager();
}

PluginManager *MainWindow::showPluginManager() {
    if (!pluginManager_) {
        auto *d = new PluginManager(this);
        d->setAttribute(Qt::WA_DeleteOnClose);
        pluginManager_ = d;
        connect(d, &PluginManager::addZip, this, [this] {
            addPluginFrom(QFileDialog::getOpenFileName(this, tr("Add a Plugin from a Zip"),
                                                       QString(), tr("Zip files (*.zip)")));
        });
        connect(d, &PluginManager::addFolder, this, [this] {
            addPluginFrom(QFileDialog::getExistingDirectory(this, tr("Add a Plugin from a Folder")));
        });
        connect(d, &PluginManager::linkFolder, this, &MainWindow::linkPluginDialog);
        connect(d, &PluginManager::openPlugin, this, [this](const QString &id) { openPlugin(id); });
        connect(d, &PluginManager::rebuild, this, [this](const QString &dir) {
            const PluginManifest m = PluginManifest::load(dir, nullptr);
            if (m.isValid()) installPluginPackages(m, {});
        });
        connect(d, &PluginManager::remove, this, &MainWindow::removePluginDialog);
    }
    refreshPluginManager();
    pluginManager_->show();
    pluginManager_->raise();
    pluginManager_->activateWindow();
    return pluginManager_;
}

void MainWindow::refreshPluginManager() {
    if (!pluginManager_) return;
    const PluginStore store = pluginStore();
    QVector<PluginManager::Row> rows;
    QSet<QString> seen;
    for (const QString &dir : linkedPlugins()) {
        PluginManager::Row r;
        r.dir = dir;
        r.linked = true;
        r.plugin = PluginManifest::load(dir, &r.error);
        r.env = store.env(r.plugin);
        seen << r.plugin.id;
        rows << r;
    }
    for (const PluginManifest &m : store.installed()) {
        PluginManager::Row r;
        r.dir = m.dir;
        r.plugin = m;
        r.env = store.env(m);
        r.shadowed = seen.contains(m.id);
        rows << r;
    }
    pluginManager_->setRows(rows);
}

QVector<PluginManifest> MainWindow::plugins(const QString &path) const {
    QVector<PluginManifest> out;
    QSet<QString> seen;
    const auto add = [&](const PluginManifest &m) {
        if (!m.isValid() || seen.contains(m.id)) return;
        seen << m.id;
        if (path.isEmpty() || m.canOpen(path)) out << m;
    };
    for (const QString &dir : linkedPlugins()) add(PluginManifest::load(dir, nullptr));
    for (const PluginManifest &m : pluginStore().installed()) add(m);
    return out;
}

PluginTab *MainWindow::openInPlugin(const QString &id, const QString &path) {
    PluginTab *tab = nullptr;
    for (PluginTab *t : pluginTabs())
        if (t->plugin().id == id && !t->isBusy()) tab = t;
    if (tab) {
        tabs_->setCurrentWidget(tab);
    } else {
        const PluginManifest m = findPlugin(id);
        if (m.isValid() && !pluginStore().env(m).usable()) {
            installPluginPackages(m, [this, id, path] { openInPlugin(id, path); });
            return nullptr;
        }
        tab = openPlugin(id);
    }
    if (!tab) return nullptr;
    tab->openFile(path);
    if (EditorWidget *ed = editorForPath(path); ed && ed->isModified())
        statusBar()->showMessage(tr("%1 has unsaved changes; %2 shows it as it was last saved")
                                     .arg(QFileInfo(path).fileName(), tab->plugin().name), 8000);
    return tab;
}

PluginTab *MainWindow::openPlugin(const QString &id) {
    const PluginManifest m = findPlugin(id);
    if (!m.isValid()) return nullptr;
    const PluginStore store = pluginStore();
    if (!store.env(m).usable()) {
        installPluginPackages(m, [this, id] { openPlugin(id); });
        return nullptr;
    }
    const auto findPython = [this, store](const PluginManifest &now, QString *why) {
        const PluginStore::Env e = store.env(now);
        if (e.state == PluginStore::Env::NotNeeded) return pluginPython();
        if (!e.usable() && why)
            *why = tr("%1's packages: %2.").arg(now.name, PluginStore::describe(e));
        return e.python;
    };
    auto *tab = new PluginTab({m, QString(), store.dataDir(m.id),
                               project_ ? project_->root() : QString(), findPython},
                              {grammar_.get(), palette_, editorFont(), terminalFont(), dark_}, tabs_);
    connect(tab, &PluginTab::packagesNeeded, this, [this, tab = QPointer<PluginTab>(tab)] {
        installPluginPackages(tab->plugin(), [tab] {
            if (tab) tab->start();
        });
    });
    connect(tab, &PluginTab::titleChanged, this, [this, tab] { updatePluginTab(tab); });
    connect(tab, &PluginTab::busyChanged, this, [this, tab] { updatePluginTab(tab); });
    connect(tab, &PluginTab::trafficText, this, &MainWindow::appendLog);
    connect(tab, &PluginTab::openFileRequested, this,
            [this](const QString &path, int line, bool *opened) {
                // Opened in the editor, never run. A name alone would be
                // taken against pybenchide's own folder.
                if (!QFileInfo(path).isAbsolute() || !QFileInfo(path).isFile()) return;
                EditorWidget *ed = openPath(path);
                *opened = ed != nullptr;
                if (ed) showPosition(ed, ed->document()->clamp({std::max(0, line - 1), 0}));
            });
    tab->setTrafficLogged(trafficAct_ && trafficAct_->isChecked());
    const int index = tabs_->addTab(tab, literal(tab->title()));
    updatePluginTab(tab);
    tabs_->setCurrentIndex(index);
    tab->setFocus(Qt::OtherFocusReason);  // for the part its plugin gives it to
    tab->start();
    return tab;
}

void MainWindow::updatePluginTab(PluginTab *tab) {
    const int i = tabs_->indexOf(tab);
    if (i < 0) return;
    tabs_->setTabText(i, literal(tab->title()) + (tab->showsBusy() ? QStringLiteral(" \u25cf") : QString()));
    tabs_->setTabToolTip(i, tr("%1 %2, a plugin").arg(tab->plugin().name, tab->plugin().version));
}

QList<PluginTab *> MainWindow::pluginTabs() const {
    QList<PluginTab *> out;
    for (int i = 0; tabs_ && i < tabs_->count(); ++i)
        if (auto *t = qobject_cast<PluginTab *>(tabs_->widget(i))) out << t;
    return out;
}

PluginTab *MainWindow::currentPluginTab() const {
    return qobject_cast<PluginTab *>(tabs_->currentWidget());
}

bool MainWindow::mayClosePlugins(const QList<PluginTab *> &tabs) {
    QStringList busy;
    for (PluginTab *t : tabs)
        if (t->isBusy()) busy << t->title();
    if (busy.isEmpty()) return true;
    if (confirmPluginClose_) return confirmPluginClose_(busy);
    QMessageBox box(QMessageBox::Question, tr("Still working"),
                    tr("Close %1? What it is doing, or has open, ends.").arg(busy.join(", ")),
                    QMessageBox::Close | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::Cancel);
    return box.exec() == QMessageBox::Close;
}

void MainWindow::forceClosePlugin(PluginTab *tab) {
    tabs_->removeTab(tabs_->indexOf(tab));
    tab->shutDown();
}

bool MainWindow::closeAnyTabs(const QList<QWidget *> &tabs) {
    QList<EditorWidget *> eds;
    QList<PluginTab *> plugins;
    for (QWidget *w : tabs) {
        if (auto *ed = qobject_cast<EditorWidget *>(w)) eds << ed;
        else if (auto *p = qobject_cast<PluginTab *>(w)) plugins << p;
    }
    // Both asked before either is closed.
    if (!mayClosePlugins(plugins) || !closeTabs(eds)) return false;
    for (PluginTab *p : std::as_const(plugins)) forceClosePlugin(p);
    updateActions();
    updateTitle();
    return true;
}
