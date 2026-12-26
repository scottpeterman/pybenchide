// src/mainwindow_panel.cpp
//
// MainWindow: the bottom panel: Messages, Debugger log, terminals.
// One of the mainwindow*.cpp files; see mainwindow.h for the class and
// mainwindow_p.h for what they share.
#include "mainwindow_p.h"

#include <QTextBlock>
#include <functional>

#include "findinfiles.h"
#include "packagesview.h"

void MainWindow::appendConsole(const QString &text, bool isError) {
    appendTo(console_, text, isError);
}

void MainWindow::appendRun(RunInstance *inst, const QString &text, bool isError) {
    if (inst && inst->console) appendTo(inst->console, text, isError);
}

namespace {

// Appends with `insert`, and follows the end only if the view was at it:
// scrolled back, it stays on the lines being read. By line and not by scroll
// position, since a full view drops its oldest lines for the new ones.
void appendFollowing(QPlainTextEdit *view, const std::function<void(QTextCursor &)> &insert) {
    QScrollBar *bar = view->verticalScrollBar();
    const bool atEnd = bar->value() >= bar->maximum();
    const QTextCursor top = view->cursorForPosition(QPoint(0, 0));
    const int into = bar->value() - top.block().firstLineNumber();
    QTextCursor c(view->document());
    c.movePosition(QTextCursor::End);
    insert(c);
    bar->setValue(atEnd ? bar->maximum() : top.block().firstLineNumber() + into);
}

}  // namespace

void MainWindow::appendTo(QPlainTextEdit *view, const QString &text, bool isError) {
    QTextCharFormat fmt;
    // A red that reads on either background.
    if (isError) fmt.setForeground(dark_ ? QColor(0xff, 0x6b, 0x6b) : QColor(0xc6, 0x28, 0x28));
    appendFollowing(view, [&](QTextCursor &c) { c.insertText(text, fmt); });
}

void MainWindow::appendLog(const QString &text) {
    appendFollowing(debugLog_, [&](QTextCursor &c) { c.insertText(text); });
}

// --- terminals ---------------------------------------------------------------

QList<TerminalTab *> MainWindow::terminals() const {
    QList<TerminalTab *> out;
    for (int i = 0; i < panel_->count(); ++i)
        if (auto *t = qobject_cast<TerminalTab *>(panel_->widget(i))) out << t;
    return out;
}

void MainWindow::applyTerminalColors(TerminalTab *t) {
    t->setColors(palette_, dark_);
    t->setTerminalFont(terminalFont());
}

TerminalTab *MainWindow::newTerminal() {
    QString shell;
    QStringList args;
    TerminalTab::defaultShell(&shell, &args);
    const QString dir = project_ ? project_->root() : QDir::homePath();

    // "Terminal N": one more than the highest open, so closing the last one
    // starts the count again.
    int n = 0;
    for (int i = 0; i < panel_->count(); ++i) {
        if (!qobject_cast<TerminalTab *>(panel_->widget(i)) ||
            panel_->widget(i)->property("runTerminal").toBool())
            continue;
        n = std::max(n, panel_->widget(i)->property("terminalNumber").toInt());
    }
    auto *t = new TerminalTab(panel_);
    t->setProperty("terminalNumber", n + 1);
    applyTerminalColors(t);
    const QString name = tr("Terminal %1").arg(n + 1);
    const int idx = panel_->addTab(t, name);
    panel_->setTabToolTip(idx, QDir::toNativeSeparators(dir));
    panel_->setCurrentIndex(idx);
    QString err;
    if (!t->start(shell, args, {}, dir, &err)) {
        appendConsole(tr("[pybenchide] cannot start %1: %2\n").arg(shell, err), true);
        panel_->removeTab(panel_->indexOf(t));
        delete t;
        panel_->setCurrentWidget(console_);
        return nullptr;
    }
    connect(t, &TerminalTab::finished, this, [this, t, name](int code) {
        const int i = panel_->indexOf(t);
        if (i >= 0) panel_->setTabText(i, tr("%1 (exited %2)").arg(name).arg(code));
    });
    // The project's venv, activated the way its own activate script does it,
    // as VS Code does. PATH set in the environment alone does not last on a
    // Mac: the login shell's /etc/zprofile runs path_helper, which puts
    // /usr/bin back in front of the venv.
    if (project_) {
        const QString cmd = TerminalTab::activationCommand(
            shell, TerminalTab::venvForPython(project_->effectivePython()));
        if (!cmd.isEmpty()) t->send(cmd.toUtf8() + "\r");
    }
    t->setFocus(Qt::OtherFocusReason);
    return t;
}

TerminalTab *MainWindow::launchInTerminal(RunInstance *inst, const QStringList &args,
                                          const QString &cwd, const QStringList &env,
                                          QString *error) {
    if (args.isEmpty()) {
        *error = tr("no command");
        return nullptr;
    }
    auto *t = new TerminalTab(panel_);
    t->setProperty("runTerminal", true);
    applyTerminalColors(t);
    const QString name =
        inst->script().isEmpty() ? inst->title() : QFileInfo(inst->script()).fileName();
    int idx;
    // The run's last tab is reused: its place in the panel, not its process.
    if (TerminalTab *old = inst->terminal) {
        idx = panel_->indexOf(old);
        const QSignalBlocker block(panel_);  // selection follows below, once
        panel_->insertTab(idx, t, name);
        panel_->removeTab(idx + 1);
        old->deleteLater();  // ends its process, if it somehow outlived its run
    } else {
        // Next to the run's own tab.
        const QSignalBlocker block(panel_);
        idx = panel_->insertTab(panel_->indexOf(inst->box) + 1, t, name);
    }
    inst->terminal = t;
    panel_->setTabToolTip(idx, QDir::toNativeSeparators(cwd));
    panel_->setCurrentIndex(idx);
    if (!t->start(args.first(), args.mid(1), env, cwd, error)) return nullptr;
    QPointer<RunInstance> guard(inst);
    connect(t, &TerminalTab::finished, this, [this, t, guard, name](int code) {
        const int i = panel_->indexOf(t);
        // After Stop, debugpy's launcher ends with the script's SIGKILL status
        // (247 on Unix), which read like a crash.
        if (i >= 0)
            panel_->setTabText(i, guard && guard->stopRequested && t == guard->terminal
                                      ? tr("%1 (stopped)").arg(name)
                                      : tr("%1 (exited %2)").arg(name).arg(code));
    });
    t->setFocus(Qt::OtherFocusReason);  // so input() can be answered at once
    return t;
}

void MainWindow::closePanelTab(int index) {
    QWidget *w = panel_->widget(index);
    if (w == console_) return;
    // A run's output tab: closing it while the run goes on stops the run,
    // and the tab is gone at once; the instance follows when the run ends.
    for (RunInstance *inst : std::as_const(runs_)) {
        if (w != inst->box || inst->closing) continue;
        if (inst->isActive()) {
            inst->closing = true;
            panel_->removeTab(index);
            if (inst == current_) {
                clearExecution();
                clearPausedViews();
                current_ = nullptr;
                if (RunInstance *next = runForWidget(panel_->currentWidget())) selectRun(next);
                else selectRun(nullptr);
            }
            inst->stop();
        } else {
            removeRun(inst);
        }
        return;
    }
    if (w == problems_) return;
    if (w == refs_ || (w && (w == findFiles_ || w == packages_))) {
        panel_->removeTab(index);
        return;
    }
    if (w == debugLog_) {
        trafficAct_->setChecked(false);  // removes the tab
        return;
    }
    if (auto *t = qobject_cast<TerminalTab *>(w)) {
        panel_->removeTab(index);
        t->terminate();
        t->deleteLater();
        // Its finished() may not come any more.
        if (packages_ && t == setupTerm_) {
            packages_->setBusy(false);
            packages_->refresh();
        }
    }
}

// --- fonts -------------------------------------------------------------------
