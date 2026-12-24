// src/mainwindow_plugins.cpp
//
// MainWindow: View > Plugins, and opening and closing their tabs. Plugins are
// used from the folder they are in (Link Folder), under the venv there or the
// tools venv; adding one, with a venv made for it, is the next step of docs/PLUGINS.md.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include "toolssetup.h"

namespace {

const char *kLinkedKey = "plugins/linked";

// A venv in a linked folder, for a plugin that needs packages.
QString venvPython(const QString &dir) {
    for (const char *venv : {".venv", "venv"}) {
#ifdef Q_OS_WIN
        const QString p = dir + "/" + venv + "/Scripts/python.exe";
#else
        const QString p = dir + "/" + venv + "/bin/python";
#endif
        if (QFileInfo(p).isFile() && QFileInfo(p).isExecutable()) return p;
    }
    return QString();
}

QString literal(QString s) { return s.replace(QLatin1Char('&'), QStringLiteral("&&")); }

}  // namespace

void MainWindow::buildPluginMenu(QMenu *view) {
    pluginMenu_ = view->addMenu(tr("&Plugins"));
    pluginMenu_->setObjectName("pluginMenu");
    // Read when it opens: plugin.json may have been edited since.
    connect(pluginMenu_, &QMenu::aboutToShow, this, &MainWindow::rebuildPluginMenu);
    rebuildPluginMenu();
}

void MainWindow::rebuildPluginMenu() {
    pluginMenu_->clear();
    const QStringList linked = linkedPlugins();
    QMenu *unlink = nullptr;
    for (const QString &dir : linked) {
        QString error;
        const PluginManifest m = PluginManifest::load(dir, &error);
        const QString name = m.isValid() ? m.name : QDir(dir).dirName();
        QAction *a = pluginMenu_->addAction(literal(name), this, [this, id = m.id] { openPlugin(id); });
        a->setObjectName(QStringLiteral("plugin:") + m.id);
        a->setEnabled(m.isValid());
        a->setToolTip(m.isValid() ? m.description : error);
        a->setStatusTip(a->toolTip());
    }
    if (!linked.isEmpty()) pluginMenu_->addSeparator();
    pluginMenu_->addAction(tr("&Link Folder..."), this, [this] { linkPluginDialog(); })
        ->setObjectName("linkPlugin");
    if (!linked.isEmpty()) {
        unlink = pluginMenu_->addMenu(tr("&Unlink"));
        for (const QString &dir : linked)
            unlink->addAction(literal(QDir::toNativeSeparators(dir)), this,
                              [this, dir] { unlinkPlugin(dir); });
    }
    pluginMenu_->setToolTipsVisible(true);
}

QStringList MainWindow::linkedPlugins() const {
    return appState().value(QLatin1String(kLinkedKey)).toStringList();
}

QStringList MainWindow::toolsPluginPackages() const {
    QStringList out;
    bool ssh = false;
    for (const QString &dir : linkedPlugins()) {
        const PluginManifest m = PluginManifest::load(dir, nullptr);
        if (!m.isValid() || !venvPython(m.dir).isEmpty()) continue;
        ssh = ssh || m.id == QLatin1String("ssh");
        out << m.requires_;
    }
    // A linked one's own plugin.json counts over the one compiled in.
    if (!ssh) out = toolssetup::sshPluginRequires() + out;
    out.removeDuplicates();
    return out;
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

void MainWindow::linkPluginDialog() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Link a Plugin's Folder"));
    if (dir.isEmpty()) return;
    QString error;
    const PluginManifest m = PluginManifest::load(dir, &error);
    if (m.isValid()) {
        QMessageBox box(QMessageBox::Warning, tr("Link Plugin"),
                        tr("Link %1 %2?").arg(m.name, m.version), QMessageBox::NoButton, this);
        box.setTextFormat(Qt::PlainText);
        QString more = tr("A plugin is a program. Once its tab is opened, it can do anything you "
                          "can: read and change your files, and use the network. Link only what "
                          "you wrote or trust.");
        if (!m.requires_.isEmpty() && venvPython(m.dir).isEmpty())
            more += QStringLiteral("\n\n") +
                    tr("It needs these packages: %1. If it says they are missing, Help > Set Up "
                       "Python Tools installs them. A venv in its folder is used instead, if "
                       "there is one.")
                        .arg(m.requires_.join(QStringLiteral(", ")));
        box.setInformativeText(more);
        QPushButton *ok = box.addButton(tr("Link"), QMessageBox::AcceptRole);
        box.setDefaultButton(box.addButton(QMessageBox::Cancel));
        box.exec();
        if (box.clickedButton() != ok) return;
        if (linkPlugin(dir, &error)) {
            openPlugin(m.id);
            return;
        }
    }
    QMessageBox::warning(this, tr("Link Plugin"), error);
}

PluginTab *MainWindow::openPlugin(const QString &id) {
    PluginManifest m;
    for (const QString &dir : linkedPlugins()) {
        m = PluginManifest::load(dir, nullptr);
        if (m.isValid() && m.id == id) break;
        m = PluginManifest();
    }
    if (!m.isValid()) return nullptr;
    QString python = venvPython(m.dir);
    if (python.isEmpty()) python = settings_.toolsPython();
    if (python.isEmpty()) python = pythonEdit_->text().trimmed();
    if (python.isEmpty()) python = defaultPython_;
    // Beside settings.json, which the tests move.
    const QString data = QFileInfo(settings_.path()).absolutePath() + "/plugins/" + m.id + "/data";
    auto *tab = new PluginTab({m, DebugSession::interpreterPath(python), data,
                               project_ ? project_->root() : QString()},
                              {grammar_.get(), palette_, editorFont(), terminalFont(), dark_}, tabs_);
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
