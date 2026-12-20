// src/pastedialog.h
//
// PyCharm's Copy / Move dialog, shown on Paste in the project tree: where
// the clipboard's files go, and for a single item the name it gets there.
//
//   New name       one item only; prefilled with the source's own name,
//                  editable, the part before the extension selected
//   To directory   the folder pasted into; editable, with a "..." button
//
// OK is refused, with the reason under the fields, for a name that is not one
// (empty, "." or "..", a slash in it), a folder that does not exist, or a
// single item pasted onto itself (same folder, same name). Any other name
// already taken in the folder is left to the conflict dialog (Replace / Skip
// / Keep both), as it is for many items.
#pragma once

#include <QDialog>
#include <QStringList>

class QDialogButtonBox;
class QLabel;
class QLineEdit;

class PasteDialog : public QDialog {
    Q_OBJECT
public:
    PasteDialog(const QStringList &sources, const QString &destDir, bool move,
                QWidget *parent = nullptr);

    // Empty with more than one source.
    QString newName() const;
    QString destDir() const;

    // The reason OK is refused, or empty. For the tests.
    QString problem() const;

    QLineEdit *nameEdit() const { return m_name; }
    QLineEdit *dirEdit() const { return m_dir; }

private:
    void validate();

    QStringList m_sources;
    bool m_move = false;
    QLineEdit *m_name = nullptr;  // null with more than one source
    QLineEdit *m_dir = nullptr;
    QLabel *m_problem = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
};
