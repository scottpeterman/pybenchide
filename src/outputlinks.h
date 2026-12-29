// src/outputlinks.h
//
// The places a run's output names, as links: a traceback's
// File "x.py", line 42, and the x.py:42: that pytest and warnings print at
// the start of a line. A click opens the line.
//
// The links are a syntax highlighter's formats, not text in the document, so
// output that arrives in pieces is matched once the line is whole and Copy
// gives what the program wrote.
#pragma once

#include <QHash>
#include <QPoint>
#include <QString>
#include <QSyntaxHighlighter>
#include <QVector>

class QPlainTextEdit;

namespace outputlinks {

struct Link {
    QString path;   // as printed
    int row = 0;    // 0-based
    int start = 0;  // the text to underline, in the line
    int length = 0;
};
QVector<Link> find(const QString &line);

// `path` as printed, against the folder the program ran in. Empty for what
// is never looked up: <string>, <frozen os>, and a network path the program
// did not run from. Looking at \\host\share makes Windows log in to it, and
// output is not to be trusted with that.
QString resolve(const QString &path, const QString &baseDir);

// The same for a program elsewhere, whose remoteRoot is baseDir here.
QString resolveRemote(const QString &path, const QString &baseDir, const QString &remoteRoot);

}  // namespace outputlinks

class OutputLinks : public QSyntaxHighlighter {
    Q_OBJECT

public:
    explicit OutputLinks(QPlainTextEdit *view);

    // Where the program runs: what its relative paths are against.
    void setBaseDir(const QString &dir);
    // For a program on another machine: its folder there, which is baseDir
    // here. An absolute path outside it is a file over there, and no link.
    // Empty when the paths are this machine's.
    void setRemoteRoot(const QString &dir);
    void setDark(bool dark);

    // The link under a point of the viewport. False when there is none.
    bool linkAt(const QPoint &viewportPos, QString *path, int *row) const;

Q_SIGNALS:
    void activated(const QString &path, int row);

protected:
    void highlightBlock(const QString &text) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QString fileFor(const QString &printed) const;  // empty: not a file

    QPlainTextEdit *view_;
    QString baseDir_;
    QString remoteRoot_;
    bool dark_ = false;
    QPoint pressed_;
    bool pressOnLink_ = false;
    // Printed path -> file. A traceback in a loop names the same few files
    // thousands of times, and each look is a trip to the disk.
    mutable QHash<QString, QString> files_;
};
