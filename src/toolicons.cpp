// src/toolicons.cpp
#include "toolicons.h"

#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPixmapCache>

namespace toolicons {
namespace {

struct Colors {
    QColor green, red, blue, ink;
};

Colors colorsFor(bool dark) {
    // PyCharm's icon palette: their light and dark (Darcula) variants.
    if (dark) return {QColor("#499c54"), QColor("#c75450"), QColor("#548af7"), QColor("#afb1b3")};
    return {QColor("#59a869"), QColor("#db5860"), QColor("#3574f0"), QColor("#6c707e")};
}

QColor disabledColor(bool dark) { return dark ? QColor("#5a5d63") : QColor("#b9bdc5"); }

// Everything is drawn on a 16x16 grid, scaled to the target rectangle.
void draw(QPainter &p, Kind k, bool dark, bool disabled) {
    const Colors c = colorsFor(dark);
    const QColor grey = disabledColor(dark);
    const auto col = [&](const QColor &x) { return disabled ? grey : x; };
    p.setRenderHint(QPainter::Antialiasing);

    const auto arrowHead = [&p](QPointF tip, QPointF dir, const QColor &color) {
        // A filled head, 4 units long, pointing along dir.
        const QPointF n(-dir.y(), dir.x());
        QPainterPath h;
        h.moveTo(tip);
        h.lineTo(tip - dir * 4.0 + n * 3.0);
        h.lineTo(tip - dir * 4.0 - n * 3.0);
        h.closeSubpath();
        p.fillPath(h, color);
    };
    const auto stroke = [&p](const QColor &color, qreal w = 1.8) {
        QPen pen(color, w);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
    };
    // The statement being stepped: a dot under the arrows, in the ink colour.
    const auto statementDot = [&] {
        p.setPen(Qt::NoPen);
        p.setBrush(col(c.ink));
        p.drawEllipse(QPointF(8, 13.2), 1.9, 1.9);
    };

    switch (k) {
    case Kind::Start:
    case Kind::Continue: {
        QPainterPath tri;
        const qreal x0 = k == Kind::Continue ? 6.0 : 4.0;
        tri.moveTo(x0, 2.5);
        tri.lineTo(x0 + 9.5, 8);
        tri.lineTo(x0, 13.5);
        tri.closeSubpath();
        p.fillPath(tri, col(c.green));
        if (k == Kind::Continue) p.fillRect(QRectF(2, 2.5, 2.2, 11), col(c.green));
        break;
    }
    case Kind::Debug: {
        // A beetle seen from above: legs, a body, a head, two feelers.
        const QColor g = col(c.green);
        stroke(g, 1.3);
        for (qreal y : {6.2, 9.0, 11.8}) {
            p.drawLine(QPointF(2.0, y - 0.6), QPointF(4.6, y));
            p.drawLine(QPointF(14.0, y - 0.6), QPointF(11.4, y));
        }
        p.drawLine(QPointF(6.6, 3.6), QPointF(5.2, 1.6));
        p.drawLine(QPointF(9.4, 3.6), QPointF(10.8, 1.6));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawEllipse(QPointF(8, 4.6), 2.3, 1.8);
        p.drawEllipse(QRectF(4.2, 5.6, 7.6, 9.0));
        // The split between the wing cases, so it reads as a bug at 16 px.
        stroke(dark ? QColor("#2b2d30") : QColor("#ffffff"), 0.9);
        p.drawLine(QPointF(8, 6.6), QPointF(8, 13.8));
        break;
    }
    case Kind::Pause:
        p.fillRect(QRectF(3.5, 2.5, 3, 11), col(c.blue));
        p.fillRect(QRectF(9.5, 2.5, 3, 11), col(c.blue));
        break;
    case Kind::Stop:
        p.setPen(Qt::NoPen);
        p.setBrush(col(c.red));
        p.drawRoundedRect(QRectF(3, 3, 10, 10), 1.5, 1.5);
        break;
    case Kind::Rerun: {
        // Most of a circle, clockwise, its head at the top right.
        stroke(col(c.green), 1.9);
        p.drawArc(QRectF(3, 3.2, 10, 10), 60 * 16, 290 * 16);
        arrowHead(QPointF(14.6, 6.4), QPointF(0.55, 0.835), col(c.green));
        break;
    }
    case Kind::StepOver: {
        // An arc from the left over the top, coming down on the right.
        stroke(col(c.blue));
        QPainterPath arc;
        arc.moveTo(2.5, 9.5);
        arc.cubicTo(2.5, 2.0, 13.0, 2.0, 13.0, 7.0);
        p.drawPath(arc);
        arrowHead(QPointF(13.0, 10.5), QPointF(0, 1), col(c.blue));
        statementDot();
        break;
    }
    case Kind::StepInto:
        stroke(col(c.blue));
        p.drawLine(QPointF(8, 1.5), QPointF(8, 6.5));
        arrowHead(QPointF(8, 10.0), QPointF(0, 1), col(c.blue));
        statementDot();
        break;
    case Kind::StepOut:
        stroke(col(c.blue));
        p.drawLine(QPointF(8, 9.5), QPointF(8, 5.0));
        arrowHead(QPointF(8, 1.5), QPointF(0, -1), col(c.blue));
        statementDot();
        break;
    case Kind::Breakpoint:
        p.setPen(Qt::NoPen);
        p.setBrush(col(c.red));
        p.drawEllipse(QPointF(8, 8), 5.2, 5.2);
        break;
    case Kind::Terminal: {
        stroke(col(c.ink), 1.3);
        p.drawRoundedRect(QRectF(1.5, 2.5, 13, 11), 1.5, 1.5);
        stroke(col(c.green), 1.6);
        p.drawPolyline(QVector<QPointF>{{4.2, 6.0}, {6.6, 8.0}, {4.2, 10.0}});
        stroke(col(c.ink), 1.6);
        p.drawLine(QPointF(8.2, 10.5), QPointF(11.5, 10.5));
        break;
    }
    case Kind::RunConfigs: {
        // A small play triangle on a list: "what Start runs".
        stroke(col(c.ink), 1.5);
        p.drawLine(QPointF(7.5, 4), QPointF(14, 4));
        p.drawLine(QPointF(7.5, 8), QPointF(14, 8));
        p.drawLine(QPointF(7.5, 12), QPointF(14, 12));
        QPainterPath tri;
        tri.moveTo(1.5, 4.5);
        tri.lineTo(6.0, 8);
        tri.lineTo(1.5, 11.5);
        tri.closeSubpath();
        p.fillPath(tri, col(c.green));
        break;
    }
    }
}

class Engine : public QIconEngine {
public:
    Engine(Kind k, bool dark) : kind_(k), dark_(dark) {}
    void paint(QPainter *p, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        p->save();
        p->translate(rect.topLeft());
        p->scale(rect.width() / 16.0, rect.height() / 16.0);
        draw(*p, kind_, dark_, mode == QIcon::Disabled);
        p->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override {
        const QSize px = size * scale;
        const QString key = QStringLiteral("pybenchide-icon-%1-%2-%3-%4x%5")
                                .arg(int(kind_))
                                .arg(dark_)
                                .arg(int(mode))
                                .arg(px.width())
                                .arg(px.height());
        QPixmap pm;
        if (QPixmapCache::find(key, &pm)) return pm;
        pm = QPixmap(px);
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            paint(&p, QRect(QPoint(0, 0), px), mode, state);
        }
        pm.setDevicePixelRatio(scale);
        QPixmapCache::insert(key, pm);
        return pm;
    }
    QIconEngine *clone() const override { return new Engine(kind_, dark_); }
    QString key() const override { return QStringLiteral("pybenchide-toolicons"); }

private:
    Kind kind_;
    bool dark_;
};

}  // namespace

QIcon icon(Kind kind, bool dark) { return QIcon(new Engine(kind, dark)); }

}  // namespace toolicons
