// src/breakpointswindow.h
//
// Debug > View Breakpoints (Ctrl+Shift+F8, Cmd+Shift+F8 on a Mac, PyCharm's
// key): every breakpoint in the open files, grouped by file, with its
// checkbox, its line and what it carries (condition, hit count, log message).
// Double-click goes to it; Edit opens the same dialog as the dot's menu.
// Below the list: the exception breakpoints debugpy offers (raised, uncaught,
// user-uncaught) and Mute Breakpoints. Non-modal, and rebuilt whenever the
// window's breakpoints change.
//
// Only open files are listed because breakpoints live on the tab's markers
// and are not saved (see project.h).
#pragma once

#include <QDialog>
#include <QPointer>

class MainWindow;
class QCheckBox;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

class BreakpointsWindow : public QDialog {
    Q_OBJECT

public:
    explicit BreakpointsWindow(MainWindow *win);

    QTreeWidget *tree() const { return tree_; }
    QCheckBox *muteBox() const { return mute_; }
    QCheckBox *raisedBox() const { return raised_; }
    QCheckBox *uncaughtBox() const { return uncaught_; }
    QCheckBox *userUncaughtBox() const { return userUncaught_; }
    QPushButton *editButton() const { return edit_; }
    QPushButton *removeButton() const { return remove_; }
    QPushButton *removeAllButton() const { return removeAll_; }

    void refresh();

private:
    void onItemChanged(QTreeWidgetItem *item, int column);
    void goTo(QTreeWidgetItem *item);
    void updateButtons();
    // The selected breakpoint's file and 0-based row; false for none (a file
    // row, or nothing).
    bool selected(QString *path, int *row) const;

    QPointer<MainWindow> win_;
    QTreeWidget *tree_ = nullptr;
    QCheckBox *mute_ = nullptr;
    QCheckBox *raised_ = nullptr;
    QCheckBox *uncaught_ = nullptr;
    QCheckBox *userUncaught_ = nullptr;
    QPushButton *edit_ = nullptr;
    QPushButton *remove_ = nullptr;
    QPushButton *removeAll_ = nullptr;
    bool filling_ = false;
    bool toggling_ = false;  // in onItemChanged(): the tree must not be cleared
};
