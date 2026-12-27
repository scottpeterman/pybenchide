// src/editcommands.h
//
// The Edit menu's own commands, on an EditorWidget: Toggle Comment, Duplicate
// Line and Go to Line. Kept out of MainWindow so they test without a window.
// Undo, cut, copy, paste, select all and indent are the widget's already.
//
// Each edit is one undo step: UndoManager::mark() closes whatever typing came
// before, and again after, so Cmd+Z takes back the whole command.
//
// None of them edits a read-only buffer (a library file behind its bar):
// EditorWidget::setReadOnly() guards the user's keys, not document() edits,
// so the check is made here.
#pragma once

#include <QString>

namespace acedqt {
class EditorWidget;
}

namespace editcmd {

// The line-comment marker for an editor mode, "#" for "python". Empty for a
// mode with no line comment (markdown, html, json, plain text).
QString lineCommentFor(const QString &mode);

// Comment or uncomment every line the selection touches, or the caret's line.
// A selection ending at column 0 of a later row leaves that row out, as in
// every editor. If every non-blank line already starts with the marker (after
// its indent) they are uncommented, removing one following space too;
// otherwise "marker " goes in at the smallest indent of those lines, so a
// commented block keeps its shape (VS Code's style, and what flake8 accepts).
// Blank lines are left alone. False if nothing was done: read-only, no marker
// for the mode, or only blank lines.
bool toggleComment(acedqt::EditorWidget *ed, const QString &marker);

// PyCharm's Cmd+D. With a selection, a copy goes in right after it and is
// selected. Without one, the caret's line is copied below it and the caret
// moves down onto the copy, in the same column.
bool duplicate(acedqt::EditorWidget *ed);

// "42" or "42:7", 1-based, as PyCharm's Go to Line takes them; spaces and a
// ',' in place of ':' are accepted. Out-of-range numbers are clamped to the
// document, so "9999" means the last line. Returns false for text that is not
// a line number at all; row and column are 0-based (column in bytes).
bool parseLineSpec(const QString &spec, int *row, int *column);

// Makes the buffer read `text` by changing only the lines that differ, as one
// undo step, so breakpoints, folds and the caret stay with their lines.
// Returns how many lines changed; 0 for none, or read-only.
int applyText(acedqt::EditorWidget *ed, const QString &text);

}  // namespace editcmd
