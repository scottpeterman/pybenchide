// src/plugintable.cpp
#include "plugintable.h"

#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <algorithm>
#include <memory>

namespace {

// A line edit whatever the value is: Qt's own choice for a number is a spin
// box, which rounds.
class CellDelegate : public QStyledItemDelegate {
public:
    explicit CellDelegate(PluginTable *table) : QStyledItemDelegate(table), table_(table) {}

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &) const override {
        auto *e = new QLineEdit(parent);
        e->setObjectName("cellEditor");
        e->setFrame(false);
        return e;
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override {
        // Once: a page that arrives must not take back what is being typed.
        if (editor->property("was").isValid()) return;
        const QString text = index.data(Qt::EditRole).toString();
        editor->setProperty("was", text);
        static_cast<QLineEdit *>(editor)->setText(text);
    }
    void setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const override {
        const QString text = static_cast<QLineEdit *>(editor)->text();
        if (text != editor->property("was").toString())
            Q_EMIT table_->cellEdited(index.row(), index.column(), text);
    }

private:
    PluginTable *table_;
};

}  // namespace

PluginTableModel::PluginTableModel(Ask ask, std::function<void(int)> cancel, QObject *parent)
    : QAbstractTableModel(parent), ask_(std::move(ask)), cancel_(std::move(cancel)) {}

void PluginTableModel::setResult(const QJsonObject &update) {
    for (const int request : std::as_const(asked_)) cancel_(request);
    beginResetModel();
    version_ = update.value("version").toInt();
    names_.clear();
    numbers_.clear();
    for (const QJsonValue &c : update.value("columns").toArray()) {
        names_ << c.toObject().value("name").toString();
        numbers_ << (c.toObject().value("kind").toString() == QLatin1String("number"));
    }
    editable_.clear();
    for (const QJsonValue &c : update.value("editable").toArray()) editable_.insert(c.toInt(-1));
    pages_.clear();
    asked_.clear();
    growing_ = false;
    const QJsonValue total = update.value("total");
    count_ = names_.isEmpty() ? 0 : std::max(0, total.toInt());
    more_ = !names_.isEmpty() && !total.isDouble();
    visibleFirst_ = visibleLast_ = 0;
    endResetModel();
    if (!names_.isEmpty()) askPage(0);
}

void PluginTableModel::setEditable(const QJsonArray &columns) {
    editable_.clear();
    for (const QJsonValue &c : columns) editable_.insert(c.toInt(-1));
}

void PluginTableModel::readAgain(int row) {
    if (row < 0 || row >= count_) return;
    const int page = row / kPage;
    if (!pages_.contains(page)) {
        // An answer on its way may be from before the change.
        if (asked_.contains(page)) cancel_(asked_.value(page));
        else return;  // read when it is scrolled to
    }
    // The old rows stay until the new ones are here, so nothing flickers.
    const int version = version_;
    ask_(QStringLiteral("table/rows"),
         QJsonObject{{"version", version}, {"offset", page * kPage}, {"limit", kPage}},
         [this, page, version](const QJsonObject &answer) {
             if (version == version_) take(page, answer);
         });
}

QJsonValue PluginTableModel::value(int row, int column) const {
    const auto page = pages_.constFind(row / kPage);
    if (page == pages_.cend()) return QJsonValue(QJsonValue::Undefined);
    return page->value(row % kPage).at(column);
}

Qt::ItemFlags PluginTableModel::flags(const QModelIndex &index) const {
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (index.isValid() && canEdit(index.row(), index.column())) f |= Qt::ItemIsEditable;
    return f;
}

void PluginTableModel::askPage(int page) {
    if (asked_.contains(page) || pages_.contains(page)) return;
    const int version = version_;
    asked_.insert(page, 0);
    const int id = ask_(QStringLiteral("table/rows"),
                        QJsonObject{{"version", version}, {"offset", page * kPage}, {"limit", kPage}},
                        [this, page, version](const QJsonObject &answer) {
                            if (version != version_) return;
                            asked_.remove(page);
                            take(page, answer);
                        });
    if (asked_.contains(page)) asked_.insert(page, id);
}

void PluginTableModel::take(int page, const QJsonObject &answer) {
    if (!answer.contains("rows")) return;  // an error, or stale: as it was
    QVector<QJsonArray> rows;
    for (const QJsonValue &r : answer.value("rows").toArray()) rows.append(r.toArray());
    if (more_) {
        more_ = answer.value("more").toBool();
        setCount(std::max(count_, answer.value("count").toInt()));
    }
    // A page cut short by the end of what had been read then is asked for
    // again, not kept, or its missing rows would never come.
    const int expected = std::min(kPage, count_ - page * kPage);
    if (rows.isEmpty() || rows.size() < expected) return;
    pages_.insert(page, rows);
    if (pages_.size() > kKeptPages) {
        const int at = (visibleFirst_ + visibleLast_) / 2 / kPage;
        QList<int> have = pages_.keys();
        std::sort(have.begin(), have.end(),
                  [at](int a, int b) { return std::abs(a - at) < std::abs(b - at); });
        for (int i = kKeptPages; i < have.size(); ++i) pages_.remove(have[i]);
    }
    const int first = page * kPage;
    const int last = std::min(count_, first + static_cast<int>(rows.size())) - 1;
    if (last >= first && !names_.isEmpty())
        Q_EMIT dataChanged(index(first, 0), index(last, columnCount() - 1));
}

void PluginTableModel::setCount(int count) {
    if (count <= count_) return;
    // The last page may have been short because the rows ended there.
    pages_.remove(count_ / kPage);
    beginInsertRows({}, count_, count - 1);
    count_ = count;
    endInsertRows();
}

void PluginTableModel::setVisibleRows(int first, int last) {
    if (names_.isEmpty() || count_ == 0) return;
    visibleFirst_ = std::clamp(first, 0, count_ - 1);
    visibleLast_ = std::clamp(last, visibleFirst_, count_ - 1);
    const int from = visibleFirst_ / kPage, to = visibleLast_ / kPage;
    for (int p = from; p <= to; ++p) askPage(p);
    // And one either way, so that scrolling on finds it there.
    if (to + 1 <= (count_ - 1) / kPage) askPage(to + 1);
    if (from > 0) askPage(from - 1);
}

bool PluginTableModel::canFetchMore(const QModelIndex &parent) const {
    return !parent.isValid() && more_ && !growing_ && count_ > 0;
}

void PluginTableModel::fetchMore(const QModelIndex &parent) {
    if (!canFetchMore(parent)) return;
    growing_ = true;
    const int version = version_;
    const int ahead = std::clamp(count_, kPage, kMostAhead);
    ask_(QStringLiteral("table/rows"),
         QJsonObject{{"version", version}, {"offset", count_ + ahead - 1}, {"limit", 1}},
         [this, version](const QJsonObject &answer) {
             if (version != version_) return;
             growing_ = false;
             if (!answer.contains("rows")) return;
             more_ = answer.value("more").toBool();
             setCount(std::max(count_, answer.value("count").toInt()));
         });
}

void PluginTableModel::collect(const QVector<int> &rows,
                               std::function<void(const QVector<QJsonArray> &)> done) {
    struct Job {
        QHash<int, QVector<QJsonArray>> pages;
        QVector<int> wanted;
        std::function<void()> next;
    };
    auto job = std::make_shared<Job>();
    for (const int row : rows) {
        const int p = row / kPage;
        if (job->pages.contains(p) || (!job->wanted.isEmpty() && job->wanted.last() == p)) continue;
        if (pages_.contains(p)) job->pages.insert(p, pages_.value(p));
        else job->wanted.append(p);
    }
    const int version = version_;
    // One page at a time: the plugin answers in order anyway, and the event
    // loop runs in between.
    job->next = [this, job, rows, version, done] {
        if (version != version_) {
            done({});
            job->next = nullptr;
            return;
        }
        if (job->wanted.isEmpty()) {
            QVector<QJsonArray> out;
            out.reserve(rows.size());
            for (const int row : rows)
                out.append(job->pages.value(row / kPage).value(row % kPage));
            done(out);
            job->next = nullptr;
            return;
        }
        const int p = job->wanted.takeFirst();
        ask_(QStringLiteral("table/rows"),
             QJsonObject{{"version", version}, {"offset", p * kPage}, {"limit", kPage}},
             [job, p, done](const QJsonObject &answer) {
                 if (!answer.contains("rows")) {
                     done({});
                     job->next = nullptr;
                     return;
                 }
                 QVector<QJsonArray> got;
                 for (const QJsonValue &r : answer.value("rows").toArray()) got.append(r.toArray());
                 job->pages.insert(p, got);
                 // A copy: the last step clears job->next while it runs.
                 const auto next = job->next;
                 if (next) next();
             });
    };
    const auto first = job->next;
    first();
}

void PluginTableModel::whole(int row, int column, std::function<void(const QJsonValue &)> done) {
    ask_(QStringLiteral("table/cell"),
         QJsonObject{{"version", version_}, {"row", row}, {"column", column}},
         [done](const QJsonObject &answer) {
             done(answer.contains("text") ? answer.value("text")
                                           : QJsonValue(QJsonValue::Undefined));
         });
}

bool PluginTableModel::isCut(const QJsonValue &v) {
    // Counted loosely: Python counts characters, QString UTF-16 units.
    const QString s = v.toString();
    return s.size() > 1000 && s.endsWith(QChar(0x2026));
}

QString PluginTableModel::text(const QJsonValue &v) {
    if (v.isNull() || v.isUndefined()) return QString();
    if (v.isBool()) return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (d == static_cast<double>(static_cast<qint64>(d)) && std::abs(d) <= 9007199254740992.0)
            return QString::number(static_cast<qint64>(d));
        return QString::number(d, 'g', QLocale::FloatingPointShortest);
    }
    return v.toString();
}

int PluginTableModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : count_;
}

int PluginTableModel::columnCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(names_.size());
}

QVariant PluginTableModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid()) return {};
    if (role == Qt::TextAlignmentRole)
        return int((numbers_.value(index.column()) ? Qt::AlignRight : Qt::AlignLeft) |
                   Qt::AlignVCenter);
    const auto page = pages_.constFind(index.row() / kPage);
    if (page == pages_.cend())  // on its way
        return role == Qt::DisplayRole ? QVariant(QStringLiteral("\u2026")) : QVariant();
    const QJsonValue v = page->value(index.row() % kPage).at(index.column());
    const bool null = v.isNull() || v.isUndefined();
    switch (role) {
    case Qt::DisplayRole: {
        if (null) return QStringLiteral("NULL");
        // One line of it: a cell with a page of CLI output would otherwise
        // draw its lines over each other.
        QString s = text(v).left(400);
        s.replace(QLatin1String("\r\n"), QStringLiteral("\u23ce"));
        s.replace(QLatin1Char('\n'), QChar(0x23ce));
        return s;
    }
    case Qt::EditRole:
        return text(v);
    case Qt::ForegroundRole:
        if (null) return QApplication::palette().brush(QPalette::Disabled, QPalette::Text);
        return {};
    case Qt::FontRole:
        if (null) {
            QFont f;
            f.setItalic(true);
            return f;
        }
        return {};
    default:
        return {};
    }
}

QVariant PluginTableModel::headerData(int section, Qt::Orientation o, int role) const {
    if (role != Qt::DisplayRole) return {};
    return o == Qt::Horizontal ? QVariant(names_.value(section)) : QVariant(section + 1);
}

// --- the view --------------------------------------------------------------

PluginTable::PluginTable(PluginTableModel::Ask ask, std::function<void(int)> cancel,
                         QWidget *parent)
    : QTableView(parent), model_(new PluginTableModel(std::move(ask), std::move(cancel), this)) {
    setModel(model_);
    setAlternatingRowColors(true);
    setWordWrap(false);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    // One height for every row: Qt then finds a row by arithmetic.
    verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 6);
    horizontalHeader()->setHighlightSections(false);
    // Dragging the scrollbar passes hundreds of pages; only where it rests is
    // asked for.
    visibleTimer_.setSingleShot(true);
    visibleTimer_.setInterval(15);
    connect(&visibleTimer_, &QTimer::timeout, this, &PluginTable::lookAtVisible);
    const auto soon = [this] {
        if (!visibleTimer_.isActive()) visibleTimer_.start();
    };
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, soon);
    connect(model_, &QAbstractItemModel::rowsInserted, this, soon);
    connect(model_, &QAbstractItemModel::dataChanged, this, [this, soon] {
        soon();
        if (sized_ || model_->columnCount() == 0) return;
        sized_ = true;  // by the first rows of a result, once: not under the user's hand
        for (int c = 0; c < model_->columnCount(); ++c)
            setColumnWidth(c, std::clamp(std::max(sizeHintForColumn(c),
                                                  horizontalHeader()->sectionSizeHint(c)) + 12,
                                         50, 420));
    });
    connect(this, &QAbstractItemView::doubleClicked, this,
            [this](const QModelIndex &i) { openCell(i.row(), i.column()); });
    setItemDelegate(new CellDelegate(this));
    setEditTriggers(QAbstractItemView::NoEditTriggers);
}

void PluginTable::setResult(const QJsonObject &update) {
    sized_ = false;
    model_->setResult(update);
    scrollToTop();
}

void PluginTable::openCell(int row, int column) {
    const QJsonValue v = model_->value(row, column);
    const QString s = PluginTableModel::text(v);
    const bool plain = !PluginTableModel::isCut(v) &&
                       std::none_of(s.cbegin(), s.cend(), [](QChar c) {
                           return c.unicode() < 0x20 || c == QChar(0x2028) || c == QChar(0x2029);
                       });
    if (model_->canEdit(row, column) && plain) edit(model_->index(row, column));
    else Q_EMIT cellOpened(row, column);
}

void PluginTable::lookAtVisible() {
    const int first = rowAt(0);
    if (first < 0) return;
    const int last = rowAt(viewport()->height() - 1);
    model_->setVisibleRows(first, last < 0 ? model_->rowCount() - 1 : last);
    // Rows that don't fill the view leave it no scrollbar to reach the end of.
    if (last < 0 && model_->canFetchMore({})) model_->fetchMore({});
}

void PluginTable::resizeEvent(QResizeEvent *e) {
    QTableView::resizeEvent(e);
    if (!visibleTimer_.isActive()) visibleTimer_.start();
}

void PluginTable::selectionChanged(const QItemSelection &on, const QItemSelection &off) {
    QTableView::selectionChanged(on, off);
    const QModelIndex i = currentIndex();
    if (i.isValid() && selectionModel()->isSelected(i)) Q_EMIT rowSelected(i.row(), i.column());
}

void PluginTable::keyPressEvent(QKeyEvent *e) {
    if (e->matches(QKeySequence::Copy)) {
        copySelection();
        return;
    }
    const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
    if ((enter || e->key() == Qt::Key_F2) && state() != QAbstractItemView::EditingState &&
        currentIndex().isValid() && !(e->modifiers() & ~Qt::KeypadModifier)) {
        openCell(currentIndex().row(), currentIndex().column());
        return;
    }
    QTableView::keyPressEvent(e);
}

void PluginTable::copySelection() {
    // By ranges, not selectedIndexes(): Select All on a big result is one
    // range, and would be millions of indexes.
    const QItemSelection selected = selectionModel()->selection();
    qint64 cells = 0;
    int left = model_->columnCount(), right = -1;
    for (const QItemSelectionRange &r : selected) {
        cells += r.height();
        left = std::min(left, r.left());
        right = std::max(right, r.right());
    }
    if (cells == 0) return;
    if (cells > kMostCopied) {
        Q_EMIT statusMessage(tr("Not copied: %L1 rows are selected, and %L2 is the most")
                                 .arg(cells).arg(kMostCopied));
        return;
    }
    QVector<int> rows;
    for (const QItemSelectionRange &r : selected)
        for (int row = r.top(); row <= r.bottom(); ++row) rows.append(row);
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    model_->collect(rows, [this, rows, selected, left, right](const QVector<QJsonArray> &got) {
        if (got.size() != rows.size()) {
            Q_EMIT statusMessage(tr("Not copied: the rows could not all be read"));
            return;
        }
        if (rows.size() == 1 && left == right && PluginTableModel::isCut(got[0].at(left))) {
            model_->whole(rows[0], left, [this](const QJsonValue &v) {
                if (v.isUndefined()) return;
                QApplication::clipboard()->setText(v.toString());
                Q_EMIT statusMessage(tr("Copied"));
            });
            return;
        }
        bool cut = false;
        // Tab-separated, which is what a spreadsheet pastes as cells.
        QStringList lines;
        for (int i = 0; i < rows.size(); ++i) {
            QStringList cellsOut;
            for (int c = left; c <= right; ++c) {
                bool on = false;
                for (const QItemSelectionRange &r : selected)
                    on = on || (rows[i] >= r.top() && rows[i] <= r.bottom() && c >= r.left() &&
                                c <= r.right());
                cut = cut || (on && PluginTableModel::isCut(got[i].at(c)));
                QString s = on ? PluginTableModel::text(got[i].at(c)) : QString();
                if (rows.size() > 1 || right > left)
                    s.replace(QLatin1Char('\t'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' '));
                cellsOut << s;
            }
            lines << cellsOut.join(QLatin1Char('\t'));
        }
        QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
        QString said = rows.size() == 1 ? tr("Copied") : tr("Copied %L1 rows").arg(rows.size());
        if (cut) said += tr("; values over 1,000 characters are cut");
        Q_EMIT statusMessage(said);
    });
}
