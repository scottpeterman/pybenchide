// src/gotofile.h
//
// Navigate > Go to File: a list of the project's files that narrows as you
// type. Recently opened files first; with text, the best name first.
//
// A child of the window over the top of its centre, not a top-level popup: a
// Wayland compositor decides where those go and whether they get the
// keyboard, and this has to have it.
//
// The files are what Find in Files would search: the tree's exclusions and
// any folder with a pyvenv.cfg left out. They are listed on a worker thread
// each time it opens; the last list shows meanwhile.
#pragma once

#include <QFrame>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class QLabel;
class QLineEdit;
class QListWidget;

namespace gotofile {

// How well `pattern` matches `relPath` ("src/net/ssh.py"); 0 when it does
// not. Case is ignored. In order: the whole name, the name without its
// extension, its start, the start of a word in it, anywhere in it, its
// letters in order ("mwed" in mainwindow_editors), then the same for the
// path. A pattern with a / in it is matched against the path only.
int score(const QString &pattern, const QString &relPath);

// "name:42" or "name:42:7": the pattern, with the row and column (0-based)
// it asked for, or -1.
struct Query {
    QString pattern;
    int row = -1;
    int column = 0;
};
Query parse(const QString &text);

// The best `limit` of `files` (paths relative to the root), best first. With
// no pattern: `recent`, then the rest in their own order.
QStringList rank(const QString &pattern, const QStringList &files, const QStringList &recent,
                 int limit);

}  // namespace gotofile

class GoToFile : public QFrame {
    Q_OBJECT

public:
    explicit GoToFile(QWidget *window);
    ~GoToFile() override;

    // Shows it over `window` for `root`. `recent` are absolute paths, most
    // recent first; those outside root are ignored.
    void open(const QString &root, const QStringList &exclude, const QStringList &recent);

    QLineEdit *field() const { return field_; }
    QListWidget *list() const { return list_; }
    bool isListing() const { return listing_; }
    QStringList shown() const;  // relative paths, in order

Q_SIGNALS:
    // row is -1 when no line was asked for.
    void fileChosen(const QString &path, int row, int column);
    // Closed without choosing, by Esc: the focus goes back to the editor.
    void dismissed();

protected:
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void refill();
    void choose();
    void place();

    QLineEdit *field_ = nullptr;
    QListWidget *list_ = nullptr;
    QLabel *note_ = nullptr;
    QString root_;
    QStringList files_;   // relative, in the tree's order
    QStringList recent_;  // relative
    int generation_ = 0;
    bool listing_ = false;
    std::shared_ptr<std::atomic<bool>> cancel_;
};
