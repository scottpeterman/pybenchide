// src/valueviewer.h
//
// View Value: one variable's whole value in a window of its own, wrapped and
// scrollable, for the long reprs that Variables cuts off at the end of a
// row: a device dict, a page of CLI output, a big list. Read-only, and not
// modal, so several can be open side by side while stepping. Each closes
// itself and is deleted on close. A plugin's table also uses it to change a
// value, when there is somewhere to save it to.
#pragma once

#include <QDialog>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

class ValueViewer : public QDialog {
    Q_OBJECT

public:
    explicit ValueViewer(const QString &name, QWidget *parent = nullptr);

    // One form of the value, and no toggle.
    void setValue(const QString &text);
    // Two forms with a checkbox between them, `primary` shown while it is
    // ticked (the default): a str as text and as its repr, anything else
    // pretty-printed and as its repr.
    void setValues(const QString &primary, const QString &secondary, const QString &toggleLabel);
    void setFont(const QFont &font);

    // After setValue(): it can be typed in, and Save sends saveRequested().
    // False, and it stays read-only, if this text would not come back out of
    // the editor as it went in (a lone CR, say).
    bool allowSaving(const QString &name);
    // Why it was not saved. The text stays, to be tried again.
    void saveFailed(const QString &why);

    QString text() const;
    QPlainTextEdit *view() const { return view_; }
    QCheckBox *toggleBox() const { return toggle_; }
    QPushButton *saveButton() const { return save_; }

Q_SIGNALS:
    void saveRequested(const QString &text);

public Q_SLOTS:
    void reject() override;  // Esc and Close, which ask twice with changes made

private:
    QString typed() const;
    void refresh();

    QPlainTextEdit *view_ = nullptr;
    QCheckBox *toggle_ = nullptr;
    QPushButton *save_ = nullptr;
    QLabel *said_ = nullptr;
    bool crlf_ = false;
    bool warned_ = false;
    QString primary_;
    QString secondary_;
    bool two_ = false;
};
