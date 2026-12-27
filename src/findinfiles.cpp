// src/findinfiles.cpp
#include "findinfiles.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <thread>

#include "aced/document.h"
#include "aced/search.h"
#include "fsutil.h"

namespace findfiles {

namespace {

constexpr int kPathRole = Qt::UserRole + 1;
constexpr int kRowRole = Qt::UserRole + 2;
constexpr int kColRole = Qt::UserRole + 3;
constexpr int kLenRole = Qt::UserRole + 4;

// Longest line shown in the list. A minified file's one line would otherwise
// be the whole row; a window around the match is enough to recognise it.
constexpr int kShownChars = 300;
constexpr int kLeadChars = 80;

aced::SearchOptions optionsOf(const Query &q) {
    aced::SearchOptions o;
    o.caseSensitive = q.caseSensitive;
    o.wholeWord = q.wholeWord;
    o.regex = q.regex;
    o.wrap = false;
    return o;
}

QStringList maskPatterns(const QString &mask) {
    static const QRegularExpression sep(QStringLiteral("[,;\\s]+"));
    return mask.split(sep, Qt::SkipEmptyParts);
}

// `column` comes in as the match's column in bytes and goes out as its place in
// what is returned, or -1 if it starts in the blanks that are left out.
QString shownLine(const std::string &raw, int *column) {
    std::string line = raw;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    QString text = QString::fromUtf8(line.data(), qsizetype(line.size()));
    const int at = int(QString::fromUtf8(line.data(), qsizetype(std::min<size_t>(*column, line.size()))).size());
    const auto trimmed = [&](const QString &s, int place) {
        int lead = 0;
        while (lead < s.size() && s[lead].isSpace()) ++lead;
        *column = place >= lead ? place - lead : -1;
        return s.trimmed();
    };
    if (text.size() <= kShownChars) return trimmed(text, at);
    const int from = std::max(0, at - kLeadChars);
    QString cut = text.mid(from, kShownChars);
    if (from > 0) cut.prepend(QChar(0x2026));
    if (from + kShownChars < text.size()) cut.append(QChar(0x2026));
    return trimmed(cut, at - from + (from > 0 ? 1 : 0));
}

}  // namespace

QString check(const Query &q) {
    if (q.text.isEmpty()) return QStringLiteral("Nothing to find");
    aced::Search s(q.text.toStdString(), optionsOf(q));
    if (!s.valid()) {
        const QString why = QString::fromStdString(s.error());
        return why.isEmpty() ? QStringLiteral("Not a valid pattern")
                             : QStringLiteral("Not a valid pattern: %1").arg(why);
    }
    return QString();
}

Result search(const QString &root, const QStringList &exclude, const Query &q,
              const QHash<QString, QString> &openTexts, const std::atomic<bool> &cancel,
              const Limits &limits) {
    Result r;
    r.error = check(q);
    if (!r.error.isEmpty()) return r;

    const fsutil::NameFilter ex(exclude);
    const QStringList maskList = maskPatterns(q.mask);
    const fsutil::NameFilter mask(maskList);
    // Canonical, as the editor's tab paths are, so an open tab is found by
    // its path even when the project was opened through a link.
    const QString canon = QFileInfo(root).canonicalFilePath();
    const QStringList files =
        fsutil::listFiles(canon.isEmpty() ? QDir::cleanPath(root) : canon, ex, mask, cancel);
    if (cancel.load()) {
        r.cancelled = true;
        return r;
    }

    // Open tabs by their clean path, so a path spelled differently still
    // finds its tab.
    QHash<QString, QString> open;
    for (auto it = openTexts.cbegin(); it != openTexts.cend(); ++it)
        open.insert(QDir::cleanPath(QDir::fromNativeSeparators(it.key())), it.value());

    const aced::Search finder(q.text.toStdString(), optionsOf(q));
    for (const QString &path : files) {
        if (cancel.load()) {
            r.cancelled = true;
            return r;
        }
        std::string text;
        const auto tab = open.constFind(path);
        if (tab != open.cend()) {
            text = tab->toStdString();
        } else {
            QFile f(path);
            if (f.size() > limits.maxFileBytes) {
                ++r.skippedLarge;
                continue;
            }
            if (!f.open(QIODevice::ReadOnly)) continue;
            const QByteArray bytes = f.readAll();
            if (fsutil::looksBinary(bytes)) {
                ++r.skippedBinary;
                continue;
            }
            // Without a byte order mark, as the editor reads it: columns on the
            // first line are counted from the text.
            const int skip = bytes.startsWith("\xEF\xBB\xBF") ? 3 : 0;
            text.assign(bytes.constData() + skip, size_t(bytes.size() - skip));
        }
        ++r.searched;
        const aced::Document doc(text);
        const std::vector<aced::Range> found = finder.collect(doc, cancel);
        if (cancel.load()) {
            r.cancelled = true;
            return r;
        }
        if (found.empty()) continue;
        FileHits fh;
        fh.path = path;
        for (const aced::Range &m : found) {
            if (r.matches >= limits.maxMatches) {
                r.truncated = true;
                break;
            }
            Hit h;
            h.row = m.start.row;
            h.column = m.start.column;
            h.length = m.end.row == m.start.row ? m.end.column - m.start.column : 0;
            h.shownAt = m.start.column;
            h.line = shownLine(doc.line(m.start.row), &h.shownAt);
            if (h.length) h.text = QByteArray::fromStdString(doc.textInRange(m));
            h.shownLength = int(QString::fromUtf8(h.text).size());
            fh.hits.push_back(h);
            ++r.matches;
        }
        r.files.push_back(fh);
        if (r.truncated) break;
    }
    return r;
}

QString summary(const Result &r) {
    if (!r.error.isEmpty()) return r.error;
    QString s;
    if (r.matches == 0)
        s = QStringLiteral("No matches in %L1 %2").arg(r.searched).arg(r.searched == 1 ? "file" : "files");
    else
        s = QStringLiteral("%L1 %2 in %L3 %4")
                .arg(r.matches)
                .arg(r.matches == 1 ? "match" : "matches")
                .arg(r.files.size())
                .arg(r.files.size() == 1 ? "file" : "files");
    if (r.truncated) s += QStringLiteral(" (stopped at %L1)").arg(r.matches);
    QStringList skipped;
    if (r.skippedBinary) skipped << QStringLiteral("%L1 binary").arg(r.skippedBinary);
    if (r.skippedLarge) skipped << QStringLiteral("%L1 large").arg(r.skippedLarge);
    if (!skipped.isEmpty())
        s += QStringLiteral("; skipped %1 %2")
                 .arg(skipped.join(QStringLiteral(" and ")))
                 .arg(r.skippedBinary + r.skippedLarge == 1 ? "file" : "files");
    return s;
}

}  // namespace findfiles

// --- the panel ---------------------------------------------------------------

FindInFilesPanel::FindInFilesPanel(QWidget *parent) : QWidget(parent) {
    setObjectName("findInFiles");
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(4, 4, 4, 0);
    outer->setSpacing(4);

    auto *row = new QHBoxLayout;
    row->setSpacing(6);
    find_ = new QLineEdit(this);
    find_->setObjectName("findInFilesText");
    find_->setPlaceholderText(tr("Find in files"));
    find_->setClearButtonEnabled(true);
    // The find bar's own labels, so the two read alike.
    case_ = new QCheckBox(QStringLiteral("Aa"), this);
    case_->setToolTip(tr("Match case"));
    word_ = new QCheckBox(QStringLiteral("Word"), this);
    word_->setToolTip(tr("Whole words"));
    regex_ = new QCheckBox(QStringLiteral(".*"), this);
    regex_->setToolTip(tr("Regular expression"));
    mask_ = new QLineEdit(this);
    mask_->setObjectName("findInFilesMask");
    mask_->setPlaceholderText(tr("File mask: *.py"));
    mask_->setClearButtonEnabled(true);
    mask_->setMaximumWidth(180);
    go_ = new QPushButton(tr("Find"), this);
    go_->setObjectName("findInFilesGo");
    status_ = new QLabel(this);
    status_->setObjectName("findInFilesStatus");
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    row->addWidget(find_, 3);
    row->addWidget(case_);
    row->addWidget(word_);
    row->addWidget(regex_);
    row->addWidget(mask_, 1);
    row->addWidget(go_);
    row->addWidget(status_, 2);
    outer->addLayout(row);

    replaceRow_ = new QWidget(this);
    auto *second = new QHBoxLayout(replaceRow_);
    second->setContentsMargins(0, 0, 0, 0);
    second->setSpacing(6);
    replace_ = new QLineEdit(replaceRow_);
    replace_->setObjectName("replaceInFilesText");
    replace_->setPlaceholderText(tr("Replace with (empty deletes)"));
    replace_->setClearButtonEnabled(true);
    replaceGo_ = new QPushButton(tr("Replace"), replaceRow_);
    replaceGo_->setObjectName("replaceInFilesGo");
    replaceNote_ = new QLabel(replaceRow_);
    replaceNote_->setObjectName("replaceInFilesNote");
    second->addWidget(replace_, 3);
    second->addWidget(replaceGo_);
    second->addWidget(replaceNote_, 3);
    replaceRow_->hide();
    outer->addWidget(replaceRow_);

    tree_ = new QTreeWidget(this);
    tree_->setObjectName("findInFilesResults");
    tree_->setColumnCount(2);
    tree_->setHeaderLabels({tr("Where"), tr("Line")});
    tree_->setUniformRowHeights(true);
    tree_->header()->setStretchLastSection(true);
    tree_->header()->resizeSection(0, 260);
    outer->addWidget(tree_, 1);

    connect(find_, &QLineEdit::returnPressed, this, [this] { start(); });
    connect(mask_, &QLineEdit::returnPressed, this, [this] { start(); });
    connect(go_, &QPushButton::clicked, this, [this] { start(); });
    // Changing an option re-runs a search that has already run, as PyCharm's
    // Find in Files does.
    for (QCheckBox *c : {case_, word_, regex_})
        connect(c, &QCheckBox::toggled, this, [this] {
            if (!find_->text().isEmpty() && (searching_ || tree_->topLevelItemCount() > 0 ||
                                             last_.searched > 0))
                start();
        });
    // Not on Return in the field: that is one key from changing every file.
    connect(replaceGo_, &QPushButton::clicked, this,
            [this] { emit replaceRequested(ticked(), replace_->text()); });
    replaceTimer_.setSingleShot(true);
    replaceTimer_.setInterval(150);
    connect(&replaceTimer_, &QTimer::timeout, this, &FindInFilesPanel::showReplacements);
    connect(replace_, &QLineEdit::textChanged, &replaceTimer_, qOverload<>(&QTimer::start));
    // A file's tick changes all of its lines', each with its own signal: count
    // once they are done.
    tickTimer_.setSingleShot(true);
    tickTimer_.setInterval(0);
    connect(&tickTimer_, &QTimer::timeout, this, &FindInFilesPanel::updateReplaceButton);
    connect(tree_, &QTreeWidget::itemChanged, &tickTimer_, qOverload<>(&QTimer::start));
    for (QLineEdit *e : {find_, mask_})
        connect(e, &QLineEdit::textChanged, this, &FindInFilesPanel::updateReplaceButton);
    connect(tree_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it) {
        const QString path = it->data(0, findfiles::kPathRole).toString();
        if (path.isEmpty()) return;
        emit openRequested(path, it->data(0, findfiles::kRowRole).toInt(),
                           it->data(0, findfiles::kColRole).toInt(),
                           it->data(0, findfiles::kLenRole).toInt());
    });
}

FindInFilesPanel::~FindInFilesPanel() {
    if (cancel_) cancel_->store(true);
}

void FindInFilesPanel::setScope(const QString &root, const QStringList &exclude) {
    root_ = root;
    exclude_ = exclude;
}

void FindInFilesPanel::setResultFont(const QFont &f) {
    resultFont_ = f;
    for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
        QTreeWidgetItem *file = tree_->topLevelItem(i);
        for (int j = 0; j < file->childCount(); ++j) file->child(j)->setFont(1, f);
    }
}

void FindInFilesPanel::setReplaceVisible(bool on) {
    replacing_ = on;
    replaceRow_->setVisible(on);
    tree_->setColumnCount(on ? 3 : 2);
    if (on) {
        tree_->setHeaderLabels({tr("Where"), tr("Line"), tr("Becomes")});
        tree_->header()->resizeSection(1, std::max(320, (tree_->viewport()->width() - 260) / 2));
    }
    showReplacements();
}

void FindInFilesPanel::showReplacements() {
    const QSignalBlocker quiet(tree_);
    const QString to = replace_->text();
    for (int i = 0; i < tree_->topLevelItemCount() && i < last_.files.size(); ++i) {
        QTreeWidgetItem *file = tree_->topLevelItem(i);
        file->setFlags(replacing_ ? file->flags() | Qt::ItemIsAutoTristate | Qt::ItemIsUserCheckable
                                  : file->flags() & ~(Qt::ItemIsAutoTristate | Qt::ItemIsUserCheckable));
        for (int j = 0; j < file->childCount(); ++j) {
            QTreeWidgetItem *line = file->child(j);
            const findfiles::Hit &h = last_.files[i].hits[j];
            if (!replacing_) {
                line->setData(0, Qt::CheckStateRole, QVariant());
                continue;
            }
            if (h.text.isEmpty()) continue;  // matched nothing: nothing to replace
            line->setFlags(line->flags() | Qt::ItemIsUserCheckable);
            if (!line->data(0, Qt::CheckStateRole).isValid()) line->setCheckState(0, Qt::Checked);
            if (h.shownAt >= 0)
                line->setText(2, h.line.left(h.shownAt) + to + h.line.mid(h.shownAt + h.shownLength));
            if (resultFont_ != QFont()) line->setFont(2, resultFont_);
        }
        if (!replacing_) file->setData(0, Qt::CheckStateRole, QVariant());
    }
    updateReplaceButton();
}

QVector<findfiles::FileHits> FindInFilesPanel::ticked() const {
    QVector<findfiles::FileHits> out;
    for (int i = 0; replacing_ && i < tree_->topLevelItemCount() && i < last_.files.size(); ++i) {
        QTreeWidgetItem *file = tree_->topLevelItem(i);
        findfiles::FileHits f{last_.files[i].path, {}};
        for (int j = 0; j < file->childCount(); ++j)
            if (file->child(j)->data(0, Qt::CheckStateRole).toInt() == Qt::Checked)
                f.hits.append(last_.files[i].hits[j]);
        if (!f.hits.isEmpty()) out.append(f);
    }
    return out;
}

void FindInFilesPanel::updateReplaceButton() {
    if (!replacing_) return;
    int n = 0;
    for (const auto &f : ticked()) n += int(f.hits.size());
    const findfiles::Query q = query();
    const bool current = q.text == searched_.text && q.mask == searched_.mask &&
                         q.caseSensitive == searched_.caseSensitive &&
                         q.wholeWord == searched_.wholeWord && q.regex == searched_.regex;
    replaceGo_->setText(n && current ? tr("Replace %L1").arg(n) : tr("Replace"));
    replaceGo_->setEnabled(n > 0 && current && !searching_);
    replaceNote_->setText(!current && !searching_ && !last_.files.isEmpty()
                              ? tr("Press Find again: the search has changed")
                          : last_.truncated && n
                              ? tr("Only the matches listed. There are more after these")
                              : QString());
}

void FindInFilesPanel::setSearchText(const QString &text) { find_->setText(text); }
QString FindInFilesPanel::searchText() const { return find_->text(); }

findfiles::Query FindInFilesPanel::query() const {
    findfiles::Query q;
    q.text = find_->text();
    q.caseSensitive = case_->isChecked();
    q.wholeWord = word_->isChecked();
    q.regex = regex_->isChecked();
    q.mask = mask_->text().trimmed();
    return q;
}

void FindInFilesPanel::setQuery(const findfiles::Query &q) {
    const QSignalBlocker b1(case_), b2(word_), b3(regex_);
    find_->setText(q.text);
    case_->setChecked(q.caseSensitive);
    word_->setChecked(q.wholeWord);
    regex_->setChecked(q.regex);
    mask_->setText(q.mask);
}

void FindInFilesPanel::focusSearch() {
    find_->setFocus(Qt::ShortcutFocusReason);
    find_->selectAll();
}

QString FindInFilesPanel::status() const { return status_->text(); }

void FindInFilesPanel::setStatus(const QString &s) { status_->setText(s); }

bool FindInFilesPanel::start() {
    if (cancel_) cancel_->store(true);
    const findfiles::Query q = query();
    const QString why = findfiles::check(q);
    if (!why.isEmpty()) {
        searching_ = false;
        setStatus(why);
        return false;
    }
    if (root_.isEmpty() || !QFileInfo(root_).isDir()) {
        searching_ = false;
        setStatus(tr("Open a project or a file to search"));
        return false;
    }
    const int gen = ++generation_;
    cancel_ = std::make_shared<std::atomic<bool>>(false);
    searching_ = true;
    searched_ = q;
    tree_->clear();
    last_.files.clear();
    updateReplaceButton();
    setStatus(tr("Searching..."));

    const QHash<QString, QString> texts = openTexts_ ? openTexts_() : QHash<QString, QString>();
    QPointer<FindInFilesPanel> self(this);
    std::thread([self, gen, cancel = cancel_, root = root_, exclude = exclude_, q, texts,
                 limits = limits_] {
        findfiles::Result r = findfiles::search(root, exclude, q, texts, *cancel, limits);
        if (r.cancelled) return;
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, gen, r = std::move(r)] {
                if (self) self->showResult(r, gen);
            },
            Qt::QueuedConnection);
    }).detach();
    return true;
}

void FindInFilesPanel::showResult(const findfiles::Result &r, int generation) {
    if (generation != generation_) return;  // a newer search replaced it
    searching_ = false;
    last_ = r;
    tree_->clear();
    const QDir root(root_);
    for (const findfiles::FileHits &fh : r.files) {
        const QFileInfo fi(fh.path);
        QString folder = QDir::toNativeSeparators(root.relativeFilePath(fi.absolutePath()));
        if (folder == QLatin1String(".")) folder.clear();
        auto *file = new QTreeWidgetItem(
            tree_, QStringList{QStringLiteral("%1 (%2)").arg(fi.fileName()).arg(fh.hits.size()), folder});
        file->setToolTip(0, QDir::toNativeSeparators(fh.path));
        QFont bold = file->font(0);
        bold.setBold(true);
        file->setFont(0, bold);
        file->setForeground(1, palette().brush(QPalette::Disabled, QPalette::Text));
        for (const findfiles::Hit &h : fh.hits) {
            auto *line = new QTreeWidgetItem(
                file, QStringList{QStringLiteral("line %1").arg(h.row + 1), h.line});
            if (resultFont_ != QFont()) line->setFont(1, resultFont_);
            line->setData(0, findfiles::kPathRole, fh.path);
            line->setData(0, findfiles::kRowRole, h.row);
            line->setData(0, findfiles::kColRole, h.column);
            line->setData(0, findfiles::kLenRole, h.length);
        }
        file->setExpanded(true);
    }
    setStatus(findfiles::summary(r));
    showReplacements();
    emit finished();
}
