// src/pluginimage.cpp
#include "pluginimage.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QImageReader>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

#include "fsutil.h"

namespace {
constexpr double kStep = 1.25;
constexpr double kLargest = 32;
constexpr double kSmallest = 0.01;
constexpr double kWidest = 1e6;  // of what can be scrolled over
}  // namespace

PluginImage::PluginImage(QWidget *parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    settle_.setSingleShot(true);
    settle_.setInterval(150);
    connect(&settle_, &QTimer::timeout, this, &PluginImage::settle);
}

void PluginImage::setSource(const QString &path, const QSizeF &size) {
    const QSizeF before = size100();
    // The middle of what is seen, as a share of the picture.
    const QRectF was = pictureRect();
    const QPointF middle = QRectF(viewport()->rect()).center();
    const QPointF share = was.isEmpty() ? QPointF(0.5, 0.5)
                                        : QPointF((middle.x() - was.x()) / was.width(),
                                                  (middle.y() - was.y()) / was.height());
    image_ = QImage();
    small_ = QImage();
    size_ = size.isValid() && !size.isEmpty() ? size : QSizeF();
    said_.clear();
    if (!path.isEmpty()) {
        const QString name = QFileInfo(path).fileName();
        if (!fsutil::isLocalFilePath(path)) {
            said_ = tr("Not a file on this machine: %1").arg(path);
        } else {
            QImageReader r(path);
            r.setDecideFormatFromContent(true);  // a .png that is a JPEG is common
            r.setAutoTransform(true);
            if (!r.read(&image_) || image_.isNull()) {
                image_ = QImage();
                said_ = tr("%1 can't be shown: %2").arg(name, r.errorString());
            }
        }
    }
    if (fitted_) zoom_ = fitZoom();
    layOut();
    if (!fitted_ && !image_.isNull()) {
        const QSizeF now = size100() * zoom_;
        horizontalScrollBar()->setValue(int(std::lround(share.x() * now.width() - middle.x())));
        verticalScrollBar()->setValue(int(std::lround(share.y() * now.height() - middle.y())));
    }
    // Another picture: its plugin wants to know how it is shown, even if that
    // is as the last one was.
    if (size100() != before) toldZoom_ = 0;
    changed();
}

void PluginImage::setText(const QString &text) {
    text_ = text;
    viewport()->update();
}

void PluginImage::setDark(bool dark) {
    dark_ = dark;
    viewport()->update();
}

QSizeF PluginImage::size100() const {
    if (image_.isNull()) return {};
    return size_.isValid() ? size_ : QSizeF(image_.size()) / devicePixelRatioF();
}

double PluginImage::dots() const { return zoom_ * devicePixelRatioF(); }

double PluginImage::fitZoom() const {
    const QSizeF s = size100();
    if (s.isEmpty()) return 1;
    // As it is with no scroll bars, which fitting it does away with.
    const QSizeF room = maximumViewportSize();
    return std::clamp(std::min(room.width() / s.width(), room.height() / s.height()), kSmallest, 1.0);
}

QRectF PluginImage::pictureRect() const {
    const QSizeF s = size100() * zoom_;
    if (s.isEmpty()) return {};
    const QSizeF v = viewport()->size();
    return {s.width() <= v.width() ? std::floor((v.width() - s.width()) / 2) : -double(horizontalScrollBar()->value()),
            s.height() <= v.height() ? std::floor((v.height() - s.height()) / 2) : -double(verticalScrollBar()->value()),
            s.width(), s.height()};
}

void PluginImage::layOut() {
    const QSizeF s = fitted_ ? QSizeF(0, 0) : size100() * zoom_;
    // Twice: a bar that appears takes room, which can call for the other.
    for (int i = 0; i < 2; ++i) {
        const QSize v = viewport()->size();
        horizontalScrollBar()->setPageStep(v.width());
        verticalScrollBar()->setPageStep(v.height());
        horizontalScrollBar()->setSingleStep(24);
        verticalScrollBar()->setSingleStep(24);
        horizontalScrollBar()->setRange(0, std::max(0, int(std::ceil(s.width())) - v.width()));
        verticalScrollBar()->setRange(0, std::max(0, int(std::ceil(s.height())) - v.height()));
    }
    viewport()->update();
}

void PluginImage::apply(double zoom, const QPointF &at) {
    if (image_.isNull()) return;
    const QSizeF s = size100();
    const double most = std::min(kLargest, kWidest / std::max({s.width(), s.height(), 1.0}));
    zoom = std::clamp(zoom, std::min(kSmallest, fitZoom()), std::max(most, 1.0));
    const QRectF r = pictureRect();
    const QPointF on = (at - r.topLeft()) / zoom_;
    fitted_ = false;
    zoom_ = zoom;
    layOut();
    const QPointF to = on * zoom_ - at;
    horizontalScrollBar()->setValue(int(std::lround(to.x())));
    verticalScrollBar()->setValue(int(std::lround(to.y())));
    changed();
}

void PluginImage::fit() {
    fitted_ = true;
    zoom_ = fitZoom();
    layOut();
    changed();
}

void PluginImage::setZoom(double zoom) {
    if (image_.isNull()) {  // for the picture to come
        fitted_ = false;
        zoom_ = std::clamp(zoom, kSmallest, kLargest);
        return;
    }
    apply(zoom, QRectF(viewport()->rect()).center());
}

void PluginImage::zoomBy(double factor, const QPointF &at) { apply(zoom_ * factor, at); }
void PluginImage::zoomIn() { zoomBy(kStep, QRectF(viewport()->rect()).center()); }
void PluginImage::zoomOut() { zoomBy(1 / kStep, QRectF(viewport()->rect()).center()); }

void PluginImage::changed() {
    small_ = QImage();
    viewport()->update();
    settle_.start();
}

void PluginImage::settle() {
    if (image_.isNull()) return;
    const QSize to = (size100() * dots()).toSize().expandedTo({1, 1});
    if (to.width() < image_.width() && to.height() < image_.height()) {
        small_ = image_.scaled(to, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        viewport()->update();
    }
    if (toldZoom_ == zoom_ && toldDots_ == dots() && toldFitted_ == fitted_) return;
    toldZoom_ = zoom_;
    toldDots_ = dots();
    toldFitted_ = fitted_;
    Q_EMIT zoomed(zoom_, fitted_, dots());
}

// --- drawing and the mouse -----------------------------------------------------

void PluginImage::paintEvent(QPaintEvent *e) {
    QPainter p(viewport());
    p.fillRect(e->rect(), palette().color(QPalette::Base));
    if (image_.isNull()) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(viewport()->rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap,
                   said_.isEmpty() ? text_ : said_);
        return;
    }
    const QRectF r = pictureRect();
    if (image_.hasAlphaChannel()) {
        // Squares, so that what is see-through can be told from white.
        constexpr int side = 8;
        QPixmap tile(side * 2, side * 2);
        tile.fill(dark_ ? QColor(0x3a, 0x3e, 0x44) : QColor(0xff, 0xff, 0xff));
        QPainter t(&tile);
        const QColor other = dark_ ? QColor(0x2e, 0x32, 0x38) : QColor(0xe4, 0xe7, 0xeb);
        t.fillRect(0, 0, side, side, other);
        t.fillRect(side, side, side, side, other);
        t.end();
        p.setBrushOrigin(r.topLeft());
        p.fillRect(r & QRectF(e->rect()), QBrush(tile));
    }
    // Enlarged, a photo's own dots are what is being looked for.
    const double shown = r.width() * devicePixelRatioF() / image_.width();
    p.setRenderHint(QPainter::SmoothPixmapTransform, shown < 3 || size_.isValid());
    const QImage &from = small_.isNull() ? image_ : small_;
    // Only the part that is seen: Qt would clip it, but after scaling it all.
    const QRectF seen = r & QRectF(e->rect()).adjusted(-2, -2, 2, 2);
    if (seen.isEmpty()) return;
    const double sx = from.width() / r.width(), sy = from.height() / r.height();
    p.drawImage(seen, from, QRectF((seen.x() - r.x()) * sx, (seen.y() - r.y()) * sy,
                                   seen.width() * sx, seen.height() * sy));
}

void PluginImage::resizeEvent(QResizeEvent *e) {
    QAbstractScrollArea::resizeEvent(e);
    if (fitted_ && !image_.isNull() && zoom_ != fitZoom()) {
        zoom_ = fitZoom();
        changed();
    }
    layOut();
}

void PluginImage::wheelEvent(QWheelEvent *e) {
    if (!(e->modifiers() & Qt::ControlModifier)) {
        QAbstractScrollArea::wheelEvent(e);
        return;
    }
    if (const int d = e->angleDelta().y()) zoomBy(std::pow(kStep, d / 120.0), e->position());
    e->accept();
}

bool PluginImage::viewportEvent(QEvent *e) {
    if (e->type() == QEvent::NativeGesture) {  // a pinch, on a Mac's trackpad
        auto *g = static_cast<QNativeGestureEvent *>(e);
        if (g->gestureType() == Qt::ZoomNativeGesture) {
            zoomBy(std::max(0.1, 1 + g->value()), g->position());
            return true;
        }
    }
    return QAbstractScrollArea::viewportEvent(e);
}

void PluginImage::mousePressEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton) return;
    dragging_ = true;
    dragFrom_ = e->position().toPoint();
    if (horizontalScrollBar()->maximum() || verticalScrollBar()->maximum())
        viewport()->setCursor(Qt::ClosedHandCursor);
}

void PluginImage::mouseMoveEvent(QMouseEvent *e) {
    if (!dragging_) return;
    const QPoint by = e->position().toPoint() - dragFrom_;
    dragFrom_ = e->position().toPoint();
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - by.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() - by.y());
}

void PluginImage::mouseReleaseEvent(QMouseEvent *) {
    dragging_ = false;
    viewport()->unsetCursor();
}

void PluginImage::mouseDoubleClickEvent(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton) return;
    // Fitted at 100% already, a double click has nowhere else to go.
    if (fitted_) apply(1, e->position());
    else fit();
}

QMenu *PluginImage::buildMenu() {
    auto *menu = new QMenu(this);
    const auto add = [&](const QString &text, const char *name, const std::function<void()> &f) {
        QAction *a = menu->addAction(text, this, f);
        a->setObjectName(name);
        a->setEnabled(!image_.isNull());
    };
    add(tr("Fit"), "imageFit", [this] { fit(); });
    add(tr("Actual Size"), "imageActual", [this] { setZoom(1); });
    menu->addSeparator();
    add(tr("Copy Picture"), "imageCopy", [this] { QApplication::clipboard()->setImage(image_); });
    return menu;
}

void PluginImage::contextMenuEvent(QContextMenuEvent *e) {
    const std::unique_ptr<QMenu> menu(buildMenu());
    menu->exec(e->globalPos());
}
