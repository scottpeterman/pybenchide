// src/structureview.h
//
// View > Structure: the current file's classes, functions and variables,
// nested as they are in it. A click goes there, and the one the caret is in
// is selected.
#pragma once

#include <QHash>
#include <QSet>
#include <QTreeWidget>
#include <QVector>

#include "languageservice.h"

class StructureView : public QTreeWidget {
    Q_OBJECT

public:
    explicit StructureView(QWidget *parent = nullptr);

    // `path`'s symbols. What was collapsed in a file stays collapsed, by name.
    void setSymbols(const QString &path, const QVector<LanguageService::Symbol> &symbols);
    // Nothing to list, and why, in the middle of the empty view.
    void setMessage(const QString &text);
    QString message() const { return message_; }
    QString path() const { return path_; }

    // Selects the innermost symbol `row` is in, or none.
    void setCaretRow(int row);

    void setDark(bool dark);

Q_SIGNALS:
    void symbolChosen(const QString &path, int row, int column);

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void add(QTreeWidgetItem *parent, const QVector<LanguageService::Symbol> &symbols,
             const QString &prefix);
    void choose(QTreeWidgetItem *item);
    QIcon iconFor(int kind) const;

    QString path_;
    QString message_;
    QVector<LanguageService::Symbol> symbols_;
    QHash<QString, QSet<QString>> collapsed_;  // by path: "Router.connect"
    bool filling_ = false;
    bool dark_ = false;
    int caretRow_ = -1;
};
