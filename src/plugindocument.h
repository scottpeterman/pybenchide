// src/plugindocument.h
//
// The `document` part of a plugin tab: headings, paragraphs, lists, tables,
// code, quotes and pictures, to be read. The plugin describes it as blocks
// (docs/PLUGINS.md) and it is drawn from them here, in this window's colours.
//
// What a plugin sends is somebody else's text. It never comes as HTML: every
// piece of it is escaped into the HTML made here, a link goes nowhere by
// itself (the plugin is told of the click), and a picture is a file on this
// machine or it isn't shown.
#pragma once

#include <QFont>
#include <QHash>
#include <QPixmap>
#include <QJsonArray>
#include <QTimer>
#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMenu;
class QTextBrowser;

// Pictures as they were last made to fit, so that a page drawn again (a tick,
// a saved file, larger text) doesn't read them all again.
struct PictureCache {
    struct Made {
        QString stamp;  // the file, and the size it was made for
        QPixmap picture;
    };
    QHash<QString, Made> made;  // by path
};

class PluginDocument : public QWidget {
    Q_OBJECT

public:
    explicit PluginDocument(QWidget *parent = nullptr);

    // Replaces what is shown. The place that was being read is kept, for a
    // file that has changed; scrollTo("") goes to the top of a new one.
    void setBlocks(const QJsonArray &blocks);
    void scrollTo(const QString &anchor);
    // `code`: the editor's font. Its size is the text's too, so View > Zoom
    // works here.
    void setLook(const QFont &code, bool dark);

    // Opens the find line, or steps when it is open already.
    void showFind();
    bool findNext(bool backwards = false);
    bool savePdf(const QString &path, QString *error = nullptr);

    QTextBrowser *view() const { return view_; }
    QLineEdit *findField() const { return find_; }
    QMenu *buildMenu(const QPoint &viewportPos);  // the caller owns it
    // As a click on the nth link in the text does. For the tests.
    void follow(int link);
    int linkCount() const { return int(links_.size()); }
    int timesDrawn() const { return timesDrawn_; }

Q_SIGNALS:
    void linkActivated(const QString &href);
    void itemChecked(const QJsonValue &item, bool on);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Link {
        enum Kind { Href, Copy, Check } kind = Href;
        QString text;     // the address, or what Copy copies
        QJsonValue item;  // Check's
        bool on = false;
    };
    struct Html;  // makes it

    void render();
    void layOut();  // the margins, for the width there is
    int linkAt(const QPoint &viewportPos) const;

    QTextBrowser *view_;
    QWidget *findRow_;
    QLineEdit *find_;
    QLabel *findSays_;
    QJsonArray blocks_;
    QFont code_;
    bool dark_ = false;
    QVector<Link> links_;
    QVector<QPixmap> images_;
    PictureCache cache_;
    int timesDrawn_ = 0;
    int drawnFor_ = 0;   // the width the pictures were made to fit
    QTimer resized_;     // after a drag has ended, to fit them again
    int pictureWidth() const;
};
