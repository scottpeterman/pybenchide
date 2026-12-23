// src/breakpointdialog.cpp
#include "breakpointdialog.h"
#include "messagecolors.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

QString BreakpointProps::summary() const {
    QStringList parts;
    if (!condition.trimmed().isEmpty())
        parts << QObject::tr("if %1").arg(condition.trimmed());
    if (!hitCondition.trimmed().isEmpty())
        parts << QObject::tr("hit %1").arg(hitCondition.trimmed());
    if (!logMessage.isEmpty()) parts << QObject::tr("log \"%1\"").arg(logMessage);
    if (removeOnHit) parts << QObject::tr("once");
    return parts.join(QStringLiteral(", "));
}

bool BreakpointDialog::isValidHitCondition(const QString &text) {
    if (text.trimmed().isEmpty()) return true;
    static const QRegularExpression re(QStringLiteral("^\\s*(==|>=|<=|>|<|%)?\\s*\\d+\\s*$"));
    return re.match(text).hasMatch();
}

BreakpointDialog::BreakpointDialog(const QString &location, bool exists, QWidget *parent)
    : QDialog(parent) {
    setObjectName("breakpointDialog");
    setWindowTitle(exists ? tr("Breakpoint at %1").arg(location)
                          : tr("New Breakpoint at %1").arg(location));
    auto *outer = new QVBoxLayout(this);

    enabled_ = new QCheckBox(tr("&Enabled"), this);
    enabled_->setObjectName("bpEnabled");
    enabled_->setChecked(true);
    outer->addWidget(enabled_);

    auto *form = new QFormLayout;
    condition_ = new QLineEdit(this);
    condition_->setObjectName("bpCondition");
    condition_->setPlaceholderText(tr("Python expression, e.g. i > 3"));
    condition_->setToolTip(tr("Stop only when this is true, evaluated in the breakpoint's "
                              "frame each time the line runs."));
    form->addRow(tr("&Condition:"), condition_);

    hit_ = new QLineEdit(this);
    hit_->setObjectName("bpHitCount");
    hit_->setPlaceholderText(tr("e.g. 5, >=5, %3"));
    hit_->setToolTip(tr("Stop on a hit count: 5 or ==5 on the fifth hit, >=5 from the fifth "
                        "on, %3 on every third. Counted after the condition."));
    form->addRow(tr("&Hit count:"), hit_);
    outer->addLayout(form);

    logBox_ = new QCheckBox(tr("&Log a message instead of stopping"), this);
    logBox_->setObjectName("bpLogBox");
    outer->addWidget(logBox_);
    log_ = new QLineEdit(this);
    log_->setObjectName("bpLogMessage");
    log_->setPlaceholderText(tr("i is {i}, total {sum(items)}"));
    log_->setToolTip(tr("Printed to the Run tab each time the breakpoint is hit. Expressions "
                        "in {braces} are evaluated in the frame."));
    log_->setEnabled(false);
    outer->addWidget(log_);

    once_ = new QCheckBox(tr("Remove &once hit"), this);
    once_->setObjectName("bpOnce");
    once_->setToolTip(tr("The breakpoint is removed the first time the program stops at it."));
    outer->addWidget(once_);

    error_ = new QLabel(this);
    error_->setObjectName("bpError");
    error_->setStyleSheet(messagecolors::errorStyle(palette()));
    error_->setVisible(false);
    outer->addWidget(error_);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    if (exists) {
        QPushButton *rm = buttons->addButton(tr("&Remove"), QDialogButtonBox::DestructiveRole);
        rm->setObjectName("bpRemove");
        connect(rm, &QPushButton::clicked, this, [this] {
            remove_ = true;
            accept();
        });
    }
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(buttons);

    connect(logBox_, &QCheckBox::toggled, this, [this](bool on) {
        log_->setEnabled(on);
        once_->setEnabled(!on);  // a logpoint never stops
        if (on) log_->setFocus();
        validate();
    });
    connect(hit_, &QLineEdit::textChanged, this, &BreakpointDialog::validate);
    connect(log_, &QLineEdit::textChanged, this, &BreakpointDialog::validate);
    setMinimumWidth(420);
    condition_->setFocus();
    validate();
}

void BreakpointDialog::setValues(bool enabled, const BreakpointProps &props) {
    enabled_->setChecked(enabled);
    condition_->setText(props.condition);
    hit_->setText(props.hitCondition);
    logBox_->setChecked(!props.logMessage.isEmpty());
    log_->setText(props.logMessage);
    once_->setChecked(props.removeOnHit);
    validate();
}

bool BreakpointDialog::isBreakpointEnabled() const { return enabled_->isChecked(); }

BreakpointProps BreakpointDialog::props() const {
    BreakpointProps p;
    p.condition = condition_->text().trimmed();
    p.hitCondition = hit_->text().trimmed();
    if (logBox_->isChecked()) p.logMessage = log_->text();
    else p.removeOnHit = once_->isChecked();
    return p;
}

void BreakpointDialog::validate() {
    QString err;
    if (!isValidHitCondition(hit_->text()))
        err = tr("Hit count is a number, optionally after ==, >, >=, <, <= or %.");
    else if (logBox_->isChecked() && log_->text().trimmed().isEmpty())
        err = tr("Enter the message to log, or clear the checkbox.");
    error_->setText(err);
    error_->setVisible(!err.isEmpty());
    ok_->setEnabled(err.isEmpty());
}
