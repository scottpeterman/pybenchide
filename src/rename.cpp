// src/rename.cpp
#include "rename.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <thread>

#include "aced/document.h"
#include "acedqt/editorwidget.h"

using acedqt::EditorWidget;

namespace rename_ {

namespace {

bool isNameByte(char c) {
    return c == '_' || static_cast<unsigned char>(c) >= 0x80 || (c >= '0' && c <= '9') ||
           (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isKeyword(const QString &s) {
    static const QSet<QString> words{
        "False", "None",   "True",  "and",    "as",   "assert", "async",  "await",    "break",
        "class", "continue", "def", "del",    "elif", "else",   "except", "finally",  "for",
        "from",  "global", "if",    "import", "in",   "is",     "lambda", "nonlocal", "not",
        "or",    "pass",   "raise", "return", "try",  "while",  "with",   "yield"};
    return words.contains(s);
}

int indentOf(const QString &line) {
    int i = 0;
    while (i < line.size() && (line[i] == QLatin1Char(' ') || line[i] == QLatin1Char('\t'))) ++i;
    return i < line.size() ? i : -1;
}

}  // namespace

QString nameAt(const std::string &line, int column, int *start) {
    const int n = static_cast<int>(line.size());
    int a = std::clamp(column, 0, n), b = a;
    while (a > 0 && isNameByte(line[a - 1])) --a;
    while (b < n && isNameByte(line[b])) ++b;
    const QString s = QString::fromStdString(line.substr(a, b - a));
    if (s.isEmpty() || !whyNotAName(s).isEmpty()) return QString();
    if (start) *start = a;
    return s;
}

QString whyNotAName(const QString &name) {
    static const QRegularExpression re(QStringLiteral("^[^\\W\\d]\\w*$"),
                                       QRegularExpression::UseUnicodePropertiesOption);
    if (name.isEmpty()) return RenameSearch::tr("Type the new name");
    if (!re.match(name).hasMatch())
        return RenameSearch::tr("A name is letters, digits and _, and does not start with a digit");
    if (isKeyword(name)) return RenameSearch::tr("%1 is a Python keyword").arg(name);
    return QString();
}

bool isLocal(const QStringList &lines, aced::Position at) {
    if (at.row < 0 || at.row >= lines.size()) return false;
    const QString line = lines[at.row];
    const QByteArray before = line.toUtf8().left(at.column);
    if (before.endsWith('.')) return false;  // self.name
    static const QRegularExpression def(QStringLiteral("^\\s*(async\\s+)?def\\b"));
    static const QRegularExpression cls(QStringLiteral("^\\s*class\\b"));
    if (def.match(line).hasMatch() && before.contains('(')) return true;  // a parameter
    int indent = indentOf(line);
    for (int r = at.row - 1; r >= 0 && indent > 0; --r) {
        const int i = indentOf(lines[r]);
        if (i < 0 || i >= indent || lines[r][i] == QLatin1Char('#')) continue;
        if (def.match(lines[r]).hasMatch()) return true;
        if (cls.match(lines[r]).hasMatch()) return false;
        indent = i;
    }
    return false;
}

bool replaceAll(QByteArray *text, const QVector<aced::Position> &at, const QByteArray &from,
                const QByteArray &to) {
    QVector<int> starts{0};
    for (int i = 0; i < text->size(); ++i)
        if (text->at(i) == '\n') starts.append(i + 1);
    const int bom = text->startsWith("\xEF\xBB\xBF") ? 3 : 0;
    QVector<int> offsets;
    for (const aced::Position &p : at) {
        if (p.row < 0 || p.row >= starts.size()) return false;
        int o = starts[p.row] + p.column;
        // Columns are counted without the mark an editor may have put first.
        if (p.row == 0) o += bom;
        if (text->mid(o, from.size()) != from) return false;
        if (o > 0 && isNameByte(text->at(o - 1)) && !(bom && o == bom)) return false;
        if (o + from.size() < text->size() && isNameByte(text->at(o + from.size()))) return false;
        offsets.append(o);
    }
    std::sort(offsets.begin(), offsets.end());
    offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
    for (int i = offsets.size() - 1; i >= 0; --i) text->replace(offsets[i], from.size(), to);
    return true;
}

}  // namespace rename_

using rename_::Place;

// --- the search --------------------------------------------------------------

RenameSearch::RenameSearch(LanguageService *lang, QObject *parent)
    : QObject(parent), lang_(lang), cancel_(std::make_shared<std::atomic<bool>>(false)) {}

RenameSearch::~RenameSearch() { cancel_->store(true); }

QString RenameSearch::key(const QString &path, int row, int column) {
    return QStringLiteral("%1:%2:%3").arg(row).arg(column).arg(path);
}

QStringList RenameSearch::linesOf(const QString &path) const {
    auto it = lines_.find(path);
    if (it != lines_.end()) return *it;
    QString text;
    if (openTexts_.contains(path)) {
        text = openTexts_.value(path);
    } else {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) text = QString::fromUtf8(f.readAll());
        if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
    }
    return *lines_.insert(path, text.split(QLatin1Char('\n')));
}

// A file whose text is the person's to change.
bool RenameSearch::isOurs(const QString &path) const {
    if (openTexts_.contains(path) && root_.isEmpty()) return true;
    const QString root = root_.isEmpty() ? serverRoot_ : root_;
    if (!path.startsWith(root + QLatin1Char('/'))) return false;
    return !path.contains(QLatin1String("/site-packages/")) &&
           !path.contains(QLatin1String("/dist-packages/"));
}

void RenameSearch::start(EditorWidget *ed, aced::Position at, const QString &root,
                         const QStringList &exclude, const QHash<QString, QString> &openTexts) {
    // As the server spells it: links resolved.
    const QString real = root.isEmpty() ? QString() : QFileInfo(root).canonicalFilePath();
    root_ = real.isEmpty() ? root : real;
    exclude_ = exclude;
    openTexts_ = openTexts;
    int column = at.column;
    if (at.row < ed->document()->lineCount())
        name_ = rename_::nameAt(ed->document()->line(at.row), at.column, &column);
    if (name_.isEmpty()) {
        finish(tr("There is no name here to rename"));
        return;
    }
    if (!lang_ || !lang_->isReady()) {
        finish(tr("The language server is not ready"));
        return;
    }
    const QString canon = QFileInfo(lang_->client()->rootDir()).canonicalFilePath();
    serverRoot_ = canon.isEmpty() ? lang_->client()->rootDir() : canon;
    at.column = column;
    const QPointer<EditorWidget> guard(ed);
    const QPointer<RenameSearch> self(this);
    lang_->definition(ed, at, [self, guard, at](const QVector<LanguageService::Location> &defs,
                                                const QString &err) {
        if (!self || self->done_) return;
        if (!err.isEmpty() || !guard) {
            self->finish(err);
            return;
        }
        if (defs.isEmpty()) {
            self->finish(tr("Python's language server can't tell what %1 is").arg(self->name_));
            return;
        }
        for (const auto &d : defs) {
            if (!self->isOurs(d.path)) {
                self->finish(tr("%1 is defined outside the project, in %2")
                                 .arg(self->name_, QFileInfo(d.path).fileName()));
                return;
            }
            // A module's definition is the top of its file, not a name in it.
            // An import under another name is defined where it was imported from.
            const std::string there = self->linesOf(d.path).value(d.range.start.row).toStdString();
            if (rename_::nameAt(there, d.range.start.column) != self->name_) {
                if (d.range.start.row == 0 && d.range.start.column == 0)
                    self->finish(tr("%1 is a module: rename its file in the project tree")
                                     .arg(self->name_));
                else
                    self->finish(tr("%1 is the name an import gives to something in %2. Use "
                                    "Replace to change it in this file")
                                     .arg(self->name_, QFileInfo(d.path).fileName()));
                return;
            }
        }
        self->definitions_ = defs;
        self->lang_->references(guard, at,
                                [self](const QVector<LanguageService::Location> &refs,
                                       const QString &why) {
                                    if (!self || self->done_) return;
                                    if (why.isEmpty()) self->onReferences(refs);
                                    else self->finish(why);
                                });
    });
}

void RenameSearch::onReferences(const QVector<LanguageService::Location> &refs) {
    const auto add = [&](const LanguageService::Location &l) {
        const QString k = key(l.path, l.range.start.row, l.range.start.column);
        if (known_.contains(k) || !isOurs(l.path)) return;
        const QString line = linesOf(l.path).value(l.range.start.row);
        // "import helper as h" lists h's uses too, under their own name.
        int start = -1;
        if (rename_::nameAt(line.toStdString(), l.range.start.column, &start) != name_ ||
            start != l.range.start.column)
            return;
        known_.insert(k);
        sure_.append({l.path, l.range.start.row, l.range.start.column, line});
    };
    for (const auto &d : std::as_const(definitions_)) add(d);
    for (const auto &r : refs) add(r);
    if (root_.isEmpty()) {
        finish();
        return;
    }

    findfiles::Query q;
    q.text = name_;
    q.caseSensitive = true;
    q.wholeWord = true;
    q.mask = QStringLiteral("*.py, *.pyw, *.pyi");
    findfiles::Limits limits;
    limits.maxMatches = 200000;
    const QPointer<RenameSearch> self(this);
    std::thread([self, q, limits, cancel = cancel_, root = root_, exclude = exclude_,
                 texts = openTexts_] {
        const findfiles::Result r = findfiles::search(root, exclude, q, texts, *cancel, limits);
        if (cancel->load()) return;
        QMetaObject::invokeMethod(
            qApp, [self, r] { if (self) self->onSearched(r); }, Qt::QueuedConnection);
    }).detach();
}

void RenameSearch::onSearched(const findfiles::Result &r) {
    if (done_) return;
    // A function's own variable is used nowhere else, and jedi finds all of
    // those. Its parameters can also be named in a call: f(count=1).
    bool local = definitions_.size() == 1;
    if (local) {
        const auto &d = definitions_.first();
        const QStringList lines = linesOf(d.path);
        local = rename_::isLocal(lines, d.range.start);
        static const QRegularExpression global(QStringLiteral("^\\s*(global|nonlocal)\\b"));
        for (const QString &l : lines)
            if (local && global.match(l).hasMatch() && l.contains(name_)) local = false;
    }
    const int length = name_.toUtf8().size();
    for (const auto &f : r.files) {
        if (!isOurs(f.path)) continue;
        // Not h.line, which is cut down for a list.
        const QStringList lines = linesOf(f.path);
        for (const auto &h : f.hits) {
            const QString line = lines.value(h.row);
            if (known_.contains(key(f.path, h.row, h.column))) continue;
            if (local) {
                const QByteArray after = line.toUtf8().mid(h.column + length, 2);
                if (!after.startsWith('=') || after == "==") continue;
            }
            queue_.append({f.path, h.row, h.column, line});
        }
    }
    if (queue_.size() > kMaxChecks) {
        unchecked_ = queue_.size() - kMaxChecks;
        queue_.resize(kMaxChecks);
    }
    if (r.truncated) unchecked_ = std::max(unchecked_, 1);
    if (queue_.isEmpty()) {
        finish();
        return;
    }
    Q_EMIT progress(0, queue_.size());
    // A few at a time: the server takes them one by one, and closing the
    // dialog should not leave it with thousands to get through.
    for (int i = 0; i < 8; ++i) check();
}

void RenameSearch::check() {
    if (done_ || next_ >= queue_.size() || !lang_) return;
    const Place p = queue_[next_++];
    const QPointer<RenameSearch> self(this);
    lang_->definitionIn(p.path, p.line.toStdString(), {p.row, p.column},
                        [self, p](const QVector<LanguageService::Location> &defs,
                                  const QString &err) {
        if (!self || self->done_) return;
        bool same = false;
        for (const auto &d : defs)
            same = same || self->known_.contains(key(d.path, d.range.start.row, d.range.start.column));
        if (same) self->sure_.append(p);
        else if (defs.isEmpty() || !err.isEmpty()) self->unsure_.append(p);
        else ++self->elsewhere_;
        ++self->answered_;
        if (self->answered_ == self->queue_.size()) {
            self->finish();
            return;
        }
        if (self->answered_ % 20 == 0)
            Q_EMIT self->progress(self->answered_, self->queue_.size());
        self->check();
    });
}

void RenameSearch::finish(const QString &error) {
    if (done_) return;
    done_ = true;
    error_ = error;
    const auto order = [](const Place &a, const Place &b) {
        if (a.path != b.path) return a.path < b.path;
        return a.row != b.row ? a.row < b.row : a.column < b.column;
    };
    std::sort(sure_.begin(), sure_.end(), order);
    std::sort(unsure_.begin(), unsure_.end(), order);
    Q_EMIT finished();
}

// --- the dialog --------------------------------------------------------------

namespace {
constexpr int kPlaceRole = Qt::UserRole + 1;  // index into sure, or unsure
constexpr int kSureRole = Qt::UserRole + 2;
}  // namespace

RenameDialog::RenameDialog(RenameSearch *search, const QFont &codeFont, QWidget *parent)
    : QDialog(parent), search_(search), codeFont_(codeFont) {
    setObjectName("renameDialog");
    setWindowTitle(tr("Rename %1").arg(search->name()));
    auto *v = new QVBoxLayout(this);
    name_ = new QLineEdit(search->name());
    name_->setObjectName("renameName");
    name_->selectAll();
    v->addWidget(name_);
    note_ = new QLabel;
    note_->setObjectName("renameNote");
    note_->setWordWrap(true);
    v->addWidget(note_);
    tree_ = new QTreeWidget;
    tree_->setObjectName("renamePlaces");
    tree_->setColumnCount(2);
    tree_->setHeaderHidden(true);
    tree_->header()->setStretchLastSection(true);
    v->addWidget(tree_, 1);
    summary_ = new QLabel;
    summary_->setObjectName("renameSummary");
    summary_->setWordWrap(true);
    v->addWidget(summary_);
    box_ = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box_->button(QDialogButtonBox::Ok)->setText(tr("Rename"));
    connect(box_, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(box_);
    resize(680, 460);

    connect(name_, &QLineEdit::textChanged, this, &RenameDialog::validate);
    connect(tree_, &QTreeWidget::itemChanged, this, &RenameDialog::validate);
    connect(search, &RenameSearch::progress, this, [this](int done, int total) {
        summary_->setText(tr("Checking other uses of the word: %1 of %2").arg(done).arg(total));
    });
    connect(search, &RenameSearch::finished, this, &RenameDialog::fill);
    summary_->setText(tr("Looking for its uses..."));
    if (search->isDone()) fill();
    else validate();
}

void RenameDialog::fill() {
    const QSignalBlocker quiet(tree_);
    tree_->clear();
    const auto group = [&](const QVector<Place> &places, bool sure, QTreeWidgetItem *parent) {
        QTreeWidgetItem *file = nullptr;
        QString path;
        QMap<QString, int> count;
        for (const Place &p : places) ++count[p.path];
        for (int i = 0; i < places.size(); ++i) {
            const Place &p = places[i];
            if (!file || p.path != path) {
                path = p.path;
                file = new QTreeWidgetItem(QStringList{
                    QStringLiteral("%1 (%2)").arg(QFileInfo(path).fileName()).arg(count[path])});
                file->setToolTip(0, path);
                file->setFlags(file->flags() | Qt::ItemIsAutoTristate | Qt::ItemIsUserCheckable);
                if (parent) parent->addChild(file);
                else tree_->addTopLevelItem(file);
            }
            auto *row = new QTreeWidgetItem(
                file, QStringList{tr("line %1").arg(p.row + 1), p.line.trimmed()});
            row->setFont(1, codeFont_);
            row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
            row->setCheckState(0, sure ? Qt::Checked : Qt::Unchecked);
            row->setData(0, kPlaceRole, i);
            row->setData(0, kSureRole, sure);
        }
    };
    if (search_->error().isEmpty()) {
        group(search_->sure(), true, nullptr);
        if (!search_->unsure().isEmpty()) {
            auto *head = new QTreeWidgetItem(tree_, QStringList{
                tr("Not sure (%1)").arg(search_->unsure().size()),
                tr("Comments, strings, or objects of unknown type. Tick any to rename too.")});
            QFont f = head->font(0);
            f.setBold(true);
            head->setFont(0, f);
            head->setFlags(head->flags() | Qt::ItemIsAutoTristate | Qt::ItemIsUserCheckable);
            group(search_->unsure(), false, head);
        }
        if (search_->sure().size() + search_->unsure().size() <= 60) tree_->expandAll();
        else for (int i = 0; i < tree_->topLevelItemCount(); ++i)
            if (tree_->topLevelItem(i)->text(0).startsWith(tr("Not sure")))
                tree_->topLevelItem(i)->setExpanded(true);
        tree_->resizeColumnToContents(0);
    }
    validate();
}

QVector<Place> RenameDialog::places() const {
    QVector<Place> out;
    if (!search_) return out;
    for (QTreeWidgetItemIterator it(tree_); *it; ++it) {
        const QVariant i = (*it)->data(0, kPlaceRole);
        if (!i.isValid() || (*it)->checkState(0) != Qt::Checked) continue;
        out.append(((*it)->data(0, kSureRole).toBool() ? search_->sure() : search_->unsure())
                       .at(i.toInt()));
    }
    return out;
}

QString RenameDialog::newName() const { return name_->text().trimmed(); }

void RenameDialog::validate() {
    QPushButton *ok = box_->button(QDialogButtonBox::Ok);
    const QString name = newName();
    const bool done = search_ && search_->isDone();
    QString note;
    bool usable = done && search_->error().isEmpty();
    if (done && !search_->error().isEmpty()) {
        summary_->setText(search_->error());
    } else if (done) {
        const QVector<Place> ticked = places();
        QSet<QString> files;
        for (const Place &p : ticked) files.insert(p.path);
        QString s = tr("%1 in %2.")
                        .arg(ticked.size() == 1 ? tr("1 place") : tr("%1 places").arg(ticked.size()),
                             files.size() == 1 ? tr("1 file") : tr("%1 files").arg(files.size()));
        if (search_->elsewhere())
            s += QLatin1Char(' ') +
                 (search_->elsewhere() == 1
                      ? tr("1 other use of the word is a different %1, and stays.").arg(search_->name())
                      : tr("%1 other uses of the word are a different %2, and stay.")
                            .arg(search_->elsewhere()).arg(search_->name()));
        if (search_->unchecked())
            s += QLatin1Char(' ') + tr("%1 more uses of the word were not checked: there are too "
                                       "many. Look for them with Find in Files.")
                                        .arg(search_->unchecked());
        summary_->setText(s);
        usable = !ticked.isEmpty();
        // Already a name there: the two would become one.
        if (name != search_->name() && rename_::whyNotAName(name).isEmpty()) {
            const QRegularExpression word(QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(name)),
                                          QRegularExpression::UseUnicodePropertiesOption);
            QStringList taken;
            for (const QString &f : std::as_const(files))
                for (const QString &line : search_->linesOf(f))
                    if (line.contains(word)) {
                        taken << QFileInfo(f).fileName();
                        break;
                    }
            taken.sort();
            if (!taken.isEmpty())
                note = tr("%1 is already used in %2").arg(name, taken.mid(0, 3).join(", ")) +
                       (taken.size() > 3 ? tr(" and %1 more").arg(taken.size() - 3) : QString());
        }
    }
    const QString why = rename_::whyNotAName(name);
    if (!why.isEmpty()) note = why;
    note_->setText(note);
    ok->setEnabled(usable && why.isEmpty() && name != search_->name());
}
