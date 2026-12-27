// src/mainwindow_find.cpp
//
// MainWindow: Edit → Find in Files and its tab in the bottom panel.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include "findinfiles.h"

QString MainWindow::searchRoot() const {
    if (project_) return project_->root();
    if (EditorWidget *ed = currentEditor()) {
        const QString path = pathOf(ed);
        if (!path.isEmpty()) return QFileInfo(path).absolutePath();
    }
    return QString();
}

void MainWindow::showGoToFile() {
    const QString root = searchRoot();
    if (root.isEmpty()) {
        statusBar()->showMessage(tr("Open a project or a file first"), 4000);
        return;
    }
    if (!goToFile_) {
        goToFile_ = new GoToFile(this);
        connect(goToFile_, &GoToFile::fileChosen, this,
                [this](const QString &path, int row, int column) {
                    // With a line it is a jump, which Back returns from.
                    const EditorWidget *from = currentEditor();
                    const NavPoint was{from ? pathOf(currentEditor()) : QString(),
                                       from ? from->cursor() : aced::Position{}};
                    EditorWidget *ed = row < 0 ? openAssociated(path) : openPath(path);
                    if (!ed) return;
                    ed->setFocus(Qt::OtherFocusReason);
                    if (row < 0) return;
                    if (from) back_.push_back(was);
                    if (back_.size() > 100) back_.remove(0);
                    showPosition(ed, ed->document()->clamp({row, column}));
                });
        connect(goToFile_, &GoToFile::dismissed, this, [this] {
            if (EditorWidget *ed = currentEditor()) ed->setFocus(Qt::OtherFocusReason);
        });
    }
    // The file in front is the one nobody is going to: the one before it first.
    QStringList recent = recents::files();
    if (EditorWidget *ed = currentEditor())
        if (recent.removeAll(pathOf(ed)) > 0) recent << pathOf(ed);
    goToFile_->open(root, project_ ? project_->exclude : Project::defaultExcludes(), recent);
}

void MainWindow::showFindInFiles(bool replace) {
    if (!findFiles_) {
        findFiles_ = new FindInFilesPanel(this);
        findFiles_->hide();
        findFiles_->setResultFont(terminalFont());
        // Open tabs are searched as the editor holds them, unsaved edits
        // included, so the line a result names is the line the tab shows.
        findFiles_->setOpenTextsProvider([this] {
            QHash<QString, QString> texts;
            for (auto it = editors_.cbegin(); it != editors_.cend(); ++it)
                texts.insert(it.key(), QString::fromStdString(it.value()->document()->text()));
            return texts;
        });
        connect(findFiles_, &FindInFilesPanel::openRequested, this,
                [this](const QString &path, int row, int column, int length) {
                    EditorWidget *ed = jumpTo(path, {row, column});
                    if (ed && length > 0)
                        ed->setSelection({{row, column}, {row, column + length}});
                });
        connect(findFiles_, &FindInFilesPanel::replaceRequested, this,
                &MainWindow::replaceInFiles);
        // Escape in the tab goes back to the editor, as it does from the find bar.
        auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), findFiles_);
        esc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(esc, &QShortcut::activated, this, [this] {
            if (EditorWidget *ed = currentEditor()) ed->setFocus();
        });
    }
    findFiles_->setReplaceVisible(replace);
    findFiles_->setScope(searchRoot(),
                         project_ ? project_->exclude : Project::defaultExcludes());
    if (panel_->indexOf(findFiles_) < 0) panel_->addTab(findFiles_, tr("Find"));
    panel_->setCurrentWidget(findFiles_);
    if (auto *dock = findChild<QDockWidget *>(QStringLiteral("consoleDock"))) dock->show();

    // Seeded from a one-line selection, like the find bar, and searched at
    // once; otherwise the field keeps what it had.
    QString seed;
    if (EditorWidget *ed = currentEditor(); ed && ed->hasSelection()) {
        const aced::Range sel = ed->selection();
        if (sel.start.row == sel.end.row)
            seed = QString::fromStdString(ed->document()->textInRange(sel));
    }
    if (!seed.isEmpty()) {
        findFiles_->setSearchText(seed);
        findFiles_->start();
    }
    findFiles_->focusSearch();
}
