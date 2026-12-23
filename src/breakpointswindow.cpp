// src/breakpointswindow.cpp
#include "breakpointswindow.h"

#include <QAction>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "breakpointdialog.h"
#include "mainwindow.h"

namespace {
constexpr int kPathRole = Qt::UserRole + 1;
constexpr int kRowRole = Qt::UserRole + 2;  // -1 on a file row

// A checkbox that follows a checkable action both ways.
void bind(QCheckBox *box, QAction *act) {
    if (!act) {
        box->setEnabled(false);
        return;
    }
    box->setChecked(act->isChecked());
    QObject::connect(box, &QCheckBox::toggled, act, [act](bool on) {
        if (act->isChecked() != on) act->setChecked(on);
    });
    QObject::connect(act, &QAction::toggled, box, [box](bool on) {
        if (box->isChecked() != on) box->setChecked(on);
    });
}
}  // namespace

BreakpointsWindow::BreakpointsWindow(MainWindow *win) : QDialog(win), win_(win) {
    setObjectName("breakpointsWindow");
    setWindowTitle(tr("Breakpoints"));
    setModal(false);
    auto *outer = new QVBoxLayout(this);

    tree_ = new QTreeWidget(this);
    tree_->setObjectName("breakpointsTree");
    tree_->setColumnCount(2);
    tree_->setHeaderLabels({tr("Breakpoint"), tr("Properties")});
    tree_->setRootIsDecorated(true);
    tree_->setUniformRowHeights(true);
    tree_->header()->setStretchLastSection(true);
    outer->addWidget(tree_, 1);

    auto *row = new QHBoxLayout;
    edit_ = new QPushButton(tr("&Edit..."), this);
    edit_->setObjectName("bpWindowEdit");
    remove_ = new QPushButton(tr("&Remove"), this);
    remove_->setObjectName("bpWindowRemove");
    removeAll_ = new QPushButton(tr("Remove &All"), this);
    removeAll_->setObjectName("bpWindowRemoveAll");
    row->addWidget(edit_);
    row->addWidget(remove_);
    row->addWidget(removeAll_);
    row->addStretch(1);
    outer->addLayout(row);

    auto *exc = new QGroupBox(tr("Python exceptions"), this);
    auto *excLayout = new QVBoxLayout(exc);
    raised_ = new QCheckBox(tr("Stop on &raised exceptions, even ones that are caught"), exc);
    raised_->setObjectName("bpWindowRaised");
    uncaught_ = new QCheckBox(tr("Stop on &uncaught exceptions"), exc);
    uncaught_->setObjectName("bpWindowUncaught");
    userUncaught_ = new QCheckBox(
        tr("Stop on exceptions your code raises and &library code catches"), exc);
    userUncaught_->setObjectName("bpWindowUserUncaught");
    excLayout->addWidget(raised_);
    excLayout->addWidget(uncaught_);
    excLayout->addWidget(userUncaught_);
    outer->addWidget(exc);

    mute_ = new QCheckBox(tr("&Mute breakpoints (keep them, stop at none)"), this);
    mute_->setObjectName("bpWindowMute");
    outer->addWidget(mute_);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    outer->addWidget(buttons);

    bind(raised_, win->raisedExceptionsAction());
    bind(uncaught_, win->uncaughtExceptionsAction());
    bind(userUncaught_, win->userUncaughtExceptionsAction());
    bind(mute_, win->muteBreakpointsAction());

    connect(tree_, &QTreeWidget::itemChanged, this, &BreakpointsWindow::onItemChanged);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem *item, int) { goTo(item); });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this, &BreakpointsWindow::updateButtons);
    connect(edit_, &QPushButton::clicked, this, [this] {
        QString path;
        int r = -1;
        if (!win_ || !selected(&path, &r)) return;
        if (acedqt::EditorWidget *ed = win_->editorForPath(path)) win_->editBreakpoint(ed, r);
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        QString path;
        int r = -1;
        if (!win_ || !selected(&path, &r)) return;
        if (acedqt::EditorWidget *ed = win_->editorForPath(path)) win_->removeBreakpoint(ed, r);
    });
    connect(removeAll_, &QPushButton::clicked, this, [this] {
        if (win_) win_->removeAllBreakpoints();
    });
    connect(win, &MainWindow::breakpointsChanged, this, &BreakpointsWindow::refresh);

    resize(560, 460);
    refresh();
}

bool BreakpointsWindow::selected(QString *path, int *row) const {
    const QTreeWidgetItem *item = tree_->currentItem();
    if (!item || item->data(0, kRowRole).toInt() < 0) return false;
    *path = item->data(0, kPathRole).toString();
    *row = item->data(0, kRowRole).toInt();
    return true;
}

void BreakpointsWindow::refresh() {
    if (!win_) return;
    if (toggling_) {
        // Called from inside QTreeWidgetItem::setData(), which goes on using
        // the item after itemChanged returns: clearing the tree here was a
        // use after free, and crashed about one time in four on Windows.
        QMetaObject::invokeMethod(this, &BreakpointsWindow::refresh, Qt::QueuedConnection);
        return;
    }
    QString keepPath;
    int keepRow = -1;
    const bool had = selected(&keepPath, &keepRow);
    filling_ = true;
    tree_->clear();
    QTreeWidgetItem *reselect = nullptr;
    const QStringList paths = win_->breakpointFiles();
    for (const QString &path : paths) {
        acedqt::EditorWidget *ed = win_->editorForPath(path);
        if (!ed) continue;
        const QVector<int> rows = win_->allBreakpointRows(ed);
        if (rows.isEmpty()) continue;
        auto *file = new QTreeWidgetItem(tree_);
        file->setText(0, QFileInfo(path).fileName());
        file->setToolTip(0, path);
        file->setData(0, kPathRole, path);
        file->setData(0, kRowRole, -1);
        file->setFlags(Qt::ItemIsEnabled);
        for (int r : rows) {
            auto *bp = new QTreeWidgetItem(file);
            bp->setText(0, tr("Line %1").arg(r + 1));
            bp->setText(1, win_->breakpointProps(ed, r).summary());
            bp->setToolTip(1, bp->text(1));
            bp->setData(0, kPathRole, path);
            bp->setData(0, kRowRole, r);
            bp->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            bp->setCheckState(0, win_->isBreakpointEnabled(ed, r) ? Qt::Checked : Qt::Unchecked);
            if (had && path == keepPath && r == keepRow) reselect = bp;
        }
        file->setExpanded(true);
    }
    tree_->resizeColumnToContents(0);
    if (reselect) tree_->setCurrentItem(reselect);
    filling_ = false;
    updateButtons();
}

void BreakpointsWindow::onItemChanged(QTreeWidgetItem *item, int column) {
    if (filling_ || !win_ || column != 0) return;
    const int r = item->data(0, kRowRole).toInt();
    if (r < 0) return;
    acedqt::EditorWidget *ed = win_->editorForPath(item->data(0, kPathRole).toString());
    if (!ed) return;
    const bool on = item->checkState(0) == Qt::Checked;
    if (win_->isBreakpointEnabled(ed, r) == on) return;
    // breakpointsChanged asks for a rebuild; refresh() puts it off until this
    // item's setData() has returned.
    toggling_ = true;
    win_->setBreakpointEnabled(ed, r, on);
    toggling_ = false;
}

void BreakpointsWindow::goTo(QTreeWidgetItem *item) {
    if (!win_ || !item) return;
    const int r = item->data(0, kRowRole).toInt();
    if (r < 0) return;
    win_->jumpTo(item->data(0, kPathRole).toString(), aced::Position{r, 0});
}

void BreakpointsWindow::updateButtons() {
    QString path;
    int r = -1;
    const bool one = selected(&path, &r);
    edit_->setEnabled(one);
    remove_->setEnabled(one);
    removeAll_->setEnabled(tree_->topLevelItemCount() > 0);
}
