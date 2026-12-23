// src/mainwindow_breakpoints.cpp
//
// MainWindow: breakpoint properties (condition, hit count, log message),
// enabling and disabling, Mute Breakpoints, exception breakpoints and the
// Breakpoints window. Phase 5 of ROADMAP.md. Toggling, sending and the
// adapter's answers are in mainwindow_debug.cpp.
//
// A breakpoint is an editor marker: Breakpoint or UnverifiedBreakpoint when
// enabled, DisabledBreakpoint when not. Its properties are kept here by
// marker id, because the marker carries nothing else.
#include "mainwindow_p.h"

#include <QToolTip>


QVector<int> MainWindow::allBreakpointRows(const EditorWidget *ed) {
    QVector<int> rows;
    if (!ed) return rows;
    for (LM k : {LM::Breakpoint, LM::UnverifiedBreakpoint, LM::DisabledBreakpoint})
        for (int r : ed->lineMarkerRows(k)) rows << r;
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

QVector<int> MainWindow::breakpointIdsOnRow(EditorWidget *ed, int row) const {
    QVector<int> ids;
    if (!ed) return ids;
    for (int id : ed->lineMarkersOnRow(row)) {
        bool isExec = false;
        for (const Decoration &d : decorations_)
            if (d.editor == ed && d.markerId == id) isExec = true;
        if (!isExec) ids << id;
    }
    return ids;
}

BreakpointProps MainWindow::breakpointProps(EditorWidget *ed, int row) const {
    const auto it = bpProps_.constFind(ed);
    if (it == bpProps_.cend()) return {};
    for (int id : breakpointIdsOnRow(ed, row)) {
        const auto p = it->constFind(id);
        if (p != it->cend()) return *p;
    }
    return {};
}

void MainWindow::setBreakpointProps(EditorWidget *ed, int row, const BreakpointProps &props) {
    const QVector<int> ids = breakpointIdsOnRow(ed, row);
    if (ids.isEmpty()) return;
    auto &byId = bpProps_[ed];
    // One entry for the row, on its first marker: two markers can share a
    // row after a deletion merged them (see editorwidget.h).
    for (int id : ids) byId.remove(id);
    if (!props.isEmpty()) byId.insert(ids.first(), props);
    if (byId.isEmpty()) bpProps_.remove(ed);
    // Not a marker change, so nothing else would send it.
    onMarkersChanged(ed);
    Q_EMIT breakpointsChanged();
}

bool MainWindow::isBreakpointEnabled(const EditorWidget *ed, int row) {
    return ed && (rowHas(ed, LM::Breakpoint, row) || rowHas(ed, LM::UnverifiedBreakpoint, row));
}

void MainWindow::setBreakpointEnabled(EditorWidget *ed, int row, bool on) {
    if (!ed || !hasBreakpointAt(ed, row) || isBreakpointEnabled(ed, row) == on) return;
    // Enabled comes back as a plain dot; the next answer from a running
    // adapter turns it hollow if the line cannot be bound.
    for (int id : breakpointIdsOnRow(ed, row))
        ed->setLineMarkerKind(id, on ? LM::Breakpoint : LM::DisabledBreakpoint);
    // setLineMarkerKind() emitted lineMarkersChanged, which queued the send.
}

void MainWindow::removeBreakpoint(EditorWidget *ed, int row) {
    if (ed && hasBreakpointAt(ed, row)) toggleBreakpoint(ed, row);
}

void MainWindow::removeIfOnce(const QString &path, int row) {
    EditorWidget *ed = editorForPath(path);
    if (ed && isBreakpointEnabled(ed, row) && breakpointProps(ed, row).removeOnHit)
        removeBreakpoint(ed, row);
}

void MainWindow::runToRow(EditorWidget *ed, int row) {
    DebugSession *d = pausedSession();
    if (!ed || !d || row < 0) return;
    d->runTo(pathOf(ed), row + 1);
}

void MainWindow::removeAllBreakpoints() {
    for (EditorWidget *ed : std::as_const(editors_))
        for (int r : allBreakpointRows(ed)) toggleBreakpoint(ed, r);
}

QVector<DebugSession::SourceBreakpoint> MainWindow::sourceBreakpoints(EditorWidget *ed) const {
    QVector<DebugSession::SourceBreakpoint> out;
    if (!ed || breakpointsMuted()) return out;
    for (int r : breakpointLines(ed)) {
        const BreakpointProps p = breakpointProps(ed, r);
        out.append(DebugSession::SourceBreakpoint{r + 1, p.condition, p.hitCondition,
                                                  p.logMessage});
    }
    return out;
}

void MainWindow::editBreakpoint(EditorWidget *ed, int row) {
    if (!ed || row < 0 || row >= ed->document()->lineCount()) return;
    const bool exists = hasBreakpointAt(ed, row);
    const QString where = QStringLiteral("%1:%2").arg(QFileInfo(pathOf(ed)).fileName()).arg(row + 1);
    BreakpointDialog dlg(where, exists, this);
    dlg.setValues(exists ? isBreakpointEnabled(ed, row) : true,
                  exists ? breakpointProps(ed, row) : BreakpointProps{});
    const bool ok = bpDialogHandler_ ? bpDialogHandler_(&dlg) : dlg.exec() == QDialog::Accepted;
    if (!ok) return;
    if (dlg.removeRequested()) {
        removeBreakpoint(ed, row);
        return;
    }
    if (!hasBreakpointAt(ed, row)) ed->addLineMarker(row, LM::Breakpoint);
    setBreakpointEnabled(ed, row, dlg.isBreakpointEnabled());
    setBreakpointProps(ed, row, dlg.props());
}

BreakpointsWindow *MainWindow::breakpointsWindow() const { return bpWindow_; }

void MainWindow::showBreakpointsWindow() {
    if (!bpWindow_) bpWindow_ = new BreakpointsWindow(this);
    bpWindow_->refresh();
    bpWindow_->show();
    bpWindow_->raise();
    bpWindow_->activateWindow();
}

QStringList MainWindow::breakpointFiles() const {
    QStringList out;
    for (auto it = editors_.cbegin(); it != editors_.cend(); ++it)
        if (!allBreakpointRows(it.value()).isEmpty()) out << it.key();
    std::sort(out.begin(), out.end());
    return out;
}

bool MainWindow::breakpointsMuted() const { return muteAct_ && muteAct_->isChecked(); }

QStringList MainWindow::exceptionFilters() const {
    QStringList f;
    if (raisedAct_ && raisedAct_->isChecked()) f << QStringLiteral("raised");
    if (uncaughtAct_ && uncaughtAct_->isChecked()) f << QStringLiteral("uncaught");
    if (userUncaughtAct_ && userUncaughtAct_->isChecked()) f << QStringLiteral("userUnhandled");
    return f;
}

void MainWindow::applyExceptionFilters() {
    const QStringList f = exceptionFilters();
    for (DebugSession *d : liveDebugSessions()) d->setExceptionFilters(f);
}

QString MainWindow::breakpointTip(EditorWidget *ed, int row) const {
    if (!ed || !hasBreakpointAt(ed, row)) return {};
    QStringList lines;
    const bool on = isBreakpointEnabled(ed, row);
    const BreakpointProps p = breakpointProps(ed, row);
    if (!p.logMessage.isEmpty()) lines << (on ? tr("Logpoint") : tr("Logpoint (disabled)"));
    else lines << (on ? tr("Breakpoint") : tr("Breakpoint (disabled)"));
    if (rowHas(ed, LM::UnverifiedBreakpoint, row))
        lines << tr("Not bound by the debugger yet");
    if (!p.condition.trimmed().isEmpty()) lines << tr("Condition: %1").arg(p.condition.trimmed());
    if (!p.hitCondition.trimmed().isEmpty())
        lines << tr("Hit count: %1").arg(p.hitCondition.trimmed());
    if (!p.logMessage.isEmpty()) lines << tr("Logs: %1").arg(p.logMessage);
    if (p.removeOnHit) lines << tr("Removed once hit");
    if (breakpointsMuted()) lines << tr("Breakpoints are muted");
    return lines.join(QLatin1Char('\n'));
}
