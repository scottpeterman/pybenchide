// src/mainwindow_status.cpp
//
// MainWindow: the caret's place and the language in the status bar, View >
// Language, View > Structure, and the links in a run's output.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include "filetypes.h"
#include "languagedialog.h"
#include "structureview.h"

namespace {

// Past this jedi takes seconds over a file, and completion waits behind it.
constexpr int kStructureLines = 30000;

qsizetype characters(const std::string &utf8) {
    return std::count_if(utf8.begin(), utf8.end(),
                         [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; });
}

}  // namespace

// --- the status bar ----------------------------------------------------------

void MainWindow::buildStatus() {
    const auto button = [this](const char *name, const QString &tip) {
        auto *b = new QToolButton(this);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        b->hide();
        statusBar()->addPermanentWidget(b);
        return b;
    };
    positionBtn_ = button("caretPosition", tr("Go to Line"));
    languageBtn_ = button("languageButton", tr("The language this file is coloured as"));
    connect(positionBtn_, &QToolButton::clicked, this, [this] { goToLineDialog(); });
    connect(languageBtn_, &QToolButton::clicked, this, [this] { languageDialog(); });
    // One update for a burst: a replace-all moves the caret once per match.
    statusTimer_.setSingleShot(true);
    statusTimer_.setInterval(30);
    connect(&statusTimer_, &QTimer::timeout, this, &MainWindow::updateStatus);
    updateStatus();
}

void MainWindow::updateStatus() {
    if (!positionBtn_) return;
    EditorWidget *ed = currentEditor();
    positionBtn_->setVisible(ed != nullptr);
    languageBtn_->setVisible(ed != nullptr);
    if (!ed) return;
    const aced::Position c = ed->cursor();
    QString text = tr("Ln %1, Col %2")
                       .arg(c.row + 1)
                       .arg(characters(ed->document()->line(c.row).substr(0, c.column)) + 1);
    if (ed->hasSelection()) {
        const aced::Range r = ed->selection();
        // Characters within a line, lines beyond it: counting a whole file's
        // characters at every move of the mouse is not worth it.
        if (r.start.row == r.end.row)
            text += tr(" (%1 selected)")
                        .arg(characters(ed->document()->line(r.start.row)
                                            .substr(r.start.column, r.end.column - r.start.column)));
        else
            text += tr(" (%1 lines selected)")
                        .arg(r.end.row - r.start.row + (r.end.column > 0 ? 1 : 0));
    }
    positionBtn_->setText(text);
    const QString mode = ed->mode();
    languageBtn_->setText(grammar_ && grammar_->has(mode.toStdString()) ? filetypes::label(mode)
                                                                       : filetypes::label("text"));
    if (structure_) structure_->setCaretRow(c.row);
}

// --- languages ---------------------------------------------------------------

QString MainWindow::modeForPath(const QString &path) const {
    return filetypes::modeFor(path, settings_.fileTypes());
}

void MainWindow::applyFileTypes() {
    const filetypes::Map types = settings_.fileTypes();
    if (grammar_)
        for (auto it = types.cbegin(); it != types.cend(); ++it)
            if (!grammar_->has(it.value().toStdString()))
                appendConsole(tr("[pybenchide] settings.json: syntaxAssociations \"%1\": there is no "
                                 "language called \"%2\"\n")
                                  .arg(it.key(), it.value()),
                              true);
    for (auto it = editors_.cbegin(); it != editors_.cend(); ++it) {
        if (handMode_.contains(it.value())) continue;
        if (const QString mode = modeForPath(it.key()); it.value()->mode() != mode)
            it.value()->setMode(mode);
    }
    updateStatus();
}

void MainWindow::setLanguage(EditorWidget *ed, const QString &mode, bool forAll) {
    if (!ed || mode.isEmpty()) return;
    if (forAll) {
        QString err;
        if (settings_.setFileType(filetypes::patternFor(pathOf(ed)), mode, &err)) {
            handMode_.remove(ed);
            applyFileTypes();
        } else {
            appendConsole(tr("[pybenchide] %1\n").arg(err), true);
            statusBar()->showMessage(tr("Used for this tab only: %1").arg(err), 8000);
            forAll = false;
        }
    }
    // An exact name in settings.json can still say otherwise; this tab gets
    // what was asked for.
    if (!forAll || ed->mode() != mode) handMode_.insert(ed);
    if (ed->mode() != mode) ed->setMode(mode);
    updateStatus();
}

QStringList MainWindow::languages() const {
    QStringList modes;
    if (!grammar_) return modes;
    // Comments inside other languages, not languages for a file.
    static const QSet<QString> parts{"doc_comment", "jsdoc_comment", "js_regex"};
    for (const std::string &m : grammar_->modes())
        if (const QString q = QString::fromStdString(m); !parts.contains(q)) modes << q;
    return modes;
}

void MainWindow::languageDialog() {
    EditorWidget *ed = currentEditor();
    if (!ed || !grammar_) return;
    const QStringList modes = languages();
    const QString now = ed->mode();
    LanguageDialog d(modes, modes.contains(now) ? now : QStringLiteral("text"),
                     filetypes::patternFor(pathOf(ed)), this);
    const QPointer<EditorWidget> guard(ed);
    const bool ok = languageHandler_ ? languageHandler_(&d) : d.exec() == QDialog::Accepted;
    if (ok && guard) setLanguage(ed, d.mode(), d.forAll());
}

// --- Structure ---------------------------------------------------------------

void MainWindow::buildStructure() {
    structure_ = new StructureView(this);
    structure_->setDark(dark_);
    structureDock_ = new QDockWidget(tr("Structure"), this);
    structureDock_->setObjectName("structureDock");
    structureDock_->setWidget(structure_);
    addDockWidget(Qt::LeftDockWidgetArea, structureDock_, Qt::Vertical);
    // Closed until it is asked for; the saved layout remembers it after that.
    structureDock_->hide();
    QAction *toggle = structureDock_->toggleViewAction();
    // PyCharm's key. Bound to the editor and the view: in a terminal Alt+7 is
    // the shell's.
#ifdef Q_OS_MACOS
    toggle->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_7));
#else
    toggle->setShortcut(QKeySequence(Qt::ALT | Qt::Key_7));
#endif
    toggle->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    tabs_->addAction(toggle);
    structure_->addAction(toggle);
    if (QMenu *view = menuBar()->findChild<QMenu *>("viewMenu")) view->addAction(toggle);

    structureTimer_.setSingleShot(true);
    connect(&structureTimer_, &QTimer::timeout, this, &MainWindow::refreshStructure);
    connect(structureDock_, &QDockWidget::visibilityChanged, this, [this](bool on) {
        if (on) structureTimer_.start(0);
    });
    connect(structure_, &StructureView::symbolChosen, this,
            [this](const QString &path, int row, int column) {
                if (EditorWidget *ed = jumpTo(path, {row, column}))
                    ed->setFocus(Qt::OtherFocusReason);
            });
}

void MainWindow::refreshStructure() {
    // Hidden, or behind another tab of the same dock area: nothing is asked.
    if (!structure_ || !structure_->isVisible()) return;
    const int gen = ++structureGen_;  // an answer about another tab is dropped
    EditorWidget *ed = currentEditor();
    if (!ed) return structure_->setMessage(tr("No file open"));
    const QString path = pathOf(ed);
    if (!LanguageService::isPythonPath(path))
        return structure_->setMessage(tr("Structure is for Python files"));
    if (ed->document()->lineCount() > kStructureLines)
        return structure_->setMessage(tr("This file is too long for Structure"));
    switch (lang_.state()) {
    case LspClient::State::Ready:
        break;
    case LspClient::State::Failed:
        return structure_->setMessage(tr("Needs the Python language server: Help > Set Up Python "
                                         "Tools"));
    default:
        // Asked again when it is ready.
        return structure_->setMessage(tr("Waiting for the language server"));
    }
    lang_.symbols(ed, [this, gen, path](const QVector<LanguageService::Symbol> &symbols, bool ok) {
        // No answer leaves what is shown, unless that is another file's.
        if (gen != structureGen_) return;
        if (!ok) {
            if (structure_->path() != path) structure_->setMessage(tr("No answer for this file"));
            return;
        }
        structure_->setSymbols(path, symbols);
        if (EditorWidget *cur = currentEditor()) structure_->setCaretRow(cur->cursor().row);
    });
}

// --- links in a run's output -------------------------------------------------

void MainWindow::openOutputLink(const QString &path, int row) {
    if (EditorWidget *cur = currentEditor()) {
        back_.push_back({pathOf(cur), cur->cursor()});
        if (back_.size() > 100) back_.remove(0);
    }
    EditorWidget *ed = openFramePath(path);
    if (!ed) return;
    showPosition(ed, ed->document()->clamp({row, 0}));
    ed->setFocus(Qt::OtherFocusReason);
}
