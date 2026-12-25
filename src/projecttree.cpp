// src/projecttree.cpp
#include "projecttree.h"

#include <QApplication>
#include <QClipboard>
#include <QAction>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QGuiApplication>
#include <QFile>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>
#include <QTimer>
#include <QTreeWidgetItemIterator>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>

#include "conflictdialog.h"
#include "fsutil.h"
#include "pastedialog.h"
#include "project.h"

namespace {

constexpr int kPathRole = Qt::UserRole + 1;
constexpr int kFolderRole = Qt::UserRole + 2;
constexpr int kStateRole = Qt::UserRole + 3;
constexpr int kPlaceholderRole = Qt::UserRole + 4;  // the row under an unlisted folder
constexpr int kReadableRole = Qt::UserRole + 5;     // its last listing succeeded

enum State { Unlisted = 0, Loading = 1, Listed = 2 };

std::atomic<int> g_lookAheadDelayMs{0};

constexpr Qt::CaseSensitivity kCase =
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    Qt::CaseInsensitive;
#else
    Qt::CaseSensitive;
#endif

QString clean(const QString &p) {
    return p.isEmpty() ? p : QDir::cleanPath(QDir::fromNativeSeparators(p));
}

bool samePath(const QString &a, const QString &b) { return a.compare(b, kCase) == 0; }

bool under(const QString &path, const QString &root) {
    if (root.isEmpty()) return false;
    if (samePath(path, root)) return true;
    const QString r = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
    return path.startsWith(r, kCase);
}

QString pathOf(const QTreeWidgetItem *i) { return i ? i->data(0, kPathRole).toString() : QString(); }
bool isFolder(const QTreeWidgetItem *i) { return i && i->data(0, kFolderRole).toBool(); }
int stateOf(const QTreeWidgetItem *i) { return i->data(0, kStateRole).toInt(); }
bool isPlaceholder(const QTreeWidgetItem *i) { return i->data(0, kPlaceholderRole).toBool(); }

QTreeWidgetItem *placeholderOf(QTreeWidgetItem *item) {
    for (int i = 0; i < item->childCount(); ++i)
        if (isPlaceholder(item->child(i))) return item->child(i);
    return nullptr;
}

void addPlaceholder(QTreeWidgetItem *item) {
    if (placeholderOf(item)) return;
    auto *ph = new QTreeWidgetItem(item);
    ph->setData(0, kPlaceholderRole, true);
    ph->setFlags(Qt::NoItemFlags);
}

// The exclusion list's matching, shared with Find in Files.
using Excluder = fsutil::NameFilter;

QIcon pythonIcon() {
    // A small "py" badge, drawn rather than shipped: one less resource, and it
    // stays sharp at any scale.
    static const QIcon icon = [] {
        QIcon ic;
        for (int scale : {1, 2}) {
            QPixmap pm(16 * scale, 16 * scale);
            pm.setDevicePixelRatio(scale);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x30, 0x69, 0x98));
            p.drawRoundedRect(QRectF(1, 2, 14, 12), 2.5, 2.5);
            QFont f = QApplication::font();
            f.setPixelSize(9);
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor(0xff, 0xd4, 0x3b));
            p.drawText(QRectF(1, 2, 14, 12), Qt::AlignCenter, QStringLiteral("py"));
            p.end();
            ic.addPixmap(pm);
        }
        return ic;
    }();
    return icon;
}

}  // namespace

ProjectTree::ProjectTree(QWidget *parent) : QTreeWidget(parent) {
    setObjectName("projectTree");
    setHeaderHidden(true);
    setRootIsDecorated(true);
    setIndentation(14);
    setUniformRowHeights(true);
    setExpandsOnDoubleClick(true);
    // Shift and Ctrl (Cmd) clicks select several, for cut, copy, delete and
    // dragging. revealPath() goes through setCurrentItem(), which still
    // leaves exactly one row selected.
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setDragEnabled(true);
    setAcceptDrops(true);
    viewport()->setAcceptDrops(true);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::CopyAction);
    setDropIndicatorShown(false);  // a drop goes into a folder, never between rows
    setAutoExpandDelay(700);       // a collapsed folder opens under a hovering drag
    setMinimumWidth(150);
    // A long path scrolls sideways rather than eliding every name in it.
    header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    header()->setStretchLastSection(false);

    m_watcher = new QFileSystemWatcher(this);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &p) {
        if (m_inFlight.contains(p)) {
            m_reloadAgain.insert(p);
            return;
        }
        if (QTreeWidgetItem *it = itemForPath(p)) load(it);
    });

    m_queue = new fileops::OperationQueue(this);
    connect(m_queue, &fileops::OperationQueue::jobFinished, this, &ProjectTree::onJobFinished);

    // The tree's own keys, live only with the focus in it: the Edit menu's
    // Cut / Copy / Paste are WidgetShortcut on the menu, so nothing else
    // claims these while the tree has the focus.
    const auto key = [this](const char *name, const QList<QKeySequence> &keys, auto fn) {
        auto *a = new QAction(this);
        a->setObjectName(QString::fromLatin1(name));
        a->setShortcuts(keys);
        a->setShortcutContext(Qt::WidgetShortcut);
        connect(a, &QAction::triggered, this, fn);
        addAction(a);
    };
    key("treeKeyCut", QKeySequence::keyBindings(QKeySequence::Cut), [this] { copySelection(true); });
    key("treeKeyCopy", QKeySequence::keyBindings(QKeySequence::Copy), [this] { copySelection(false); });
    key("treeKeyPaste", QKeySequence::keyBindings(QKeySequence::Paste), [this] {
        if (selectedPaths().size() > 1) {
            emit statusMessage(tr("Select one folder (or a file in it) to paste into"));
            return;
        }
        paste();
    });
    QList<QKeySequence> del = QKeySequence::keyBindings(QKeySequence::Delete);
#ifdef Q_OS_MACOS
    del << QKeySequence(Qt::CTRL | Qt::Key_Backspace);  // Finder's Cmd+Delete
#endif
    key("treeKeyDelete", del, [this] {
        QStringList sel = selectedPaths();
        sel.removeIf([this](const QString &p) { return samePath(p, m_root); });
        if (!sel.isEmpty()) askTrash(sel);
    });
    // F2 everywhere, Shift+F6 as in PyCharm.
    key("treeKeyRename", {QKeySequence(Qt::Key_F2), QKeySequence(Qt::SHIFT | Qt::Key_F6)}, [this] {
        const QStringList sel = selectedPaths();
        if (sel.size() > 1)
            emit statusMessage(tr("Select one item to rename"));
        else if (sel.size() == 1 && !samePath(sel.first(), m_root))
            askRename(sel.first());
    });

    connect(this, &QTreeWidget::itemExpanded, this, &ProjectTree::onExpanded);
    connect(this, &QTreeWidget::itemCollapsed, this, &ProjectTree::onCollapsed);
    // Double-click (or Enter) on a file opens it; on a folder, Qt's own
    // expand-on-double-click does the work.
    connect(this, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *i) {
        if (i && !isFolder(i) && !isPlaceholder(i)) emit fileOpenRequested(pathOf(i));
    });
}

void ProjectTree::setLookAheadDelayForTests(int ms) { g_lookAheadDelayMs = ms; }

bool ProjectTree::isPython(const QString &path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("py") || suffix == QLatin1String("pyw");
}

void ProjectTree::setRoot(const QString &root, const QStringList &exclude,
                          const QStringList &expanded) {
    const QStringList watched = m_watcher->directories();
    if (!watched.isEmpty()) m_watcher->removePaths(watched);
    m_revealTarget.clear();
    clear();
    m_root = clean(root);
    m_exclude = exclude;
    m_restoreExpanded.clear();
    for (const QString &e : expanded) m_restoreExpanded.insert(clean(e));
    if (m_root.isEmpty()) return;

    QTreeWidgetItem *top = makeItem(m_root, QFileInfo(m_root).fileName(), true, true);
    QFont bold = font();
    bold.setBold(true);
    top->setFont(0, bold);
    addTopLevelItem(top);
    top->setExpanded(true);  // lists it
}

QTreeWidgetItem *ProjectTree::makeItem(const QString &path, const QString &name, bool dir,
                                       bool hasKids) {
    static const QIcon folderIcon = QFileIconProvider().icon(QFileIconProvider::Folder);
    static const QIcon fileIcon = QFileIconProvider().icon(QFileIconProvider::File);
    auto *it = new QTreeWidgetItem({name});
    it->setData(0, kPathRole, path);
    it->setData(0, kFolderRole, dir);
    it->setToolTip(0, QDir::toNativeSeparators(path));
    if (dir) {
        it->setIcon(0, folderIcon);
        it->setData(0, kStateRole, Unlisted);
        if (hasKids) addPlaceholder(it);
    } else {
        it->setIcon(0, isPython(path) ? pythonIcon() : fileIcon);
    }
    return it;
}

// --- listing ------------------------------------------------------------------

ProjectTree::Listing ProjectTree::list(const QString &path, const QStringList &exclude) {
    // Runs on a worker thread: QDir and QFileInfo only, no widgets.
    Listing l;
    l.path = path;
    const QDir dir(path);
    if (!dir.exists() || !QFileInfo(path).isReadable()) return l;
    l.ok = true;

    const Excluder ex(exclude);
    const QFileInfoList kids = dir.entryInfoList(
        QDir::Dirs | QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
        QDir::NoSort);
    for (const QFileInfo &k : kids) {
        if (ex.matches(k.fileName())) continue;
        l.entries.append({k.fileName(), k.isDir(), k.isDir()});
    }
    std::sort(l.entries.begin(), l.entries.end(), [](const Entry &a, const Entry &b) {
        if (a.dir != b.dir) return a.dir;
        return fsutil::naturalCompare(a.name, b.name) < 0;
    });
    return l;
}

void ProjectTree::lookAhead(Listing &l, const QStringList &exclude) {
    if (const int ms = g_lookAheadDelayMs.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    const Excluder ex(exclude);
    const QString base = l.path.endsWith(QLatin1Char('/')) ? l.path : l.path + QLatin1Char('/');
    for (Entry &e : l.entries) {
        if (!e.dir) continue;
        // Anything visible inside? Stops at the first, so a big folder costs
        // one entry -- unless everything in it is excluded, and then a bounded
        // number before assuming yes.
        QDirIterator it(base + e.name,
                        QDir::Dirs | QDir::Files | QDir::Hidden | QDir::System |
                            QDir::NoDotAndDotDot);
        bool any = false;
        for (int n = 0; it.hasNext() && n < 2000; ++n) {
            it.next();
            if (!ex.matches(it.fileName())) {
                any = true;
                break;
            }
            if (n == 1999) any = true;
        }
        e.hasKids = any;
    }
    l.complete = true;
}

void ProjectTree::load(QTreeWidgetItem *item) {
    if (!isFolder(item)) return;
    const QString path = pathOf(item);
    item->setData(0, kStateRole, Loading);
    if (QTreeWidgetItem *ph = placeholderOf(item)) ph->setText(0, tr("Loading..."));
    if (m_inFlight.contains(path)) return;  // already on its way; applies to this row too
    m_inFlight.insert(path);

    QPointer<ProjectTree> self(this);
    const QStringList exclude = m_exclude;
    // Detached, as in anyfileqt: a listing stuck on a dead mount is abandoned
    // at exit rather than waited for. Delivered through the application
    // object; the QPointer is checked on the UI thread.
    std::thread([self, path, exclude] {
        Listing l = list(path, exclude);
        const auto post = [self](const Listing &copy) {
            QCoreApplication *app = QCoreApplication::instance();
            if (!app) return;
            QMetaObject::invokeMethod(
                app,
                [self, copy] {
                    if (self) self->applyListing(copy);
                },
                Qt::QueuedConnection);
        };
        const bool anyDir = std::any_of(l.entries.cbegin(), l.entries.cend(),
                                        [](const Entry &e) { return e.dir; });
        if (!l.ok || !anyDir) {
            l.complete = true;
            post(l);
            return;
        }
        post(l);  // the names, now
        lookAhead(l, exclude);
        post(l);  // and the arrows
    }).detach();
}

void ProjectTree::refresh(const QString &dir) {
    QTreeWidgetItem *it = itemForPath(clean(dir));
    if (it && isFolder(it) && stateOf(it) != Unlisted) load(it);
}

void ProjectTree::applyListing(const Listing &l) {
    if (l.complete) m_inFlight.remove(l.path);
    QTreeWidgetItem *row = nullptr;
    for (QTreeWidgetItemIterator it(this); *it; ++it)
        if (isFolder(*it) && pathOf(*it) == l.path && stateOf(*it) != Unlisted) {
            row = *it;
            break;
        }
    if (row) {
        merge(row, l);
        row->setData(0, kStateRole, Listed);
        row->setData(0, kReadableRole, l.ok);
    }
    if (l.complete && m_reloadAgain.remove(l.path) && row) load(row);
    syncWatches();
    continueReveal();
}

void ProjectTree::merge(QTreeWidgetItem *item, const Listing &l) {
    delete placeholderOf(item);

    QHash<QString, QTreeWidgetItem *> have;
    for (int i = 0; i < item->childCount(); ++i)
        have.insert(item->child(i)->text(0), item->child(i));

    // Gone first -- or changed kind, a file replaced by a folder of the same
    // name -- so what remains is already in the new order.
    QHash<QString, bool> want;
    for (const Entry &e : l.entries) want.insert(e.name, e.dir);
    for (auto it = have.begin(); it != have.end();) {
        const auto w = want.constFind(it.key());
        if (w == want.cend() || w.value() != isFolder(it.value())) {
            delete it.value();
            it = have.erase(it);
        } else {
            ++it;
        }
    }

    const QString base = l.path.endsWith(QLatin1Char('/')) ? l.path : l.path + QLatin1Char('/');
    QVector<QTreeWidgetItem *> toExpand;
    for (int i = 0; i < l.entries.size(); ++i) {
        const Entry &e = l.entries.at(i);
        QTreeWidgetItem *row = have.value(e.name);
        if (!row) {
            row = makeItem(base + e.name, e.name, e.dir, e.hasKids);
            item->insertChild(i, row);
        } else {
            if (item->indexOfChild(row) != i) {
                item->takeChild(item->indexOfChild(row));
                item->insertChild(i, row);
            }
            // An unlisted folder only knows whether to show an arrow, and
            // only once the look-ahead has run.
            if (e.dir && l.complete && stateOf(row) == Unlisted) {
                if (e.hasKids)
                    addPlaceholder(row);
                else
                    delete placeholderOf(row);
            }
        }
        if (e.dir && !m_restoreExpanded.isEmpty() && m_restoreExpanded.remove(pathOf(row)))
            toExpand.append(row);
    }
    // After the rows are in place: expanding starts a listing of its own.
    for (QTreeWidgetItem *r : toExpand) r->setExpanded(true);
}

void ProjectTree::onExpanded(QTreeWidgetItem *item) {
    if (!isFolder(item)) return;
    // A folder listed earlier and collapsed since was not watched meanwhile;
    // listing it again brings it up to date without collapsing anything.
    if (stateOf(item) == Unlisted ||
        (stateOf(item) == Listed && !m_watcher->directories().contains(pathOf(item))))
        load(item);
    else
        syncWatches();
}

void ProjectTree::onCollapsed(QTreeWidgetItem *) {
    if (!m_syncing) syncWatches();
}

void ProjectTree::syncWatches() {
    QSet<QString> want;
    for (QTreeWidgetItemIterator it(this); *it; ++it)
        if (isFolder(*it) && (*it)->isExpanded() && stateOf(*it) == Listed &&
            (*it)->data(0, kReadableRole).toBool())
            want.insert(pathOf(*it));
    const QStringList now = m_watcher->directories();
    QStringList drop;
    for (const QString &p : now)
        if (!want.remove(p)) drop.append(p);
    if (!drop.isEmpty()) m_watcher->removePaths(drop);
    if (!want.isEmpty()) m_watcher->addPaths(QStringList(want.cbegin(), want.cend()));
}

QStringList ProjectTree::expandedPaths() const {
    QStringList out;
    for (QTreeWidgetItemIterator it(const_cast<ProjectTree *>(this)); *it; ++it)
        if (isFolder(*it) && (*it)->parent() && (*it)->isExpanded()) out << pathOf(*it);
    // Still waiting to be listed: keep them, or a save made before the tree
    // finished loading would forget them.
    for (const QString &p : m_restoreExpanded) out << p;
    return out;
}

// --- following the editor -----------------------------------------------------

void ProjectTree::revealPath(const QString &path) {
    const QString target = clean(path);
    if (currentItem() && samePath(pathOf(currentItem()), target)) {
        m_revealTarget.clear();
        return;
    }
    m_revealTarget = target;
    continueReveal();
}

void ProjectTree::continueReveal() {
    if (m_revealTarget.isEmpty()) return;
    const QString target = m_revealTarget;
    const auto select = [this](QTreeWidgetItem *i) {
        m_syncing = true;
        setCurrentItem(i);
        if (i) scrollToItem(i);
        m_syncing = false;
    };
    QTreeWidgetItem *item = topLevelItem(0);
    if (!item || !under(target, pathOf(item))) {
        m_revealTarget.clear();
        select(nullptr);
        return;
    }
    for (;;) {
        if (samePath(pathOf(item), target)) {
            m_revealTarget.clear();
            select(item);
            return;
        }
        if (!isFolder(item)) break;
        if (stateOf(item) != Listed) {
            // Listed first; applyListing() calls back in here.
            if (!item->isExpanded())
                item->setExpanded(true);
            else if (stateOf(item) == Unlisted)
                load(item);
            return;
        }
        QTreeWidgetItem *next = nullptr;
        for (int i = 0; i < item->childCount(); ++i)
            if (under(target, pathOf(item->child(i)))) next = item->child(i);
        if (!next) break;  // excluded, or gone
        item->setExpanded(true);
        item = next;
    }
    m_revealTarget.clear();
    select(nullptr);
}

QString ProjectTree::currentPath() const {
    return currentItem() ? pathOf(currentItem()) : QString();
}

QTreeWidgetItem *ProjectTree::itemForPath(const QString &path) const {
    const QString p = clean(path);
    for (QTreeWidgetItemIterator it(const_cast<ProjectTree *>(this)); *it; ++it)
        if (!isPlaceholder(*it) && samePath(pathOf(*it), p)) return *it;
    return nullptr;
}

QStringList ProjectTree::childNames(QTreeWidgetItem *item) const {
    QStringList out;
    if (!item) return out;
    for (int i = 0; i < item->childCount(); ++i)
        if (!isPlaceholder(item->child(i))) out.append(item->child(i)->text(0));
    return out;
}

// --- file operations ----------------------------------------------------------

namespace {

bool validName(const QString &name, QString *error) {
    const QString n = name.trimmed();
    if (n.isEmpty() || n == "." || n == ".." || n.contains(QLatin1Char('/')) ||
        n.contains(QLatin1Char('\\'))) {
        if (error) *error = QObject::tr("not a valid name: %1").arg(name);
        return false;
    }
    return true;
}

}  // namespace

QString ProjectTree::createFile(const QString &dir, const QString &name, QString *error) {
    if (!validName(name, error)) return {};
    const QString path = clean(dir) + QLatin1Char('/') + name.trimmed();
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        if (error) *error = tr("cannot create %1: %2").arg(path, f.errorString());
        return {};
    }
    f.close();
    refresh(dir);
    return path;
}

QString ProjectTree::createFolder(const QString &dir, const QString &name, QString *error) {
    if (!validName(name, error)) return {};
    const QString path = clean(dir) + QLatin1Char('/') + name.trimmed();
    if (QFileInfo::exists(path) || !QDir().mkdir(path)) {
        if (error) *error = tr("cannot create folder %1").arg(path);
        return {};
    }
    refresh(dir);
    return path;
}

QString ProjectTree::renamePath(const QString &path, const QString &newName, QString *error) {
    if (!validName(newName, error)) return {};
    const QString from = clean(path);
    const QString parent = QFileInfo(from).absolutePath();
    const QString to = parent + QLatin1Char('/') + newName.trimmed();
    if (samePath(from, to)) return to;
    // A case-only rename on a case-insensitive disk is the same file, so
    // exists() says yes; anything else already there is a clash.
    if (QFileInfo::exists(to) && from.compare(to, Qt::CaseInsensitive) != 0) {
        if (error) *error = tr("%1 already exists").arg(to);
        return {};
    }
    if (!QDir().rename(from, to)) {
        if (error) *error = tr("cannot rename %1").arg(from);
        return {};
    }
    refresh(parent);
    emit pathRenamed(from, to);
    return to;
}

bool ProjectTree::trashPath(const QString &path, QString *error) {
    const QString p = clean(path);
    if (samePath(p, m_root)) {
        if (error) *error = tr("the project folder itself cannot be deleted here");
        return false;
    }
    if (!QFile::moveToTrash(p)) {
        if (error) *error = tr("cannot move %1 to the trash").arg(p);
        return false;
    }
    refresh(QFileInfo(p).absolutePath());
    emit pathRemoved(p);
    return true;
}

// --- context menu -------------------------------------------------------------

QString ProjectTree::targetDir(QTreeWidgetItem *item) const {
    if (!item) return m_root;
    return isFolder(item) ? pathOf(item) : QFileInfo(pathOf(item)).absolutePath();
}

QMenu *ProjectTree::buildContextMenu(QTreeWidgetItem *item) {
    auto *menu = new QMenu(this);
    if (item && isPlaceholder(item)) item = nullptr;
    const QString path = item ? pathOf(item) : m_root;
    const bool file = item && !isFolder(item);
    const QString name = QFileInfo(path).fileName();

    // What the menu acts on: the whole selection when the row clicked is
    // part of it, otherwise that row alone (or the root, on empty space).
    QStringList targets;
    if (item && item->isSelected()) targets = selectedPaths();
    if (targets.isEmpty()) targets = {path};
    const bool many = targets.size() > 1;
    QStringList movable = targets;
    movable.removeIf([this](const QString &p) { return samePath(p, m_root); });

    if (!many) {
        if (file) {
            if (isPython(path)) {
                // A package's __main__.py starts as its module: "Run 'sc2'".
                const QString module = Project::moduleFor(m_root, path);
                const QString label = module.isEmpty() ? name : module;
                QAction *run = menu->addAction(tr("Run '%1'").arg(label), this,
                                               [this, path] { emit runRequested(path); });
                run->setObjectName("treeRun");
                QAction *dbg = menu->addAction(tr("Debug '%1'").arg(label), this,
                                               [this, path] { emit debugRequested(path); });
                dbg->setObjectName("treeDebug");
                if (!module.isEmpty()) {
                    run->setToolTip(QStringLiteral("python -m %1").arg(module));
                    dbg->setToolTip(QStringLiteral("python -m %1").arg(module));
                }
            }
            menu->addAction(tr("Open"), this, [this, path] { emit fileOpenRequested(path); })
                ->setObjectName("treeOpen");
            if (m_opensElsewhere && m_opensElsewhere(path))
                menu->addAction(tr("Open in Editor"), this,
                                [this, path] { emit editorRequested(path); })
                    ->setObjectName("treeOpenEditor");
            if (m_openIn) m_openIn(menu, path);
            menu->addAction(tr("Open with System App"), this, [this, path] {
                if (!fsutil::openWithSystem(path))
                    emit errorOccurred(tr("no application opened %1")
                                           .arg(QDir::toNativeSeparators(path)));
            })->setObjectName("treeOpenSystem");
            menu->addSeparator();
        }
        // New goes into the folder clicked, or the folder of the file
        // clicked. Not offered for several items: there is no one folder.
        const QString dir = targetDir(item);
        menu->addAction(tr("New File..."), this, [this, dir] { askNewFile(dir); })
            ->setObjectName("treeNewFile");
        menu->addAction(tr("New Folder..."), this, [this, dir] { askNewFolder(dir); })
            ->setObjectName("treeNewFolder");
        menu->addSeparator();
    } else {
        // Several: Open opens every file among them; Run, Debug and New are
        // for one item and are left out.
        QStringList files;
        for (const QString &p : targets)
            if (!QFileInfo(p).isDir()) files << p;
        if (!files.isEmpty()) {
            menu->addAction(files.size() == 1 ? tr("Open") : tr("Open %1 Files").arg(files.size()),
                            this, [this, files] {
                                for (const QString &f : files) emit fileOpenRequested(f);
                            })
                ->setObjectName("treeOpen");
            menu->addSeparator();
        }
    }

    QAction *cut = menu->addAction(tr("Cut"), this, [this, movable] {
        QApplication::clipboard()->setMimeData(fileops::makeClipboardData(movable, true));
    });
    cut->setObjectName("treeCut");
    cut->setShortcut(QKeySequence::Cut);  // shown, not bound: the tree's own key does it
    cut->setEnabled(!movable.isEmpty());
    QAction *copy = menu->addAction(tr("Copy"), this, [this, targets] {
        QApplication::clipboard()->setMimeData(fileops::makeClipboardData(targets, false));
    });
    copy->setObjectName("treeCopy");
    copy->setShortcut(QKeySequence::Copy);
    if (!many) {
        // Into the folder clicked, or the clicked file's folder. The dialog
        // shows where, and the folder can still be changed there.
        const QString dir = targetDir(item);
        QAction *pasteAct = menu->addAction(tr("Paste"), this, [this, dir] { paste(dir); });
        pasteAct->setObjectName("treePaste");
        pasteAct->setShortcut(QKeySequence::Paste);
        pasteAct->setEnabled(canPaste());
    }

    if (!movable.isEmpty()) {
        menu->addSeparator();
        if (!many) {
            const QString one = movable.first();
            menu->addAction(tr("Duplicate"), this, [this, one] { duplicatePath(one); })
                ->setObjectName("treeDuplicate");
            QAction *ren = menu->addAction(tr("Rename..."), this, [this, one] { askRename(one); });
            ren->setObjectName("treeRename");
            ren->setShortcut(QKeySequence(Qt::Key_F2));
        }
        QAction *del = menu->addAction(
            many ? tr("Delete %1 Items").arg(movable.size()) : tr("Delete"), this,
            [this, movable] { askTrash(movable); });
        del->setObjectName("treeDelete");
        del->setShortcut(QKeySequence::Delete);
    }
    menu->addSeparator();
    menu->addAction(many ? tr("Copy Paths") : tr("Copy Path"), this, [targets] {
        QStringList native;
        for (const QString &p : targets) native << QDir::toNativeSeparators(p);
        QApplication::clipboard()->setText(native.join(QLatin1Char('\n')));
    })->setObjectName("treeCopyPath");
    if (!many)
        menu->addAction(tr("Reveal in %1").arg(fsutil::fileManagerName()), this, [this, path] {
            if (!fsutil::revealInFileManager(path))
                emit errorOccurred(tr("could not open %1").arg(fsutil::fileManagerName()));
        })->setObjectName("treeReveal");
    return menu;
}

void ProjectTree::contextMenuEvent(QContextMenuEvent *event) {
    if (m_root.isEmpty()) return;
    // QAbstractScrollArea hands the viewport's event on with viewport
    // coordinates, which is what itemAt() wants.
    QTreeWidgetItem *item = itemAt(event->pos());
    // A right-click inside the selection keeps it, so the menu acts on all
    // of it; anywhere else it selects the row clicked, as in every file
    // manager.
    if (item && !item->isSelected()) setCurrentItem(item);
    QMenu *menu = buildContextMenu(item);
    menu->exec(event->globalPos());
    menu->deleteLater();
}

void ProjectTree::askNewFile(const QString &dir) {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New File"),
                                               tr("Name (in %1):").arg(QFileInfo(dir).fileName()),
                                               QLineEdit::Normal, QStringLiteral(".py"), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    QString err;
    const QString p = createFile(dir, name, &err);
    if (p.isEmpty()) {
        emit errorOccurred(err);
        return;
    }
    revealPath(p);
    emit fileOpenRequested(p);
}

void ProjectTree::askNewFolder(const QString &dir) {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New Folder"),
                                               tr("Name (in %1):").arg(QFileInfo(dir).fileName()),
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    QString err;
    const QString p = createFolder(dir, name, &err);
    if (p.isEmpty())
        emit errorOccurred(err);
    else
        revealPath(p);
}

void ProjectTree::askRename(const QString &path) {
    const QFileInfo fi(path);
    const QString old = fi.fileName();
    QInputDialog dlg(this);
    dlg.setObjectName("renameDialog");
    dlg.setWindowTitle(fi.isDir() ? tr("Rename Folder") : tr("Rename File"));
    dlg.setLabelText(tr("New name:"));
    dlg.setTextValue(old);
    // The stem selected, as PyCharm does: typing keeps the extension. Set
    // after show(), when the dialog's line edit has selected everything.
    QTimer::singleShot(0, &dlg, [&dlg, old, dir = fi.isDir()] {
        if (auto *le = dlg.findChild<QLineEdit *>())
            le->setSelection(0, int(fileops::splitName(old, dir).base.size()));
    });
    if (dlg.exec() != QDialog::Accepted) return;
    const QString name = dlg.textValue();
    if (name.trimmed().isEmpty() || name == old) return;
    QString err;
    const QString p = renamePath(path, name, &err);
    if (p.isEmpty())
        emit errorOccurred(err);
    else
        revealPath(p);
}

void ProjectTree::askTrash(const QStringList &paths) {
    if (paths.isEmpty()) return;
    QString q = paths.size() == 1
                    ? tr("Move %1 to the trash?").arg(QFileInfo(paths.first()).fileName())
                    : tr("Move these %1 items to the trash?").arg(paths.size());
    // Open tabs with unsaved edits close with them, and the edits are lost:
    // the trash holds the file as last saved. Said before, not after.
    const QStringList unsaved = m_unsavedQuery ? m_unsavedQuery(paths) : QStringList();
    QMessageBox::Icon icon = QMessageBox::Question;
    if (!unsaved.isEmpty()) {
        QStringList names;
        for (const QString &u : unsaved) names << QFileInfo(u).fileName();
        q += QStringLiteral("\n\n") +
             tr("%n open file(s) with unsaved changes will be closed and the changes lost: %1",
                nullptr, int(unsaved.size()))
                 .arg(names.join(QStringLiteral(", ")));
        icon = QMessageBox::Warning;
    }
    QMessageBox box(icon, tr("Delete"), q, QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("deleteConfirm");
    box.setDefaultButton(QMessageBox::Cancel);
    if (m_confirmForTests) {
        m_lastConfirmText = q;
        if (!m_confirmForTests()) return;
    } else if (box.exec() != QMessageBox::Yes) {
        return;
    }
    for (const QString &p : paths) {
        QString err;
        if (!trashPath(p, &err)) emit errorOccurred(err);
    }
}

// --- copy, move, clipboard ----------------------------------------------------

QStringList ProjectTree::selectedPaths() const {
    QStringList all;
    // Tree order, not the order of selection.
    for (QTreeWidgetItemIterator it(const_cast<ProjectTree *>(this), QTreeWidgetItemIterator::Selected);
         *it; ++it)
        if (!isPlaceholder(*it)) all.append(pathOf(*it));
    QStringList out;
    for (const QString &p : all) {
        bool inside = false;
        for (const QString &q : all)
            if (!samePath(p, q) && under(p, q)) {
                inside = true;
                break;
            }
        if (!inside) out.append(p);
    }
    return out;
}

void ProjectTree::copySelection(bool cut) {
    QStringList sel = selectedPaths();
    // The project folder can be copied out but not cut: a move would take
    // the project out from under the window.
    if (cut) sel.removeIf([this](const QString &p) { return samePath(p, m_root); });
    if (sel.isEmpty()) return;
    QApplication::clipboard()->setMimeData(fileops::makeClipboardData(sel, cut));
}

bool ProjectTree::canPaste() const {
    return !m_root.isEmpty() &&
           !fileops::readClipboardData(QApplication::clipboard()->mimeData()).paths.isEmpty();
}

void ProjectTree::paste(const QString &dir) {
    if (m_root.isEmpty()) return;
    const QString d = dir.isEmpty() ? targetDir(currentItem()) : clean(dir);
    const fileops::ClipboardFiles f =
        fileops::readClipboardData(QApplication::clipboard()->mimeData());
    if (f.paths.isEmpty()) return;
    PasteDialog dlg(f.paths, d, f.cut, this);
    if (dlg.exec() != QDialog::Accepted) return;
    pasteTo(dlg.destDir(), dlg.newName());
}

fileops::FileJob *ProjectTree::pasteTo(const QString &dir, const QString &newName) {
    const QMimeData *md = QApplication::clipboard()->mimeData();
    const fileops::ClipboardFiles f = fileops::readClipboardData(md);
    if (f.paths.isEmpty() || dir.isEmpty()) return nullptr;
    fileops::FileJob *job = transfer(f.cut ? fileops::OpKind::Move : fileops::OpKind::Copy,
                                     f.paths, dir, f.paths.size() == 1 ? newName : QString());
    if (job && f.cut) m_cutJobs.insert(job);
    return job;
}

fileops::FileJob *ProjectTree::duplicatePath(const QString &path) {
    const QFileInfo fi(path);
    if (samePath(clean(path), m_root) || !fileops::pathExists(path)) return nullptr;
    const QString dir = fi.absolutePath();
    return transfer(fileops::OpKind::Copy, {path}, dir,
                    fileops::copyName(dir, fi.fileName(), fi.isDir()));
}

fileops::FileJob *ProjectTree::transfer(fileops::OpKind kind, const QStringList &sources,
                                        const QString &destDir, const QString &newName) {
    const QString dest = clean(destDir);
    if (m_root.isEmpty() || sources.isEmpty() || dest.isEmpty()) return nullptr;
    QStringList src;
    for (const QString &p : sources) src.append(clean(p));
    if (kind == fileops::OpKind::Move) {
        if (std::any_of(src.cbegin(), src.cend(), [this](const QString &p) { return samePath(p, m_root); })) {
            emit errorOccurred(tr("the project folder itself cannot be moved here"));
            return nullptr;
        }
    }
    // Into the folder it is already in, under its own name: nothing to do
    // for a move. A copy there is allowed (" - Copy"), and so is anything
    // with a new name.
    const bool renamed = src.size() == 1 && !newName.isEmpty() &&
                         newName != QFileInfo(src.first()).fileName();
    if (!renamed) {
        bool intoSelf = false;
        for (const QString &p : src)
            if (samePath(dest, p) || under(dest, p)) intoSelf = true;
        if (intoSelf) {
            emit errorOccurred(tr("a folder cannot go inside itself"));
            return nullptr;
        }
        if (kind == fileops::OpKind::Move && fileops::isPointlessDrop(src, dest)) return nullptr;
    }
    fileops::FileJob *job = m_queue->enqueue(kind, src, dest, renamed ? newName : QString());
    // Queued: the job emits from its worker, and the dialog runs here.
    connect(job, &fileops::FileJob::conflict, this,
            [this, job](const fileops::ConflictInfo &ci) { onConflict(job, ci); },
            Qt::QueuedConnection);
    const QString what = job->description();
    connect(job, &fileops::FileJob::progress, this, [this, what](const fileops::JobProgress &p) {
        if (p.phase == fileops::JobProgress::Working && p.itemsTotal > 1)
            emit statusMessage(tr("%1: %2 of %3").arg(what).arg(p.itemsDone).arg(p.itemsTotal));
    });
    return job;
}

void ProjectTree::onConflict(fileops::FileJob *job, const fileops::ConflictInfo &info) {
    if (m_conflictHandler) {
        job->answerConflict(m_conflictHandler(info), false);
        return;
    }
    fileops::ConflictDialog dlg(info, this);
    if (dlg.exec() == QDialog::Accepted)
        job->answerConflict(dlg.choice(), dlg.applyToAll());
    else
        job->answerConflict(fileops::ConflictChoice::Cancel, false);
}

void ProjectTree::onJobFinished(fileops::FileJob *job, const fileops::JobResult &result) {
    if (m_cutJobs.remove(job)) {
        // A cut is spent once pasted: the originals are gone, and a second
        // paste would fail on every file. Only if the clipboard still holds
        // that same cut, not something copied since.
        QClipboard *cb = QApplication::clipboard();
        const fileops::ClipboardFiles now = fileops::readClipboardData(cb->mimeData());
        if (now.cut && now.paths == job->sources()) cb->clear();
    }
    // The watcher sees expanded folders change on its own; these refreshes
    // cover collapsed ones whose arrow should appear or go.
    refresh(job->destination());
    for (const QString &s : job->sources()) refresh(QFileInfo(s).absolutePath());
    for (const auto &m : result.moved) emit pathRenamed(m.first, m.second);

    if (!result.errors.isEmpty()) {
        const fileops::JobError &e = result.errors.first();
        QString msg = tr("%1: %2 (%3)").arg(job->description(), e.message,
                                            QDir::toNativeSeparators(e.path));
        if (result.errors.size() > 1) msg += tr(", and %1 more").arg(result.errors.size() - 1);
        emit errorOccurred(msg);
    }
    if (result.errors.isEmpty() && !result.cancelled)
        emit statusMessage(job->kind() == fileops::OpKind::Copy
                               ? tr("Copied %n item(s)", nullptr, int(job->sources().size()))
                               : tr("Moved %n item(s)", nullptr, int(job->sources().size())));
    if (!result.created.isEmpty() && under(clean(result.created.first()), m_root))
        revealPath(result.created.first());
    emit transferFinished(result);
}

// --- drag and drop --------------------------------------------------------------

QString ProjectTree::dropDirAt(const QPoint &pos) const {
    if (m_root.isEmpty()) return {};
    QTreeWidgetItem *it = itemAt(pos);
    if (it && isPlaceholder(it)) it = it->parent();
    return targetDir(it);
}

fileops::FileJob *ProjectTree::dropPaths(const QStringList &paths, const QString &dir,
                                         bool internal, Qt::KeyboardModifiers mods) {
    // Qt reports Command as Control and Option as Alt on a Mac.
#ifdef Q_OS_MACOS
    const bool copyKey = mods & Qt::AltModifier;
    const bool moveKey = mods & Qt::ControlModifier;
#else
    const bool copyKey = mods & Qt::ControlModifier;
    const bool moveKey = mods & Qt::ShiftModifier;
#endif
    const bool move = internal ? !copyKey : moveKey;
    if (fileops::isPointlessDrop(paths, dir)) return nullptr;
    return transfer(move ? fileops::OpKind::Move : fileops::OpKind::Copy, paths, dir);
}

void ProjectTree::startDrag(Qt::DropActions) {
    const QStringList sel = selectedPaths();
    if (sel.isEmpty()) return;
    auto *drag = new QDrag(this);
    drag->setMimeData(fileops::makeClipboardData(sel, false));
    if (QTreeWidgetItem *cur = currentItem()) drag->setPixmap(cur->icon(0).pixmap(16, 16));
    // Copy only. A drop here decides copy or move itself (dropEvent) and
    // always reports Copy back; offering Move to a file manager would have it
    // delete the original with no tab, breakpoint or run configuration told.
    drag->exec(Qt::CopyAction, Qt::CopyAction);
}

void ProjectTree::dragEnterEvent(QDragEnterEvent *event) {
    if (!m_root.isEmpty() && event->mimeData()->hasUrls()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void ProjectTree::dragMoveEvent(QDragMoveEvent *event) {
    // The base class for its auto-scroll and hover-expand, then the answer
    // replaced with ours: a folder under the cursor (or the file's folder,
    // or the root) takes any local files.
    QTreeWidget::dragMoveEvent(event);
    const QString dir = dropDirAt(event->position().toPoint());
    bool local = false;
    for (const QUrl &u : event->mimeData()->urls()) local = local || u.isLocalFile();
    if (dir.isEmpty() || !local) {
        setDropHighlight(QString());
        event->ignore();
        return;
    }
    setDropHighlight(dir);
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void ProjectTree::dragLeaveEvent(QDragLeaveEvent *event) {
    setDropHighlight(QString());
    QTreeWidget::dragLeaveEvent(event);
}

// The folder a drop would land in, shaded, since there is no line between
// rows to show it. Kept by path: a refresh during the drag can replace rows.
void ProjectTree::setDropHighlight(const QString &dir) {
    if (dir == m_dropHighlight) return;
    if (QTreeWidgetItem *old = itemForPath(m_dropHighlight)) old->setData(0, Qt::BackgroundRole, QVariant());
    m_dropHighlight = dir;
    if (QTreeWidgetItem *it = itemForPath(dir)) {
        QColor c = palette().color(QPalette::Highlight);
        c.setAlpha(70);
        it->setData(0, Qt::BackgroundRole, c);
    }
}

void ProjectTree::dropEvent(QDropEvent *event) {
    setDropHighlight(QString());
    const QString dir = dropDirAt(event->position().toPoint());
    QStringList paths;
    for (const QUrl &u : event->mimeData()->urls())
        if (u.isLocalFile()) paths.append(QDir::cleanPath(u.toLocalFile()));
    if (dir.isEmpty() || paths.isEmpty()) {
        event->ignore();
        return;
    }
    // Copy, whatever happens here: telling another application "moved" would
    // have it delete its originals on top of our own move.
    event->setDropAction(Qt::CopyAction);
    event->accept();
    // queryKeyboardModifiers: during a drag from another application the
    // event's own modifiers can be from before the drag began.
    dropPaths(paths, dir, event->source() == this, QGuiApplication::queryKeyboardModifiers());
}
