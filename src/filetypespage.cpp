// src/filetypespage.cpp
#include "filetypespage.h"

#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>

FileTypesPage::FileTypesPage(const filetypes::Map &openers, const filetypes::Map &types,
                             const QStringList &languages, const QMap<QString, QString> &plugins,
                             QWidget *parent)
    : QWidget(parent), languages_(languages), plugins_(plugins) {
    std::sort(languages_.begin(), languages_.end(), [](const QString &a, const QString &b) {
        return filetypes::label(a).compare(filetypes::label(b), Qt::CaseInsensitive) < 0;
    });
    auto *col = new QVBoxLayout(this);
    auto *about = new QLabel(
        tr("What opens each kind of file from the project tree and Go to File, and the language "
           "the editor colours it as. Files is a name or a wildcard, such as *.cfg."),
        this);
    about->setWordWrap(true);
    col->addWidget(about);

    table_ = new QTableWidget(0, 3, this);
    table_->setObjectName("fileTypesTable");
    table_->setHorizontalHeaderLabels({tr("Files"), tr("Open with"), tr("Syntax")});
    table_->verticalHeader()->hide();
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->horizontalHeader()->setSectionResizeMode(Files, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(OpenWith, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(Syntax, QHeaderView::Interactive);
    table_->setColumnWidth(Files, 150);
    table_->setColumnWidth(Syntax, 180);
    col->addWidget(table_, 1);

    auto *row = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add"), this);
    add->setObjectName("fileTypesAdd");
    remove_ = new QPushButton(tr("Remove"), this);
    remove_->setObjectName("fileTypesRemove");
    program_ = new QPushButton(tr("Choose Program..."), this);
    program_->setObjectName("fileTypesProgram");
    for (QPushButton *b : {add, remove_, program_}) {
        b->setAutoDefault(false);
        row->addWidget(b);
    }
    row->addStretch(1);
    col->addLayout(row);

    auto *how = new QLabel(
        tr("Default opens text in the editor and asks about anything else. Editor opens it here either way. A "
           "command gets the file as its last argument, or where {file} is written. A name wins "
           "over a wildcard, and a longer wildcard over a shorter one."),
        this);
    how->setWordWrap(true);
    how->setForegroundRole(QPalette::PlaceholderText);
    col->addWidget(how);

    filetypes::Map all = types;
    for (auto it = openers.cbegin(); it != openers.cend(); ++it)
        if (!all.contains(it.key())) all.insert(it.key(), QString());
    for (auto it = all.cbegin(); it != all.cend(); ++it)
        addRow(it.key(), openers.value(it.key()), it.value());
    if (table_->rowCount() > 0) table_->setCurrentCell(0, Files);

    connect(add, &QPushButton::clicked, this, [this] {
        const int r = addRow();
        edited_ = true;
        table_->setCurrentCell(r, Files);
        table_->editItem(table_->item(r, Files));
    });
    connect(remove_, &QPushButton::clicked, this, &FileTypesPage::removeCurrent);
    connect(program_, &QPushButton::clicked, this, [this] {
        const int r = table_->currentRow();
        if (r < 0 || !browse_) return;
        const QString path = browse_();
        if (path.isEmpty()) return;
        const QString p = QDir::toNativeSeparators(path);
        openerBox(r)->setEditText(p.contains(QLatin1Char(' ')) ? QStringLiteral("\"%1\"").arg(p) : p);
    });
    connect(table_, &QTableWidget::itemChanged, this, [this] { edited_ = true; });
    connect(table_, &QTableWidget::currentCellChanged, this, &FileTypesPage::updateButtons);
    updateButtons();
    edited_ = false;
}

int FileTypesPage::addRow(const QString &pattern, const QString &opener, const QString &mode) {
    const int r = table_->rowCount();
    table_->insertRow(r);
    table_->setItem(r, Files, new QTableWidgetItem(pattern));

    auto *open = new QComboBox(table_);
    open->setEditable(true);
    open->setInsertPolicy(QComboBox::NoInsert);
    open->addItem(tr("Default"), QString());
    open->addItem(tr("Editor"), filetypes::kOpenInEditor);
    open->addItem(tr("System app"), filetypes::kOpenWithSystem);
    for (auto it = plugins_.cbegin(); it != plugins_.cend(); ++it)
        open->addItem(tr("%1 (plugin)").arg(it.value()), filetypes::kOpenInPlugin + it.key());
    if (const int i = open->findData(opener); i >= 0) open->setCurrentIndex(i);
    else open->setEditText(opener);
    open->lineEdit()->setPlaceholderText(tr("Default"));
    open->lineEdit()->setCursorPosition(0);

    auto *syntax = new QComboBox(table_);
    syntax->addItem(tr("Automatic"), QString());
    for (const QString &m : std::as_const(languages_)) syntax->addItem(filetypes::label(m), m);
    // One the grammar does not have is kept as it was written.
    if (syntax->findData(mode) < 0) syntax->addItem(mode, mode);
    syntax->setCurrentIndex(syntax->findData(mode));

    for (QComboBox *b : {open, syntax}) {
        // Scrolling the table must not change what the pointer passes over.
        b->setFocusPolicy(Qt::StrongFocus);
        b->installEventFilter(this);
        connect(b, &QComboBox::currentTextChanged, this, [this] { edited_ = true; });
    }
    open->lineEdit()->installEventFilter(this);
    table_->setCellWidget(r, OpenWith, open);
    table_->setCellWidget(r, Syntax, syntax);
    return r;
}

void FileTypesPage::removeCurrent() {
    const int r = table_->currentRow();
    if (r < 0) return;
    table_->removeRow(r);
    edited_ = true;
    updateButtons();
}

QComboBox *FileTypesPage::openerBox(int row) const {
    return qobject_cast<QComboBox *>(table_->cellWidget(row, OpenWith));
}

QComboBox *FileTypesPage::syntaxBox(int row) const {
    return qobject_cast<QComboBox *>(table_->cellWidget(row, Syntax));
}

QString FileTypesPage::patternAt(int row) const {
    return table_->item(row, Files)->text().trimmed();
}

filetypes::Map FileTypesPage::openers() const {
    filetypes::Map out;
    for (int r = 0; r < table_->rowCount(); ++r) {
        const QComboBox *b = openerBox(r);
        const QString text = b->currentText().trimmed();
        // The text, not the index: typing leaves the index where it was.
        const int i = b->findText(text, Qt::MatchFixedString);
        const QString v = i >= 0 ? b->itemData(i).toString() : text;
        if (!v.isEmpty()) out.insert(patternAt(r), v);
    }
    return out;
}

filetypes::Map FileTypesPage::types() const {
    filetypes::Map out;
    for (int r = 0; r < table_->rowCount(); ++r)
        if (const QString m = syntaxBox(r)->currentData().toString(); !m.isEmpty())
            out.insert(patternAt(r), m);
    return out;
}

QString FileTypesPage::problem() const {
    QStringList seen;
    for (int r = 0; r < table_->rowCount(); ++r) {
        const QString p = patternAt(r);
        if (p.isEmpty()) return tr("File Types: row %1 has no file name or wildcard").arg(r + 1);
        if (p.contains(QLatin1Char('/')) || p.contains(QLatin1Char('\\')))
            return tr("File Types: \"%1\" has a folder in it; only the file's name is matched").arg(p);
        if (seen.contains(p, Qt::CaseInsensitive))
            return tr("File Types: \"%1\" is there twice").arg(p);
        seen << p;
    }
    return QString();
}

void FileTypesPage::updateButtons() {
    const bool on = table_->currentRow() >= 0;
    remove_->setEnabled(on);
    program_->setEnabled(on);
}

bool FileTypesPage::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::Wheel) {
        event->ignore();
        return true;
    }
    // Clicking into a row's box makes it the row Remove and Choose Program
    // act on.
    if (event->type() == QEvent::FocusIn)
        for (int r = 0; r < table_->rowCount(); ++r) {
            const QComboBox *o = openerBox(r);
            if (watched == o || (o && watched == o->lineEdit()) || watched == syntaxBox(r))
                table_->setCurrentCell(r, Files);
        }
    return QWidget::eventFilter(watched, event);
}
