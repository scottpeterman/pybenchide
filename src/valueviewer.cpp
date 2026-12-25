// src/valueviewer.cpp
#include "valueviewer.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextDocument>
#include <QVBoxLayout>

ValueViewer::ValueViewer(const QString &name, QWidget *parent) : QDialog(parent) {
    setObjectName("valueViewer");
    setAttribute(Qt::WA_DeleteOnClose);
    setModal(false);
    setWindowTitle(tr("View: %1").arg(name));
    resize(720, 480);

    auto *layout = new QVBoxLayout(this);
    view_ = new QPlainTextEdit(this);
    view_->setObjectName("valueText");
    view_->setReadOnly(true);
    view_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    view_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    view_->setPlainText(tr("loading..."));
    layout->addWidget(view_, 1);
    said_ = new QLabel(this);
    said_->setObjectName("valueSaid");
    said_->setTextFormat(Qt::PlainText);
    said_->setWordWrap(true);
    said_->hide();
    layout->addWidget(said_);

    auto *buttons = new QHBoxLayout;
    toggle_ = new QCheckBox(this);
    toggle_->setObjectName("valueToggle");
    toggle_->setChecked(true);
    toggle_->hide();  // until there are two forms
    connect(toggle_, &QCheckBox::toggled, this, [this] { refresh(); });
    auto *wrap = new QCheckBox(tr("Wrap"), this);
    wrap->setObjectName("valueWrap");
    wrap->setChecked(true);
    connect(wrap, &QCheckBox::toggled, this, [this](bool on) {
        view_->setLineWrapMode(on ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    });
    auto *copy = new QPushButton(tr("Copy"), this);
    connect(copy, &QPushButton::clicked, this,
            [this] { QApplication::clipboard()->setText(view_->toPlainText()); });
    auto *close = new QPushButton(tr("Close"), this);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    save_ = new QPushButton(tr("Save"), this);
    save_->setObjectName("valueSave");
    save_->hide();
    connect(save_, &QPushButton::clicked, this, [this] {
        save_->setEnabled(false);
        said_->hide();
        Q_EMIT saveRequested(typed());
    });
    for (QPushButton *b : {copy, close, save_}) b->setAutoDefault(false);
    buttons->addWidget(toggle_);
    buttons->addWidget(wrap);
    buttons->addStretch(1);
    buttons->addWidget(save_);
    buttons->addWidget(copy);
    buttons->addWidget(close);
    layout->addLayout(buttons);
}

void ValueViewer::setValue(const QString &text) {
    two_ = false;
    primary_ = text;
    secondary_.clear();
    toggle_->hide();
    refresh();
}

void ValueViewer::setValues(const QString &primary, const QString &secondary,
                            const QString &toggleLabel) {
    two_ = true;
    primary_ = primary;
    secondary_ = secondary;
    toggle_->setText(toggleLabel);
    toggle_->show();
    refresh();
}

bool ValueViewer::allowSaving(const QString &name) {
    crlf_ = primary_.contains(QLatin1String("\r\n"));  // as much device output has it
    if (typed() != primary_) return false;
    setWindowTitle(tr("Edit: %1").arg(name));
    view_->setReadOnly(false);
    view_->document()->setModified(false);
    save_->show();
    save_->setEnabled(false);
    connect(view_->document(), &QTextDocument::contentsChanged, this, [this] {
        save_->setEnabled(view_->document()->isModified());
        warned_ = false;
    });
    return true;
}

void ValueViewer::saveFailed(const QString &why) {
    said_->setText(why);
    said_->show();
    save_->setEnabled(true);
}

void ValueViewer::reject() {
    if (!view_->isReadOnly() && view_->document()->isModified() && !warned_) {
        warned_ = true;
        said_->setText(tr("Not saved. Close again to drop the changes."));
        said_->show();
        return;
    }
    QDialog::reject();
}

QString ValueViewer::typed() const {
    // Not toPlainText(), which turns no-break spaces into spaces.
    QString s = view_->document()->toRawText();
    s.replace(QChar(0x2029), QLatin1Char('\n')).replace(QChar(0x2028), QLatin1Char('\n'));
    if (crlf_) s.replace(QLatin1Char('\n'), QLatin1String("\r\n"));
    return s;
}

void ValueViewer::setFont(const QFont &font) { view_->setFont(font); }

QString ValueViewer::text() const { return view_->toPlainText(); }

void ValueViewer::refresh() {
    view_->setPlainText(two_ && !toggle_->isChecked() ? secondary_ : primary_);
}
