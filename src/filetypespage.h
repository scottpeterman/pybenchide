// src/filetypespage.h
//
// Settings > File Types: a row for each file name or pattern, with what opens
// it (settings.json's "fileAssociations") and the language it is coloured as
// ("syntaxAssociations").
#pragma once

#include <QStringList>
#include <QWidget>
#include <functional>

#include "filetypes.h"

class QComboBox;
class QPushButton;
class QTableWidget;

class FileTypesPage : public QWidget {
    Q_OBJECT

public:
    enum Column { Files = 0, OpenWith = 1, Syntax = 2 };

    // `languages`: the grammar's modes. `plugins`: id -> name, of those that
    // open files.
    FileTypesPage(const filetypes::Map &openers, const filetypes::Map &types,
                  const QStringList &languages, const QMap<QString, QString> &plugins = {},
                  QWidget *parent = nullptr);

    filetypes::Map openers() const;
    filetypes::Map types() const;
    // Why the rows cannot be saved as they are, or empty.
    QString problem() const;
    // Something was changed here since the page was made or marked clean. An
    // untouched page must not write back what it was made with: the language
    // dialog can have added to it since.
    bool isEdited() const { return edited_; }
    void setClean() { edited_ = false; }

    int addRow(const QString &pattern = QString(), const QString &opener = QString(),
               const QString &mode = QString());
    void removeCurrent();

    // Choose Program asks this for a path (empty: cancelled).
    void setBrowseHandler(std::function<QString()> f) { browse_ = std::move(f); }

    QTableWidget *table() const { return table_; }
    QComboBox *openerBox(int row) const;
    QComboBox *syntaxBox(int row) const;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QString patternAt(int row) const;
    void updateButtons();

    QStringList languages_;
    QMap<QString, QString> plugins_;
    std::function<QString()> browse_;
    QTableWidget *table_;
    QPushButton *remove_;
    QPushButton *program_;
    bool edited_ = false;
};
