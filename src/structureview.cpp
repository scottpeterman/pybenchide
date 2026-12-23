// src/structureview.cpp
#include "structureview.h"

#include <QHeaderView>
#include <QKeyEvent>
#include <QPainter>
#include <QPixmap>

namespace {

constexpr int kStart = Qt::UserRole;       // first row of the definition
constexpr int kEnd = Qt::UserRole + 1;     // last
constexpr int kRow = Qt::UserRole + 2;     // the name's
constexpr int kColumn = Qt::UserRole + 3;
constexpr int kName = Qt::UserRole + 4;    // "Router.connect"

}  // namespace

StructureView::StructureView(QWidget *parent) : QTreeWidget(parent) {
    setObjectName("structure");
    setHeaderHidden(true);
    setUniformRowHeights(true);
    setExpandsOnDoubleClick(false);  // a click has already gone there
    connect(this, &QTreeWidget::itemClicked, this, &StructureView::choose);
    connect(this, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *it) {
        if (!filling_) collapsed_[path_].insert(it->data(0, kName).toString());
    });
    connect(this, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *it) {
        if (!filling_) collapsed_[path_].remove(it->data(0, kName).toString());
    });
}

void StructureView::choose(QTreeWidgetItem *it) {
    if (it) Q_EMIT symbolChosen(path_, it->data(0, kRow).toInt(), it->data(0, kColumn).toInt());
}

void StructureView::setSymbols(const QString &path,
                               const QVector<LanguageService::Symbol> &symbols) {
    message_ = symbols.isEmpty() ? tr("No classes or functions") : QString();
    if (path == path_ && symbols == symbols_) {
        viewport()->update();
        return;
    }
    path_ = path;
    symbols_ = symbols;
    filling_ = true;
    clear();
    add(nullptr, symbols, QString());
    filling_ = false;
    const int row = caretRow_;
    caretRow_ = -1;
    setCaretRow(row);
}

void StructureView::setMessage(const QString &text) {
    if (message_ == text && path_.isEmpty() && topLevelItemCount() == 0) return;
    path_.clear();
    symbols_.clear();
    message_ = text;
    clear();
    viewport()->update();
}

void StructureView::add(QTreeWidgetItem *parent,
                        const QVector<LanguageService::Symbol> &symbols, const QString &prefix) {
    for (const auto &s : symbols) {
        auto *it = new QTreeWidgetItem(QStringList{s.name});
        const QString full = prefix + s.name;
        it->setData(0, kStart, s.firstRow);
        it->setData(0, kEnd, s.lastRow);
        it->setData(0, kRow, s.at.row);
        it->setData(0, kColumn, s.at.column);
        it->setData(0, kName, full);
        it->setIcon(0, iconFor(s.kind));
        it->setToolTip(0, tr("%1, line %2").arg(full).arg(s.at.row + 1));
        if (parent) parent->addChild(it);
        else addTopLevelItem(it);
        add(it, s.children, full + QLatin1Char('.'));
        it->setExpanded(!collapsed_.value(path_).contains(full));
    }
}

void StructureView::setCaretRow(int row) {
    if (row == caretRow_) return;
    caretRow_ = row;
    QTreeWidgetItem *best = nullptr;
    QTreeWidgetItem *level = invisibleRootItem();
    while (level) {
        QTreeWidgetItem *in = nullptr;
        for (int i = 0; i < level->childCount(); ++i) {
            QTreeWidgetItem *c = level->child(i);
            if (row >= c->data(0, kStart).toInt() && row <= c->data(0, kEnd).toInt()) in = c;
        }
        // Not into a collapsed one: selecting inside it would open it.
        if (in) best = in;
        level = in && in->isExpanded() ? in : nullptr;
    }
    setCurrentItem(best);
    if (best) scrollToItem(best);
    else clearSelection();
}

void StructureView::setDark(bool dark) {
    if (dark_ == dark) return;
    dark_ = dark;
    const auto old = symbols_;
    const QString path = path_;
    symbols_.clear();
    if (!old.isEmpty()) setSymbols(path, old);
}

QIcon StructureView::iconFor(int kind) const {
    // LSP SymbolKind. jedi says 5 class, 6 method, 7 property, 12 function,
    // 13 variable.
    QChar letter = QLatin1Char('v');
    QColor color = dark_ ? QColor(0x9a, 0xa5, 0xb1) : QColor(0x6b, 0x77, 0x85);
    if (kind == 5) {
        letter = QLatin1Char('C');
        color = dark_ ? QColor(0x5b, 0x9d, 0xe5) : QColor(0x1f, 0x6f, 0xc4);
    } else if (kind == 6 || kind == 9) {
        letter = QLatin1Char('m');
        color = dark_ ? QColor(0xe0, 0x7b, 0x8f) : QColor(0xb8, 0x3a, 0x55);
    } else if (kind == 12) {
        letter = QLatin1Char('f');
        color = dark_ ? QColor(0xe0, 0x7b, 0x8f) : QColor(0xb8, 0x3a, 0x55);
    }
    const qreal ratio = devicePixelRatioF();
    const int size = 16;
    QPixmap pm(QSize(size, size) * ratio);
    pm.setDevicePixelRatio(ratio);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QRectF(1, 1, size - 2, size - 2));
    QFont f = font();
    f.setBold(true);
    f.setPixelSize(10);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, letter);
    return QIcon(pm);
}

void StructureView::keyPressEvent(QKeyEvent *event) {
    // Not itemActivated: a double click sends that as well as its clicks.
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        choose(currentItem());
        return;
    }
    QTreeWidget::keyPressEvent(event);
}

void StructureView::paintEvent(QPaintEvent *event) {
    QTreeWidget::paintEvent(event);
    if (topLevelItemCount() || message_.isEmpty()) return;
    QPainter p(viewport());
    p.setPen(palette().color(QPalette::Disabled, QPalette::Text));
    p.drawText(viewport()->rect().adjusted(8, 8, -8, -8),
               Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, message_);
}
