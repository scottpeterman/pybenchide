// src/breakpointdialog.h
//
// Edit Breakpoint: one breakpoint's properties, as PyCharm's popup on the dot.
// Enabled, a condition, a hit count, and a log message that turns it into a
// logpoint. Every field maps onto DAP's SourceBreakpoint, which debugpy
// supports in full; this is only the UI. The values live in MainWindow, keyed
// by the marker, since the editor's markers carry no data of their own.
#pragma once

#include <QDialog>
#include <QString>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;

// What a breakpoint carries beyond its line. Empty strings mean "not set".
struct BreakpointProps {
    QString condition;
    QString hitCondition;
    QString logMessage;
    // Taken out by pybenchide the first time it stops; debugpy has no such
    // thing and is not told.
    bool removeOnHit = false;
    bool isEmpty() const {
        return condition.trimmed().isEmpty() && hitCondition.trimmed().isEmpty() &&
               logMessage.isEmpty() && !removeOnHit;
    }
    bool operator==(const BreakpointProps &o) const {
        return condition == o.condition && hitCondition == o.hitCondition &&
               logMessage == o.logMessage && removeOnHit == o.removeOnHit;
    }
    bool operator!=(const BreakpointProps &o) const { return !(*this == o); }
    // One line for a tooltip or the Breakpoints window: "if x > 3, hit >=2".
    QString summary() const;
};

class BreakpointDialog : public QDialog {
    Q_OBJECT

public:
    // `location` names the breakpoint in the title, as "sample.py:11".
    // `exists` false: the dialog adds one, and has no Remove button.
    BreakpointDialog(const QString &location, bool exists, QWidget *parent = nullptr);

    void setValues(bool enabled, const BreakpointProps &props);
    bool isBreakpointEnabled() const;
    BreakpointProps props() const;
    // Closed with Remove rather than OK or Cancel.
    bool removeRequested() const { return remove_; }

    // debugpy's hit conditions: a count (5), or ==, >, >=, <, <= or % and a
    // count. Empty is valid: no hit condition.
    static bool isValidHitCondition(const QString &text);

    QCheckBox *enabledBox() const { return enabled_; }
    QLineEdit *conditionEdit() const { return condition_; }
    QLineEdit *hitEdit() const { return hit_; }
    QCheckBox *logBox() const { return logBox_; }
    QLineEdit *logEdit() const { return log_; }
    QCheckBox *onceBox() const { return once_; }
    QPushButton *okButton() const { return ok_; }
    QLabel *errorLabel() const { return error_; }

private:
    void validate();

    QCheckBox *enabled_ = nullptr;
    QLineEdit *condition_ = nullptr;
    QLineEdit *hit_ = nullptr;
    QCheckBox *logBox_ = nullptr;
    QLineEdit *log_ = nullptr;
    QCheckBox *once_ = nullptr;
    QLabel *error_ = nullptr;
    QPushButton *ok_ = nullptr;
    bool remove_ = false;
};
