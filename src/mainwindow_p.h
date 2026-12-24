// src/mainwindow_p.h
//
// Private to the mainwindow*.cpp files: the includes they use, and the item
// data roles and marker helpers more than one of them needs. Not for any
// other file; MainWindow's interface is mainwindow.h.
#pragma once

#include "appstate.h"
#include "mainwindow.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextCursor>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "aced/document.h"
#include "aced/grammar.h"
#include "editcommands.h"
#include "findbar.h"
#include "gotofile.h"
#include "outputlinks.h"
#include "breakpointswindow.h"
#include "interpreterpicker.h"
#include "grammarpath.h"
#include "plugintab.h"
#include "projecttree.h"
#include "recents.h"
#include "runconfigdialog.h"
#include "terminaltab.h"
#include "toolicons.h"

#ifndef PYBENCHIDE_VERSION
#define PYBENCHIDE_VERSION "dev"
#endif

namespace mainwindow_detail {

using acedqt::EditorWidget;
using LM = acedqt::EditorWidget::LineMarker;

inline constexpr int kRefRole = Qt::UserRole + 1;
inline constexpr int kLoadedRole = Qt::UserRole + 2;
inline constexpr int kFrameRole = Qt::UserRole + 3;
inline constexpr int kExprRole = Qt::UserRole + 4;
inline constexpr int kPathRole = Qt::UserRole + 5;  // Problems and References rows
inline constexpr int kRowRole = Qt::UserRole + 6;
inline constexpr int kColRole = Qt::UserRole + 7;  // evaluateName, or the expression
inline constexpr int kLibraryRole = Qt::UserRole + 8;  // Call Stack: a library frame
// The run configuration box's special entries, as item data. A configuration's
// own entry carries its name, which can be neither of these.
// "\x01" "..." as two literals: a hex escape runs on through every hex digit
// after it, so "\x01current" and "\x01edit" are one out-of-range escape each,
// which MSVC refuses (C7744) and GCC and Clang only warn about.
inline const QString kCurrentFileItem = QStringLiteral("\x01" "current-file");
inline const QString kEditConfigsItem = QStringLiteral("\x01" "edit");
inline constexpr const char *kPlaceholder = "\u2026";  // the dummy child that makes an item expandable

inline bool rowHas(const EditorWidget *ed, LM kind, int row) {
    const std::vector<int> rows = ed->lineMarkerRows(kind);
    return std::binary_search(rows.begin(), rows.end(), row);
}

// Any kind of breakpoint on the row: verified, unverified or disabled.
inline bool hasBreakpointAt(const EditorWidget *ed, int row) {
    return rowHas(ed, LM::Breakpoint, row) || rowHas(ed, LM::UnverifiedBreakpoint, row) ||
           rowHas(ed, LM::DisabledBreakpoint, row);
}

}  // namespace mainwindow_detail

// Private header, included only by the mainwindow*.cpp files.
using namespace mainwindow_detail;
