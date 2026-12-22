// src/interpreterpicker.h
//
// The ▾ button beside an interpreter field. Its menu lists what
// InterpreterFinder found, with each one's version and where it came from;
// picking one puts its path in the field. The field stays editable for
// anything not found. One scan is shared by every picker in the app and
// reused until Search Again, since probing a dozen interpreters takes a
// second or two.
#pragma once

#include <QPointer>
#include <QToolButton>
#include <functional>

#include "interpreterfinder.h"

class QLineEdit;
class QMenu;

class InterpreterPicker : public QToolButton {
    Q_OBJECT

public:
    // `projectRoot` is asked each time the menu opens, for the venvs in and
    // beside the project; it may return an empty string.
    InterpreterPicker(QLineEdit *field, std::function<QString()> projectRoot,
                      QWidget *parent = nullptr);

    // The scan every picker shares.
    static InterpreterFinder *finder();
    // Tests: where the shared finder looks. Reset with a default Roots.
    static void setRoots(const InterpreterFinder::Roots &roots);
    static InterpreterFinder::Roots searchRoots();

    QMenu *pickerMenu() const { return menu_; }
    // Fills the menu from the last scan, starting one if there is none or
    // the project changed. Called when the menu is about to show.
    void refresh();

Q_SIGNALS:
    void picked(const QString &path);

private:
    void rebuild();

    QPointer<QLineEdit> field_;
    std::function<QString()> projectRoot_;
    QMenu *menu_ = nullptr;
};
