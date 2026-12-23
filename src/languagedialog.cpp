// src/languagedialog.cpp
#include "languagedialog.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include "filetypes.h"

LanguageDialog::LanguageDialog(const QStringList &modes, const QString &current,
                               const QString &pattern, QWidget *parent)
    : QDialog(parent) {
    setObjectName("languageDialog");
    setWindowTitle(tr("Language"));
    auto *l = new QVBoxLayout(this);
    field_ = new QLineEdit(this);
    field_->setObjectName("languageFilter");
    field_->setPlaceholderText(tr("Type to narrow the list"));
    field_->setClearButtonEnabled(true);
    field_->installEventFilter(this);
    list_ = new QListWidget(this);
    list_->setObjectName("languageList");
    list_->setUniformItemSizes(true);
    for (const QString &m : modes) {
        auto *it = new QListWidgetItem(filetypes::label(m), list_);
        it->setData(Qt::UserRole, m);
    }
    list_->sortItems();
    forAll_ = new QCheckBox(tr("Use for every %1 file").arg(pattern), this);
    forAll_->setObjectName("languageForAll");
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    l->addWidget(field_);
    l->addWidget(list_, 1);
    l->addWidget(forAll_);
    l->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(field_, &QLineEdit::textChanged, this, &LanguageDialog::filter);
    connect(list_, &QListWidget::itemDoubleClicked, this, &QDialog::accept);
    connect(list_, &QListWidget::currentItemChanged, this,
            [this] { ok_->setEnabled(!mode().isEmpty()); });
    for (int i = 0; i < list_->count(); ++i)
        if (list_->item(i)->data(Qt::UserRole).toString() == current) list_->setCurrentRow(i);
    ok_->setEnabled(!mode().isEmpty());
    resize(360, 420);
    if (QListWidgetItem *it = list_->currentItem())
        list_->scrollToItem(it, QAbstractItemView::PositionAtCenter);
}

QString LanguageDialog::mode() const {
    const QListWidgetItem *it = list_->currentItem();
    return it && !it->isHidden() ? it->data(Qt::UserRole).toString() : QString();
}

bool LanguageDialog::forAll() const { return forAll_->isChecked(); }

void LanguageDialog::filter(const QString &text) {
    const QString t = text.trimmed();
    QListWidgetItem *start = nullptr, *any = nullptr;
    for (int i = 0; i < list_->count(); ++i) {
        QListWidgetItem *it = list_->item(i);
        // The mode's own name too: it is what settings.json has.
        const QString name = it->text(), mode = it->data(Qt::UserRole).toString();
        const bool show = name.contains(t, Qt::CaseInsensitive) ||
                          mode.contains(t, Qt::CaseInsensitive);
        it->setHidden(!show);
        if (!show) continue;
        if (!any) any = it;
        if (!start && (name.startsWith(t, Qt::CaseInsensitive) ||
                       mode.startsWith(t, Qt::CaseInsensitive)))
            start = it;
    }
    if (!t.isEmpty()) list_->setCurrentItem(start ? start : any);
    if (QListWidgetItem *it = list_->currentItem()) list_->scrollToItem(it);
    ok_->setEnabled(!mode().isEmpty());
}

bool LanguageDialog::eventFilter(QObject *watched, QEvent *event) {
    // The arrows move the list while the field keeps the cursor.
    if (watched == field_ && event->type() == QEvent::KeyPress) {
        const int k = static_cast<QKeyEvent *>(event)->key();
        if (k == Qt::Key_Up || k == Qt::Key_Down || k == Qt::Key_PageUp || k == Qt::Key_PageDown) {
            QCoreApplication::sendEvent(list_, event);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}
