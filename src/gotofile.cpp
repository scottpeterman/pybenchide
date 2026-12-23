// src/gotofile.cpp
#include "gotofile.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <thread>

#include "fsutil.h"

namespace gotofile {

namespace {

bool boundary(const QString &s, int i) {
    if (i == 0) return true;
    const QChar before = s.at(i - 1), c = s.at(i);
    return !before.isLetterOrNumber() || (before.isLower() && c.isUpper());
}

// The letters of p in s in order: 0 if not all there, otherwise 1 plus one
// for each that starts a word or follows the one before it.
int inOrder(const QString &p, const QString &s) {
    int from = 0, points = 1, last = -2;
    for (const QChar c : p) {
        // The start of a word if there is one ahead, else the next one.
        int at = -1;
        for (int i = from; i < s.size(); ++i) {
            if (s.at(i).toLower() != c) continue;
            if (at < 0) at = i;
            if (i == last + 1 || boundary(s, i)) {
                at = i;
                break;
            }
        }
        if (at < 0) return 0;
        if (at == last + 1 || boundary(s, at)) ++points;
        last = at;
        from = at + 1;
    }
    return points;
}

// The greedy pass above can run past letters it needs ("ab" in "aba_b" is
// fine, "ssp" in "ss_p_s" is not always); this one never does.
bool contains(const QString &p, const QString &s) {
    int i = 0;
    for (const QChar c : s)
        if (i < p.size() && c.toLower() == p.at(i)) ++i;
    return i == p.size();
}

int part(const QString &p, const QString &s, int base) {
    const int at = int(s.indexOf(p, 0, Qt::CaseInsensitive));
    if (at == 0) return base + 300;
    if (at > 0) {
        for (int i = at; i >= 0; i = int(s.indexOf(p, i + 1, Qt::CaseInsensitive)))
            if (boundary(s, i)) return base + 200;
        return base + 100;
    }
    if (!contains(p, s)) return 0;
    return base + std::clamp(inOrder(p, s), 1, 99);
}

}  // namespace

int score(const QString &pattern, const QString &relPath) {
    QString p = pattern.toLower();
    p.remove(QLatin1Char(' '));
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (p.isEmpty()) return 1;
    if (!p.contains(QLatin1Char('/'))) {
        const QString name = relPath.mid(relPath.lastIndexOf(QLatin1Char('/')) + 1);
        const QString lower = name.toLower();
        if (lower == p) return 2000;
        const int dot = int(lower.lastIndexOf(QLatin1Char('.')));
        if (dot > 0 && lower.left(dot) == p) return 1900;
        if (const int n = part(p, name, 1000)) return n;
    }
    return part(p, relPath, 100);
}

Query parse(const QString &text) {
    static const QRegularExpression re(QStringLiteral("^(.*?):(\\d*)(?::(\\d*))?$"));
    Query q;
    const auto m = re.match(text.trimmed());
    // "C:\x" has no digits after its colon and more text: no match.
    if (!m.hasMatch()) {
        q.pattern = text.trimmed();
        return q;
    }
    q.pattern = m.captured(1).trimmed();
    if (!m.captured(2).isEmpty()) q.row = std::max(0, m.captured(2).toInt() - 1);
    if (!m.captured(3).isEmpty()) q.column = std::max(0, m.captured(3).toInt() - 1);
    return q;
}

QStringList rank(const QString &pattern, const QStringList &files, const QStringList &recent,
                 int limit) {
    QStringList out;
    if (pattern.isEmpty()) {
        const QSet<QString> known(files.cbegin(), files.cend());
        QSet<QString> seen;
        for (const QString &r : recent)
            if (known.contains(r) && !seen.contains(r) && out.size() < limit) {
                out << r;
                seen.insert(r);
            }
        for (const QString &f : files) {
            if (out.size() >= limit) break;
            if (!seen.contains(f)) out << f;
        }
        return out;
    }
    struct Hit {
        int score;
        int recent;
        int index;
    };
    QHash<QString, int> recency;
    for (int i = 0; i < recent.size(); ++i)
        if (!recency.contains(recent[i])) recency.insert(recent[i], i);
    std::vector<Hit> hits;
    for (int i = 0; i < files.size(); ++i)
        if (const int s = score(pattern, files[i]))
            hits.push_back({s, recency.value(files[i], INT_MAX), i});
    const auto better = [&](const Hit &a, const Hit &b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.recent != b.recent) return a.recent < b.recent;
        const auto la = files[a.index].size(), lb = files[b.index].size();
        return la != lb ? la < lb : a.index < b.index;
    };
    const auto n = std::min<size_t>(hits.size(), size_t(limit));
    std::partial_sort(hits.begin(), hits.begin() + std::ptrdiff_t(n), hits.end(), better);
    for (size_t i = 0; i < n; ++i) out << files[hits[i].index];
    return out;
}

}  // namespace gotofile

namespace {

constexpr int kShown = 100;

// The name, then its folder greyed.
class FileDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &ix) const override {
        QStyleOptionViewItem o = opt;
        initStyleOption(&o, ix);
        const QString path = o.text;
        o.text.clear();
        const QWidget *w = o.widget;
        (w ? w->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &o, p, w);
        const int slash = int(path.lastIndexOf(QLatin1Char('/')));
        const QString name = path.mid(slash + 1);
        const bool sel = o.state & QStyle::State_Selected;
        const QRect r = o.rect.adjusted(8, 0, -8, 0);
        p->save();
        p->setFont(o.font);
        const QColor text = o.palette.color(sel ? QPalette::HighlightedText : QPalette::Text);
        p->setPen(text);
        const QString shown = o.fontMetrics.elidedText(name, Qt::ElideMiddle, r.width());
        p->drawText(r, Qt::AlignVCenter | Qt::AlignLeft, shown);
        const int used = o.fontMetrics.horizontalAdvance(shown) + 12;
        if (slash > 0 && used < r.width()) {
            QColor dim = text;
            dim.setAlphaF(0.6f);
            p->setPen(dim);
            const QRect rest = r.adjusted(used, 0, 0, 0);
            p->drawText(rest, Qt::AlignVCenter | Qt::AlignLeft,
                        o.fontMetrics.elidedText(QDir::toNativeSeparators(path.left(slash)),
                                                 Qt::ElideMiddle, rest.width()));
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &ix) const override {
        QSize s = QStyledItemDelegate::sizeHint(o, ix);
        s.setWidth(0);  // never a horizontal scrollbar
        s.setHeight(s.height() + 4);
        return s;
    }
};

}  // namespace

GoToFile::GoToFile(QWidget *window) : QFrame(window) {
    setObjectName("goToFile");
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(8, 8, 8, 8);
    field_ = new QLineEdit(this);
    field_->setObjectName("goToFileField");
    field_->setPlaceholderText(tr("Go to file: part of its name, name:42 for a line"));
    field_->setClearButtonEnabled(true);
    list_ = new QListWidget(this);
    list_->setObjectName("goToFileList");
    list_->setFocusPolicy(Qt::NoFocus);  // the field keeps the keyboard
    list_->setUniformItemSizes(true);
    list_->setItemDelegate(new FileDelegate(list_));
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    note_ = new QLabel(this);
    note_->setObjectName("goToFileNote");
    l->addWidget(field_);
    l->addWidget(list_, 1);
    l->addWidget(note_);
    field_->installEventFilter(this);
    window->installEventFilter(this);
    connect(field_, &QLineEdit::textChanged, this, &GoToFile::refill);
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        list_->setCurrentItem(it);
        choose();
    });
    hide();
}

GoToFile::~GoToFile() {
    if (cancel_) cancel_->store(true);
}

void GoToFile::open(const QString &root, const QStringList &exclude, const QStringList &recent) {
    const QString canon = QFileInfo(root).canonicalFilePath();
    const QString base = canon.isEmpty() ? QDir::cleanPath(root) : canon;
    if (base != root_) files_.clear();
    root_ = base;
    const QDir dir(root_);
    recent_.clear();
    for (const QString &p : recent) {
        const QString rel = dir.relativeFilePath(p);
        if (!rel.startsWith(QLatin1String("..")) && !QDir::isAbsolutePath(rel)) recent_ << rel;
    }

    if (cancel_) cancel_->store(true);
    cancel_ = std::make_shared<std::atomic<bool>>(false);
    listing_ = true;
    const int gen = ++generation_;
    QPointer<GoToFile> self(this);
    // Detached and posted through the application, as Find in Files does.
    std::thread([self, gen, cancel = cancel_, base, exclude] {
        const fsutil::NameFilter ex(exclude), none{QStringList()};
        QStringList found = fsutil::listFiles(base, ex, none, *cancel);
        if (cancel->load()) return;
        const qsizetype cut = base.endsWith(QLatin1Char('/')) ? base.size() : base.size() + 1;
        for (QString &f : found) f.remove(0, cut);
        QCoreApplication *app = QCoreApplication::instance();
        if (!app) return;
        QMetaObject::invokeMethod(
            app,
            [self, gen, found = std::move(found)] {
                if (!self || gen != self->generation_) return;
                self->listing_ = false;
                self->files_ = found;
                self->refill();
            },
            Qt::QueuedConnection);
    }).detach();

    field_->clear();
    refill();
    show();
    raise();
    field_->setFocus(Qt::ShortcutFocusReason);
}

void GoToFile::place() {
    const QWidget *w = parentWidget();
    const int width = std::min(640, w->width() - 40);
    // As tall as its rows need, up to a limit, and never so short that it
    // jumps about while the first letters are typed.
    const int most = std::min(420, w->height() - 80);
    const int row = list_->count() ? list_->sizeHintForRow(0) : fontMetrics().height() + 4;
    const int rest = field_->sizeHint().height() + 40 +
                     (note_->isHidden() ? 0 : note_->sizeHint().height() + 6);
    const int height = std::min(most, rest + row * std::max(6, list_->count()));
    const int top = std::min(70, std::max(0, w->height() - height));
    setGeometry((w->width() - width) / 2, top, width, height);
}

QStringList GoToFile::shown() const {
    QStringList out;
    for (int i = 0; i < list_->count(); ++i) out << list_->item(i)->text();
    return out;
}

void GoToFile::refill() {
    // While a new list is on its way, keep to the row that was picked.
    const QString keep = list_->currentRow() > 0 ? list_->currentItem()->text() : QString();
    const gotofile::Query q = gotofile::parse(field_->text());
    list_->clear();
    list_->addItems(gotofile::rank(q.pattern, files_, recent_, kShown));
    int row = 0;
    if (!keep.isEmpty() && sender() != field_) {
        const auto same = list_->findItems(keep, Qt::MatchExactly | Qt::MatchCaseSensitive);
        if (!same.isEmpty()) row = list_->row(same.first());
    }
    if (list_->count() > 0) list_->setCurrentRow(row);
    if (list_->count() == 0)
        note_->setText(listing_ ? tr("Listing files...") : tr("No matching file"));
    else if (list_->count() == kShown && files_.size() > kShown)
        note_->setText(tr("The first %1 of %2 files").arg(kShown).arg(files_.size()));
    else
        note_->setText(QString());
    note_->setVisible(!note_->text().isEmpty());
    place();
}

void GoToFile::choose() {
    const QListWidgetItem *it = list_->currentItem();
    if (!it) return;
    const gotofile::Query q = gotofile::parse(field_->text());
    const QString path = QDir(root_).filePath(it->text());
    hide();
    Q_EMIT fileChosen(path, q.row, q.column);
}

bool GoToFile::eventFilter(QObject *o, QEvent *e) {
    if (o == parentWidget()) {
        if (e->type() == QEvent::Resize && isVisible()) place();
        return false;
    }
    if (o != field_) return QFrame::eventFilter(o, e);
    if (e->type() == QEvent::FocusOut) {
        // Clicked elsewhere, or another window: gone, as a popup would be. Not
        // for the field's own menu.
        if (static_cast<QFocusEvent *>(e)->reason() != Qt::PopupFocusReason) hide();
        return false;
    }
    if (e->type() == QEvent::ShortcutOverride) {
        // These are this list's while it is open, not a window shortcut's.
        const int k = static_cast<QKeyEvent *>(e)->key();
        if (k == Qt::Key_Escape || k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Up ||
            k == Qt::Key_Down) {
            e->accept();
            return true;
        }
        return false;
    }
    if (e->type() != QEvent::KeyPress) return false;
    const int rows = list_->count();
    const int page = std::max(1, list_->viewport()->height() /
                                     std::max(1, rows ? list_->sizeHintForRow(0) : 1) - 1);
    const auto go = [&](int row) {
        if (rows) list_->setCurrentRow(std::clamp(row, 0, rows - 1));
    };
    switch (static_cast<QKeyEvent *>(e)->key()) {
    case Qt::Key_Escape:
        hide();
        Q_EMIT dismissed();
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        choose();
        return true;
    case Qt::Key_Down:
        go(list_->currentRow() + 1 >= rows ? 0 : list_->currentRow() + 1);
        return true;
    case Qt::Key_Up:
        go(list_->currentRow() <= 0 ? rows - 1 : list_->currentRow() - 1);
        return true;
    case Qt::Key_PageDown:
        go(list_->currentRow() + page);
        return true;
    case Qt::Key_PageUp:
        go(list_->currentRow() - page);
        return true;
    default:
        return false;
    }
}
