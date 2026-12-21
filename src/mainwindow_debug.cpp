// src/mainwindow_debug.cpp
//
// MainWindow: breakpoints, frames, variables, watches, Evaluate, View Value.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

QVector<int> MainWindow::breakpointLines(const EditorWidget *ed) {
    QVector<int> rows;
    for (int r : ed->lineMarkerRows(LM::Breakpoint)) rows << r;
    for (int r : ed->lineMarkerRows(LM::UnverifiedBreakpoint)) rows << r;
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

void MainWindow::toggleBreakpoint(EditorWidget *ed, int row) {
    if (!ed || row < 0) return;
    if (!hasBreakpointAt(ed, row)) {
        ed->addLineMarker(row, LM::Breakpoint);
        return;
    }
    // Every marker on the row except the execution arrow, which is ours, and
    // the properties that went with them.
    auto props = bpProps_.find(ed);
    for (int id : breakpointIdsOnRow(ed, row)) {
        if (props != bpProps_.end()) props->remove(id);
        ed->removeLineMarker(id);
    }
    if (props != bpProps_.end() && props->isEmpty()) bpProps_.remove(ed);
}

void MainWindow::onMarkersChanged(EditorWidget *ed) {
    if (syncingMarkers_) return;
    bpDirty_.insert(ed);
    bpTimer_.start();
    Q_EMIT breakpointsChanged();
}

void MainWindow::flushBreakpoints() {
    const auto dirty = bpDirty_;
    bpDirty_.clear();
    for (EditorWidget *ed : dirty) {
        const QString path = pathOf(ed);
        if (path.isEmpty()) continue;
        const QVector<DebugSession::SourceBreakpoint> bps = sourceBreakpoints(ed);
        // To every debug run: the lines and what each carries. Sending an
        // unchanged set again (an edit moved no breakpoint, or an execution
        // arrow came and went) is harmless but noisy in a protocol log, so
        // skip it. Runs that are not going get theirs at their start.
        for (DebugSession *d : liveDebugSessions())
            if (d->sourceBreakpoints(path) != bps) d->setBreakpoints(path, bps);
    }
}

void MainWindow::onBreakpointsUpdated(const QString &path, const QVector<int> &requested,
                                      const QVector<DebugSession::BreakpointResult> &results) {
    EditorWidget *ed = editors_.value(path, nullptr);
    if (!ed) return;
    // Results answer the request that was sent; if the user has edited the
    // breakpoints since, a newer request is on its way and this one is stale.
    QVector<int> now;
    for (const auto &b : sourceBreakpoints(ed)) now << b.line;
    if (now != requested) return;

    bool moved = false;
    syncingMarkers_ = true;
    for (int i = 0; i < requested.size() && i < results.size(); ++i) {
        const int row = requested[i] - 1;
        const auto &res = results[i];
        const LM kind = res.verified ? LM::Breakpoint : LM::UnverifiedBreakpoint;
        const QVector<int> ids = breakpointIdsOnRow(ed, row);
        if (res.line > 0 && res.line != requested[i]) {
            // The adapter moved it (a blank line goes to the next statement).
            // Follow it, so the dot is where the debugger will stop, and take
            // its condition, hit count and log message along.
            const BreakpointProps props = breakpointProps(ed, row);
            auto byId = bpProps_.find(ed);
            for (int id : ids) {
                if (byId != bpProps_.end()) byId->remove(id);
                ed->removeLineMarker(id);
            }
            const auto there = allBreakpointRows(ed);
            if (!std::binary_search(there.begin(), there.end(), res.line - 1)) {
                const int id = ed->addLineMarker(res.line - 1, kind);
                if (id > 0 && !props.isEmpty()) bpProps_[ed].insert(id, props);
            }
            moved = true;
        } else {
            for (int id : ids) ed->setLineMarkerKind(id, kind);
        }
    }
    syncingMarkers_ = false;
    if (moved) onMarkersChanged(ed);
}

void MainWindow::resetBreakpointKinds() {
    syncingMarkers_ = true;
    for (EditorWidget *ed : std::as_const(editors_)) {
        for (int row : ed->lineMarkerRows(LM::UnverifiedBreakpoint))
            for (int id : ed->lineMarkersOnRow(row)) ed->setLineMarkerKind(id, LM::Breakpoint);
    }
    syncingMarkers_ = false;
}

// --- running ---------------------------------------------------------------

void MainWindow::selectFrame(int index) {
    if (index < 0 || index >= frames_.size()) return;
    ++varsGen_;
    ++watchGen_;
    const auto &frame = frames_[index];
    currentFrameId_ = frame.id;

    clearExecution();
    syncingMarkers_ = true;
    // The arrow marks where execution is: the top frame, whichever frame is
    // selected. The band marks the frame being looked at.
    const auto &top = frames_.first();
    if (!top.path.isEmpty() && QFileInfo(top.path).isFile()) {
        if (EditorWidget *ed = (index == 0) ? openFramePath(top.path) : editorForPath(top.path)) {
            Decoration d;
            d.editor = ed;
            d.markerId = ed->addLineMarker(top.line - 1, LM::ExecutionPoint);
            decorations_ << d;
        }
    }
    if (!frame.path.isEmpty() && QFileInfo(frame.path).isFile()) {
        if (EditorWidget *ed = openFramePath(frame.path)) {
            Decoration d;
            d.editor = ed;
            d.highlightId = ed->addRowHighlight(frame.line - 1, palette_.executionLineColor());
            decorations_ << d;
            const int row = frame.line - 1;
            ed->revealRow(row);
            ed->setCursor({row, 0});
            const int first = ed->firstVisibleRow();
            const int visible = ed->visibleRowCount();
            if (row < first || row >= first + visible - 1)
                ed->scrollToRow(std::max(0, row - visible / 3));
        }
    }
    syncingMarkers_ = false;

    // Variables: one top-level item per scope, Locals opened.
    vars_->clear();
    const int gen = varsGen_;
    DebugSession *d = session();
    if (!d) return;
    d->scopes(frame.id, [this, gen](QVector<DebugSession::Variable> scopes) {
        if (gen != varsGen_) return;
        for (int i = 0; i < scopes.size(); ++i) {
            auto *item = new QTreeWidgetItem(vars_, QStringList{scopes[i].name});
            QFont f = item->font(0);
            f.setBold(true);
            item->setFont(0, f);
            setLazyChildren(item, scopes[i].ref);
            if (i == 0) item->setExpanded(true);  // fillChildren via itemExpanded
        }
    });
    refreshWatches();
}

// --- variables and watches -------------------------------------------------

void MainWindow::setLazyChildren(QTreeWidgetItem *item, int ref) {
    item->setData(0, kRefRole, ref);
    item->setData(0, kLoadedRole, false);
    qDeleteAll(item->takeChildren());
    if (ref > 0) new QTreeWidgetItem(item, QStringList{QString::fromUtf8(kPlaceholder)});
}

void MainWindow::fillChildren(QTreeWidgetItem *item) {
    const int ref = item->data(0, kRefRole).toInt();
    if (ref <= 0 || item->data(0, kLoadedRole).toBool()) return;
    item->setData(0, kLoadedRole, true);
    QTreeWidget *tree = item->treeWidget();
    int *counter = (tree == watch_) ? &watchGen_
                   : (evalDialog_ && tree == evalDialog_->resultTree()) ? &evalGen_
                                                                        : &varsGen_;
    const int gen = *counter;
    DebugSession *d = pausedSession();
    if (!d) return;
    d->variables(ref, [this, gen, counter, item, tree](QVector<DebugSession::Variable> vars) {
        // The generation check is what makes `item` safe to touch: every path
        // that deletes items of this tree bumps its counter first.
        if (gen != *counter) return;
        const QSignalBlocker block(tree);
        qDeleteAll(item->takeChildren());
        addVariableItems(item, vars);
    });
}

void MainWindow::addVariableItems(QTreeWidgetItem *parent,
                                  const QVector<DebugSession::Variable> &vars) {
    for (const auto &v : vars) {
        auto *child = new QTreeWidgetItem(parent, QStringList{v.name, v.value, v.type});
        child->setToolTip(1, v.value);
        child->setData(0, kExprRole, v.evaluateName);
        setLazyChildren(child, v.ref);
    }
}

void MainWindow::addWatch(const QString &expression) {
    const QString e = expression.trimmed();
    if (e.isEmpty()) return;
    QTreeWidgetItem *item;
    {
        const QSignalBlocker block(watch_);
        item = new QTreeWidgetItem(watch_, QStringList{e});
        item->setFlags(item->flags() | Qt::ItemIsEditable);
    }
    evaluateWatch(item);
    saveSettings();
}

void MainWindow::evaluateWatch(QTreeWidgetItem *item) {
    const QSignalBlocker block(watch_);
    qDeleteAll(item->takeChildren());
    DebugSession *d = pausedSession();
    if (!d) {
        item->setText(1, QString());
        item->setText(2, QString());
        return;
    }
    // Re-evaluating rebuilds this item's children; anything still loading
    // under it must not land.
    ++watchGen_;
    const int gen = watchGen_;
    d->evaluate(item->text(0), currentFrameId_, "watch",
                      [this, gen, item](DebugSession::EvalResult r) {
                          if (gen != watchGen_) return;
                          const QSignalBlocker b(watch_);
                          item->setText(1, r.result);
                          item->setText(2, r.ok ? r.type : QString());
                          item->setForeground(1, r.ok ? QBrush() : QBrush(Qt::darkRed));
                          item->setToolTip(1, r.result);
                          setLazyChildren(item, r.ok ? r.ref : 0);
                      });
}

void MainWindow::refreshWatches() {
    // One generation for the whole refresh, taken after any bump, so that the
    // watches do not invalidate each other's answers -- or the variables'.
    const QSignalBlocker block(watch_);
    const int gen = watchGen_;
    DebugSession *d = pausedSession();
    for (int i = 0; i < watch_->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = watch_->topLevelItem(i);
        qDeleteAll(item->takeChildren());
        if (!d) continue;
        d->evaluate(item->text(0), currentFrameId_, "watch",
                          [this, gen, item](DebugSession::EvalResult r) {
                              if (gen != watchGen_) return;
                              const QSignalBlocker b(watch_);
                              item->setText(1, r.result);
                              item->setText(2, r.ok ? r.type : QString());
                              item->setForeground(1, r.ok ? QBrush() : QBrush(Qt::darkRed));
                              item->setToolTip(1, r.result);
                              setLazyChildren(item, r.ok ? r.ref : 0);
                          });
    }
}

// --- console ---------------------------------------------------------------

QString MainWindow::expressionAt(const std::string &line, int column) {
    const int n = static_cast<int>(line.size());
    column = std::clamp(column, 0, n);
    // Bytes of a Python identifier: ASCII letters, digits and _, plus every
    // byte of a multi-byte UTF-8 sequence (non-ASCII identifiers).
    const auto ident = [](char ch) {
        const auto c = static_cast<unsigned char>(ch);
        return c == '_' || std::isalnum(c) || c >= 0x80;
    };
    int end = column;
    // In a name or just after one: "data|" gives data, as in PyCharm.
    if ((end >= n || !ident(line[end])) && end > 0 && ident(line[end - 1])) --end;
    if (end >= n || !ident(line[end])) return QString();
    int start = end;
    while (end < n && ident(line[end])) ++end;
    // Leftwards through dots too, so the qualifier comes along: a caret on
    // "host" in "self.conn.host" gives the whole reference.
    while (start > 0 && (ident(line[start - 1]) || line[start - 1] == '.')) --start;
    // Not ".x" or "3.x": a name starts with a letter or _.
    while (start < end && (line[start] == '.' || std::isdigit(static_cast<unsigned char>(line[start]))))
        ++start;
    return QString::fromUtf8(line.data() + start, end - start);
}

EvaluateDialog *MainWindow::openEvaluate(const QString &expression) {
    if (!pausedSession()) {
        statusBar()->showMessage(tr("Evaluate needs a paused program"), 4000);
        return nullptr;
    }
    if (!evalDialog_) {
        evalDialog_ = new EvaluateDialog(this);
        evalDialog_->setHistory(QSettings("pybenchide", "pybenchide")
                                    .value("evaluateHistory").toStringList());
        QTreeWidget *rt = evalDialog_->resultTree();
        connect(rt, &QTreeWidget::itemExpanded, this, &MainWindow::fillChildren);
        rt->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(rt, &QTreeWidget::customContextMenuRequested, this,
                [this, rt](const QPoint &p) { showVariableMenu(rt, p); });
        connect(evalDialog_, &EvaluateDialog::evaluateRequested, this,
                &MainWindow::evaluateInDialog);
        connect(evalDialog_, &EvaluateDialog::addWatchRequested, this, [this](const QString &e) {
            if (e.isEmpty()) return;
            addWatch(e);
            statusBar()->showMessage(tr("Added to Watches: %1").arg(e), 4000);
        });
    }
    if (!expression.trimmed().isEmpty()) {
        evalDialog_->setExpression(expression.trimmed());
        evalDialog_->show();
        evalDialog_->raise();
        evalDialog_->activateWindow();
        evaluateInDialog(expression);
        return evalDialog_;
    }
    QString prefill;
    if (EditorWidget *ed = currentEditor()) {
        // The dialog takes a selection over several lines too: statements run.
        prefill = ed->hasSelection()
                      ? QString::fromStdString(ed->document()->textInRange(ed->selection())).trimmed()
                      : expressionAtCaret(ed);
    }
    // Keep what is there when the editor offers nothing, as PyCharm does.
    if (!prefill.isEmpty() || evalDialog_->expression().isEmpty())
        evalDialog_->setExpression(prefill);
    evalDialog_->show();
    evalDialog_->raise();
    evalDialog_->activateWindow();
    evalDialog_->expressionBox()->setFocus(Qt::OtherFocusReason);
    return evalDialog_;
}

void MainWindow::evaluateInDialog(const QString &expression) {
    if (!evalDialog_) return;
    const QString e = expression.trimmed();
    if (e.isEmpty()) return;
    evalDialog_->remember(e);
    QSettings("pybenchide", "pybenchide").setValue("evaluateHistory", evalDialog_->history());
    QTreeWidget *tree = evalDialog_->resultTree();
    ++evalGen_;
    tree->clear();
    auto *item = new QTreeWidgetItem(tree, QStringList{e});
    item->setData(0, kExprRole, e);
    DebugSession *d = pausedSession();
    if (!d) {
        item->setText(1, tr("not paused"));
        return;
    }
    item->setText(1, tr("evaluating..."));
    const int gen = evalGen_;
    // "repl", as PyCharm's dialog: statements are allowed as well as
    // expressions, and their side effects happen.
    d->evaluate(e, currentFrameId_, "repl", [this, gen, item, tree](DebugSession::EvalResult r) {
        if (gen != evalGen_) return;
        {
            const QSignalBlocker b(tree);
            item->setText(1, r.result);
            item->setText(2, r.ok ? r.type : QString());
            item->setToolTip(1, r.result);
            item->setForeground(1, r.ok ? QBrush()
                                        : QBrush(dark_ ? QColor(0xff, 0x6b, 0x6b)
                                                       : QColor(0xc6, 0x28, 0x28)));
            setLazyChildren(item, r.ok ? r.ref : 0);
        }
        // Opened one level, as PyCharm shows a result; itemExpanded loads it.
        if (r.ok && r.ref > 0) item->setExpanded(true);
    });
}

// --- language server ---------------------------------------------------------

QString MainWindow::expressionOf(QTreeWidgetItem *item) const {
    if (!item) return QString();
    // A watch's own row is its expression; it is edited in place, so the
    // text is the truth rather than anything stored when it was added.
    if (item->treeWidget() == watch_ && !item->parent()) return item->text(0).trimmed();
    return item->data(0, kExprRole).toString();
}

void MainWindow::showVariableMenu(QTreeWidget *tree, const QPoint &pos) {
    QTreeWidgetItem *item = tree->itemAt(pos);
    if (!item || item->text(0) == QString::fromUtf8(kPlaceholder)) return;
    const QString expr = expressionOf(item);
    const bool paused = pausedSession() != nullptr;
    const bool inDialog = evalDialog_ && tree == evalDialog_->resultTree();

    QMenu menu(tree);
    QAction *eval = menu.addAction(inDialog ? tr("Evaluate Here") : tr("Evaluate Expression..."));
    eval->setObjectName("menuEvaluate");
    eval->setEnabled(paused && !expr.isEmpty());
    eval->setToolTip(expr);
    connect(eval, &QAction::triggered, this, [this, expr] { openEvaluate(expr); });

    QAction *view = menu.addAction(tr("View Value"));
    view->setObjectName("menuViewValue");
    view->setEnabled(!item->text(1).isEmpty() || (paused && !expr.isEmpty()));
    connect(view, &QAction::triggered, this, [this, item] { viewValue(item); });

    menu.addSeparator();
    QAction *copyValue = menu.addAction(tr("Copy Value"));
    copyValue->setEnabled(!item->text(1).isEmpty());
    connect(copyValue, &QAction::triggered, this, [this, item, expr] {
        // Whole, through the clipboard context, when it can be evaluated.
        if (DebugSession *d = pausedSession(); d && !expr.isEmpty()) {
            d->evaluate(expr, currentFrameId_, "clipboard", [](DebugSession::EvalResult r) {
                if (r.ok) QApplication::clipboard()->setText(r.result);
            });
        } else {
            QApplication::clipboard()->setText(item->text(1));
        }
    });
    QAction *copyName = menu.addAction(tr("Copy Name"));
    connect(copyName, &QAction::triggered, this, [item, expr] {
        QApplication::clipboard()->setText(expr.isEmpty() ? item->text(0) : expr);
    });
    if (tree != watch_ || item->parent()) {
        QAction *watch = menu.addAction(tr("Add to Watches"));
        watch->setObjectName("menuAddWatch");
        watch->setEnabled(!expr.isEmpty());
        connect(watch, &QAction::triggered, this, [this, expr] { addWatch(expr); });
    }
    menu.exec(tree->viewport()->mapToGlobal(pos));
}

namespace {

// Python that turns the string `py` evaluates to into base64. Its repr is
// plain ASCII with nothing to escape and nothing for debugpy to shorten, so
// the text comes back whole and exactly as it is. Capped, so one enormous
// object cannot stall the adapter.
constexpr int kViewMax = 2000000;
QString base64Of(const QString &py) {
    return QStringLiteral("__import__('base64').b64encode((%1)[:%2]"
                          ".encode('utf-8', 'surrogatepass')).decode('ascii')")
        .arg(py)
        .arg(kViewMax + 1);
}

// The answer to base64Of(), decoded; empty optional if it is not one.
std::optional<QString> fromBase64Result(const DebugSession::EvalResult &r) {
    if (!r.ok) return std::nullopt;
    QString s = r.result.trimmed();
    if (s.size() >= 2 && (s.front() == '\'' || s.front() == '"')) s = s.mid(1, s.size() - 2);
    const auto bytes =
        QByteArray::fromBase64Encoding(s.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!bytes) return std::nullopt;
    QString out = QString::fromUtf8(*bytes);
    if (out.size() > kViewMax)
        out = out.left(kViewMax) +
              QCoreApplication::translate("MainWindow", "\n\n[cut at %L1 characters]").arg(kViewMax);
    return out;
}

}  // namespace

ValueViewer *MainWindow::viewValue(QTreeWidgetItem *item) {
    if (!item) return nullptr;
    const QString expr = expressionOf(item);
    const QString shown = item->text(1);
    const bool isStr = item->text(2) == QLatin1String("str");
    const QString name = expr.isEmpty() ? item->text(0) : expr;
    DebugSession *d = pausedSession();
    const bool canEval = d && !expr.isEmpty();
    if (!canEval && shown.isEmpty()) return nullptr;
    auto *v = new ValueViewer(name, this);
    v->setFont(terminalFont());
    v->show();
    if (!canEval) {
        v->setValue(shown);
        return v;
    }
    // Built by Python, not taken from the variables view or debugpy's
    // clipboard context: both shorten long values ("58, ...]"), which is the
    // case this window is for. A str is shown as text (its line breaks as
    // line breaks) and as its repr; anything else pretty-printed, nested
    // dicts indented, and as its repr. The expression is evaluated again,
    // so a call in it runs again, as in PyCharm.
    const QString x = QStringLiteral("(%1)").arg(expr);
    // Pretty-printed to the window's width in characters, so its lines are
    // not wrapped a second time by the view.
    const int cols = std::max(40, (v->width() - 48) /
                                      std::max(1, QFontMetrics(v->view()->font()).horizontalAdvance('x')) - 4);
    const QString first = isStr ? x
                                : QStringLiteral("__import__('pprint').pformat(%1, width=%2, "
                                                 "compact=True, sort_dicts=False)")
                                      .arg(x)
                                      .arg(cols);
    const QString label = isStr ? tr("Show as text") : tr("Pretty-print");
    QPointer<ValueViewer> guard(v);
    const int frame = currentFrameId_;
    auto parts = std::make_shared<std::pair<std::optional<QString>, std::optional<QString>>>();
    auto done = std::make_shared<int>(0);
    const auto finish = [guard, parts, done, shown, label] {
        if (!guard || ++*done < 2) return;
        const QString repr = parts->second.value_or(shown);
        if (parts->first) guard->setValues(*parts->first, repr, label);
        else guard->setValue(repr);
    };
    d->evaluate(base64Of(first), frame, "clipboard",
                      [parts, finish](DebugSession::EvalResult r) {
                          parts->first = fromBase64Result(r);
                          finish();
                      });
    d->evaluate(base64Of(QStringLiteral("repr(%1)").arg(x)), frame, "clipboard",
                      [parts, finish](DebugSession::EvalResult r) {
                          parts->second = fromBase64Result(r);
                          finish();
                      });
    return v;
}
