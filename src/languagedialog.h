// src/languagedialog.h
//
// View > Language, and the language in the status bar: every language the
// grammar has, narrowed as you type, with a box to use the choice for every
// file of that kind.
#pragma once

#include <QDialog>
#include <QStringList>

class QCheckBox;
class QLineEdit;
class QListWidget;
class QPushButton;

class LanguageDialog : public QDialog {
    Q_OBJECT

public:
    // `pattern`: what the box offers ("*.j2"); `current` starts selected.
    LanguageDialog(const QStringList &modes, const QString &current, const QString &pattern,
                   QWidget *parent = nullptr);

    QString mode() const;  // empty when nothing matches what was typed
    bool forAll() const;

    QLineEdit *field() const { return field_; }
    QListWidget *list() const { return list_; }
    QCheckBox *forAllBox() const { return forAll_; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void filter(const QString &text);

    QLineEdit *field_;
    QListWidget *list_;
    QCheckBox *forAll_;
    QPushButton *ok_;
};
