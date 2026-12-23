// src/mainwindow_language.cpp
//
// MainWindow: the language server: diagnostics, definition, references.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

void MainWindow::restartLanguageServer() {
    QString root;
    QString python;
    if (project_) {
        root = project_->root();
        python = project_->effectivePython();
    } else {
        // Loose files: the folder of the current Python file, or of any open.
        if (EditorWidget *ed = currentEditor(); ed && LanguageService::isPythonPath(pathOf(ed)))
            root = QFileInfo(pathOf(ed)).absolutePath();
        for (auto it = editors_.cbegin(); root.isEmpty() && it != editors_.cend(); ++it)
            if (LanguageService::isPythonPath(it.key())) root = QFileInfo(it.key()).absolutePath();
        // Without a project the server keeps the folder it started in, rather
        // than restarting at every tab switch.
        if (lang_.state() == LspClient::State::Ready || lang_.state() == LspClient::State::Starting)
            root = lang_.client()->rootDir();
    }
    if (root.isEmpty()) {
        lang_.stop();
        return;
    }
    if (python.isEmpty()) python = pythonEdit_->text().trimmed();
    if (python.isEmpty()) python = defaultPython_;
    const QString project = DebugSession::interpreterPath(python);
    lspToolsPython_ = settings_.toolsPython();
    lspLintRules_ = settings_.lintRules();
    if (lspToolsPython_.isEmpty())
        lang_.start(project, root);
    else
        lang_.start(DebugSession::interpreterPath(lspToolsPython_), root, project);
    lang_.startLinter(lspToolsPython_.isEmpty() ? project
                                                : DebugSession::interpreterPath(lspToolsPython_),
                      root, lspLintRules_);
    updateLanguageStatus();
}

void MainWindow::updateLanguageStatus() {
    const LspClient *c = lang_.client();
    int errors = 0, warnings = 0;
    for (const QString &p : lang_.pathsWithDiagnostics())
        for (const auto &d : lang_.diagnostics(p)) {
            if (d.severity == 1) ++errors;
            else if (d.severity == 2) ++warnings;
        }
    QString text;
    switch (c->state()) {
    case LspClient::State::Stopped:
        break;
    case LspClient::State::Starting:
        text = tr("Python LS: starting");
        break;
    case LspClient::State::Ready:
        text = tr("Python LS");
        if (errors || warnings)
            text += QStringLiteral(" \u00b7 ") +
                    (errors == 1 ? tr("1 error") : tr("%1 errors").arg(errors)) +
                    (warnings ? QStringLiteral(", ") +
                                    (warnings == 1 ? tr("1 warning") : tr("%1 warnings").arg(warnings))
                              : QString());
        break;
    case LspClient::State::Failed:
        text = tr("Python LS: off");
        break;
    }
    lspLabel_->setText(text);
    lspLabel_->setVisible(!text.isEmpty());
    lspLabel_->setToolTip(c->state() == LspClient::State::Failed
                              ? c->lastError()
                              : c->environment() == c->python()
                              ? tr("jedi-language-server under %1\nin %2")
                                    .arg(c->python(), QDir::toNativeSeparators(c->rootDir()))
                              : tr("jedi-language-server under %1\nfor %2\nin %3")
                                    .arg(c->python(), c->environment(),
                                         QDir::toNativeSeparators(c->rootDir())));
    if (const LspClient *ruff = lang_.linterClient(); ruff && c->state() != LspClient::State::Failed) {
        QString line;
        if (ruff->state() == LspClient::State::Ready)
            line = tr("ruff: %1").arg(ruff->ruffRules().join(QLatin1String(", ")));
        else if (ruff->state() == LspClient::State::Failed)
            line = ruff->lastError();
        if (!line.isEmpty()) lspLabel_->setToolTip(lspLabel_->toolTip() + QLatin1Char('\n') + line);
    }
    const int total = errors + warnings;
    const int i = panel_->indexOf(problems_);
    if (i >= 0)
        panel_->setTabText(i, total ? tr("Problems (%1)").arg(total) : tr("Problems"));
}

void MainWindow::refreshProblems() {
    problems_->clear();
    for (const QString &path : lang_.pathsWithDiagnostics()) {
        const auto list = lang_.diagnostics(path);
        auto *file = new QTreeWidgetItem(problems_, QStringList{
            QStringLiteral("%1 (%2)").arg(QFileInfo(path).fileName()).arg(list.size())});
        file->setToolTip(0, path);
        QFont f = file->font(0);
        f.setBold(true);
        file->setFont(0, f);
        auto sorted = list;
        std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
            return a.range.start < b.range.start;
        });
        for (const auto &d : sorted) {
            auto *row = new QTreeWidgetItem(file, QStringList{
                QStringLiteral("line %1, col %2").arg(d.range.start.row + 1).arg(d.range.start.column + 1),
                d.message,
                d.code.isEmpty() ? d.source : QStringLiteral("%1 %2").arg(d.source, d.code)});
            row->setToolTip(1, d.message);
            row->setData(0, kPathRole, path);
            row->setData(0, kRowRole, d.range.start.row);
            row->setData(0, kColRole, d.range.start.column);
            if (d.severity <= 2)
                row->setForeground(1, d.severity == 1
                                          ? (dark_ ? QColor(0xff, 0x6b, 0x6b) : QColor(0xc6, 0x28, 0x28))
                                          : (dark_ ? QColor(0xe5, 0xc0, 0x7b) : QColor(0x9a, 0x6a, 0x00)));
        }
        file->setExpanded(true);
    }
}

QVector<aced::Range> MainWindow::squiggles(EditorWidget *ed) const {
    QVector<aced::Range> out;
    for (int id : squiggles_.value(ed)) out << ed->underlineRange(id);
    return out;
}

void MainWindow::showSquiggles(EditorWidget *ed) {
    for (int id : squiggles_.take(ed)) ed->removeUnderline(id);
    QVector<int> ids;
    auto list = lang_.diagnostics(pathOf(ed));
    // Errors last, so they are drawn over a warning about the same text.
    std::stable_sort(list.begin(), list.end(),
                     [](const auto &a, const auto &b) { return a.severity > b.severity; });
    for (const auto &d : std::as_const(list)) {
        if (d.severity > 2) continue;
        const QColor c = d.severity == 1 ? (dark_ ? QColor(0xff, 0x6b, 0x6b) : QColor(0xd3, 0x2f, 0x2f))
                                         : (dark_ ? QColor(0xe5, 0xc0, 0x7b) : QColor(0xb2, 0x7a, 0x00));
        if (const int id = ed->addUnderline(d.range, c)) ids << id;
    }
    if (!ids.isEmpty()) squiggles_.insert(ed, ids);
}

void MainWindow::showPosition(EditorWidget *ed, aced::Position at) {
    const int row = std::clamp(at.row, 0, ed->document()->lineCount() - 1);
    ed->revealRow(row);
    ed->setCursor({row, at.column});
    const int first = ed->firstVisibleRow();
    const int visible = ed->visibleRowCount();
    if (row < first || row >= first + visible - 1) ed->scrollToRow(std::max(0, row - visible / 3));
    ed->setFocus(Qt::OtherFocusReason);
}

EditorWidget *MainWindow::jumpTo(const QString &path, aced::Position at) {
    if (EditorWidget *cur = currentEditor()) {
        back_.push_back({pathOf(cur), cur->cursor()});
        if (back_.size() > 100) back_.remove(0);
    }
    EditorWidget *ed = openPath(path);
    if (ed) showPosition(ed, at);
    return ed;
}

bool MainWindow::navigateBack() {
    while (!back_.isEmpty()) {
        const NavPoint p = back_.takeLast();
        if (!QFileInfo::exists(p.path)) continue;
        if (EditorWidget *ed = openPath(p.path)) {
            showPosition(ed, p.at);
            return true;
        }
    }
    statusBar()->showMessage(tr("Nowhere to go back to"), 3000);
    return false;
}

void MainWindow::goToDefinition(EditorWidget *ed, aced::Position at) {
    if (!ed) return;
    if (!lang_.isReady()) {
        statusBar()->showMessage(lang_.state() == LspClient::State::Starting
                                     ? tr("The language server is still starting")
                                     : tr("No language server: %1").arg(lang_.client()->lastError()),
                                 5000);
        return;
    }
    const QString word = at.row < ed->document()->lineCount()
                             ? expressionAt(ed->document()->line(at.row), at.column)
                             : QString();
    // The caret to where it was asked from, as PyCharm does on Cmd+click, so
    // Back returns to that spot.
    if (ed->cursor() != at) ed->setCursor(at);
    QPointer<EditorWidget> guard(ed);
    lang_.definition(ed, at, [this, guard, word](const QVector<LanguageService::Location> &locs,
                                                 const QString &err) {
        if (!err.isEmpty()) {
            statusBar()->showMessage(err, 5000);
            return;
        }
        if (locs.isEmpty()) {
            statusBar()->showMessage(tr("No definition found for %1").arg(word), 4000);
            return;
        }
        if (locs.size() == 1) {
            jumpTo(locs.first().path, locs.first().range.start);
            return;
        }
        showReferences(tr("Definitions of %1").arg(word), locs);
    });
}

void MainWindow::findReferences(EditorWidget *ed, aced::Position at) {
    if (!ed) return;
    if (!lang_.isReady()) {
        statusBar()->showMessage(tr("No language server"), 4000);
        return;
    }
    QString word = at.row < ed->document()->lineCount()
                       ? expressionAt(ed->document()->line(at.row), at.column)
                       : QString();
    word = word.section(QLatin1Char('.'), -1);
    lang_.references(ed, at, [this, word](const QVector<LanguageService::Location> &locs,
                                          const QString &err) {
        if (!err.isEmpty()) {
            statusBar()->showMessage(err, 5000);
            return;
        }
        showReferences(tr("References to %1").arg(word), locs);
        statusBar()->showMessage((locs.size() == 1 ? tr("1 reference to %1")
                                                   : tr("%1 references to %2").arg(locs.size()))
                                     .arg(word),
                                 5000);
    });
}

void MainWindow::showReferences(const QString &title,
                                const QVector<LanguageService::Location> &locs) {
    if (panel_->indexOf(refs_) < 0) panel_->addTab(refs_, tr("References"));
    refs_->clear();
    refs_->setHeaderLabels({title, tr("Line")});
    // The line's text, from the open editor or the file.
    QHash<QString, QStringList> files;
    const auto lineText = [&](const QString &path, int row) -> QString {
        if (EditorWidget *ed = editorForPath(path))
            return row < ed->document()->lineCount()
                       ? QString::fromStdString(ed->document()->line(row)) : QString();
        auto it = files.find(path);
        if (it == files.end()) {
            QFile f(path);
            QStringList lines;
            if (f.open(QIODevice::ReadOnly)) lines = QString::fromUtf8(f.readAll()).split('\n');
            it = files.insert(path, lines);
        }
        return row < it->size() ? it->at(row) : QString();
    };
    QMap<QString, QVector<LanguageService::Location>> byFile;
    for (const auto &l : locs) byFile[l.path].push_back(l);
    for (auto it = byFile.cbegin(); it != byFile.cend(); ++it) {
        auto *file = new QTreeWidgetItem(refs_, QStringList{
            QStringLiteral("%1 (%2)").arg(QFileInfo(it.key()).fileName()).arg(it.value().size())});
        file->setToolTip(0, it.key());
        QFont f = file->font(0);
        f.setBold(true);
        file->setFont(0, f);
        auto list = it.value();
        std::sort(list.begin(), list.end(),
                  [](const auto &a, const auto &b) { return a.range.start < b.range.start; });
        for (const auto &l : list) {
            auto *row = new QTreeWidgetItem(file, QStringList{
                QStringLiteral("line %1").arg(l.range.start.row + 1),
                lineText(l.path, l.range.start.row).trimmed()});
            row->setFont(1, terminalFont());
            row->setData(0, kPathRole, l.path);
            row->setData(0, kRowRole, l.range.start.row);
            row->setData(0, kColRole, l.range.start.column);
        }
        file->setExpanded(true);
    }
    panel_->setCurrentWidget(refs_);
}
