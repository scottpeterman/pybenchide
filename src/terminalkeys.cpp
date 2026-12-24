// src/terminalkeys.cpp
#include "terminalkeys.h"

#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>

#include "qtpyte/terminalwidget.h"

namespace {

// The key marked Control: Qt calls that Meta on a Mac, and Command Control.
#ifdef Q_OS_MACOS
constexpr Qt::KeyboardModifier kControl = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier kControl = Qt::ControlModifier;
#endif

bool isControlCharacter(int key) {
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return true;
    switch (key) {
    case Qt::Key_BracketLeft:
    case Qt::Key_BracketRight:
    case Qt::Key_Backslash:
    case Qt::Key_AsciiCircum:
    case Qt::Key_Underscore:
    case Qt::Key_At:
    case Qt::Key_Space:
        return true;
    default:
        return false;
    }
}

}  // namespace

TerminalKeys::TerminalKeys(qtpyte::TerminalWidget *terminal) : QObject(terminal), term_(terminal) {
    terminal->installEventFilter(this);
}

bool TerminalKeys::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)
        return QObject::eventFilter(watched, event);
    auto *k = static_cast<QKeyEvent *>(event);
    const Qt::KeyboardModifiers mods = k->modifiers() & ~Qt::KeypadModifier;
    if (event->type() == QEvent::ShortcutOverride) {
        // Accepted, the key comes back as an ordinary KeyPress, and no
        // shortcut sees it.
        const bool control = mods == kControl && isControlCharacter(k->key());
        const bool own = mods == (Qt::ControlModifier | Qt::ShiftModifier) &&
                         (k->key() == Qt::Key_C || k->key() == Qt::Key_V || k->key() == Qt::Key_A);
        if (control || own) {
            event->accept();
            return true;
        }
        return QObject::eventFilter(watched, event);
    }
    if (k->key() == Qt::Key_Tab && mods == Qt::NoModifier) {
        term_->send(QStringLiteral("\t"));
        return true;
    }
    if (k->key() == Qt::Key_Backtab && (mods == Qt::NoModifier || mods == Qt::ShiftModifier)) {
        term_->send(QStringLiteral("\x1b[Z"));
        return true;
    }
#ifdef Q_OS_MACOS
    // Command+C and Command+V, as in every Mac terminal.
    if (mods == Qt::ControlModifier && k->key() == Qt::Key_C) {
        if (term_->hasSelection()) term_->copySelection();
        return true;
    }
    if (mods == Qt::ControlModifier && k->key() == Qt::Key_V) {
        term_->paste(QApplication::clipboard()->text());
        return true;
    }
#endif
    return QObject::eventFilter(watched, event);
}
