// src/pluginimage.h
//
// The `image` part of a plugin tab: one picture, to be looked at closely. It
// is fitted, zoomed and dragged here, without asking the plugin.
//
// The picture is a file on this machine or it isn't shown, as in a document.
// One that was drawn from something sharper (an SVG, a diagram) comes with
// the `size` it has at 100%, and zoomed() says how many dots it is shown
// with, so that the plugin can send one with as many. The place that is being
// looked at stays through that.
#pragma once

#include <QAbstractScrollArea>
#include <QImage>
#include <QPointF>
#include <QSizeF>
#include <QString>
#include <QTimer>

class QMenu;

class PluginImage : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit PluginImage(QWidget *parent = nullptr);

    // Reads the file, again if it is the same one. `size`: at 100%; none is
    // one dot of the picture to one of the screen. An empty path shows none.
    void setSource(const QString &path, const QSizeF &size = QSizeF());
    // Shown where there is no picture.
    void setText(const QString &text);
    void setDark(bool dark);

    void fit();  // all of it, but no larger than 100%; and as the tab is resized
    void setZoom(double zoom);
    // Keeps what is at `at`, in the viewport, where it is.
    void zoomBy(double factor, const QPointF &at);
    void zoomIn();
    void zoomOut();

    bool isFitted() const { return fitted_; }
    double zoom() const { return zoom_; }
    double dots() const;  // of the screen, for each unit of size()
    QSizeF size100() const;
    QString message() const { return image_.isNull() ? text_ : QString(); }
    const QImage &image() const { return image_; }
    QMenu *buildMenu();  // the caller owns it
    QRectF pictureRect() const;  // in the viewport

Q_SIGNALS:
    // A moment after it has changed: not for every step of a wheel.
    void zoomed(double zoom, bool fitted, double dots);

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    bool viewportEvent(QEvent *e) override;

private:
    double fitZoom() const;
    void apply(double zoom, const QPointF &at);
    void layOut();
    void changed();
    void settle();

    QImage image_;
    QImage small_;  // made to size once the zoom rests: smoother than shrinking as it is drawn
    QSizeF size_;
    QString text_, said_;  // what the plugin says, and why a picture isn't shown
    bool dark_ = false;
    bool fitted_ = true;
    double zoom_ = 1;
    QPoint dragFrom_;
    bool dragging_ = false;
    QTimer settle_;
    double toldZoom_ = 0, toldDots_ = 0;
    bool toldFitted_ = false;
};
