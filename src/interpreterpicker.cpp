// src/interpreterpicker.cpp
#include "interpreterpicker.h"

#include <QAction>
#include <QCoreApplication>
#include <QLineEdit>
#include <QMenu>

namespace {
InterpreterFinder::Roots &roots() {
    static InterpreterFinder::Roots r = InterpreterFinder::defaultRoots();
    return r;
}
QString &scannedFor() {
    static QString s;
    return s;
}
bool &everScanned() {
    static bool b = false;
    return b;
}
}  // namespace

InterpreterFinder *InterpreterPicker::finder() {
    static QPointer<InterpreterFinder> f;
    if (!f) f = new InterpreterFinder(QCoreApplication::instance());
    return f;
}

void InterpreterPicker::setRoots(const InterpreterFinder::Roots &r) {
    roots() = r.home.isEmpty() && r.pathDirs.isEmpty() ? InterpreterFinder::defaultRoots() : r;
    everScanned() = false;
}

InterpreterFinder::Roots InterpreterPicker::searchRoots() { return roots(); }

InterpreterPicker::InterpreterPicker(QLineEdit *field, std::function<QString()> projectRoot,
                                     QWidget *parent)
    : QToolButton(parent), field_(field), projectRoot_(std::move(projectRoot)) {
    setObjectName("interpreterPicker");
    setText(QStringLiteral("\u25BE"));
    setToolTip(tr("Pick an interpreter found on this machine"));
    setPopupMode(QToolButton::InstantPopup);
    menu_ = new QMenu(this);
    menu_->setObjectName("interpreterPickerMenu");
    setMenu(menu_);
    connect(menu_, &QMenu::aboutToShow, this, &InterpreterPicker::refresh);
    connect(finder(), &InterpreterFinder::updated, this, [this] {
        if (menu_->isVisible()) rebuild();
    });
    connect(finder(), &InterpreterFinder::finished, this, &InterpreterPicker::rebuild);
}

void InterpreterPicker::refresh() {
    const QString root = projectRoot_ ? projectRoot_() : QString();
    if (!everScanned() || root != scannedFor()) {
        everScanned() = true;
        scannedFor() = root;
        finder()->scan(root, roots());
    }
    rebuild();
}

void InterpreterPicker::rebuild() {
    menu_->clear();
    const auto &found = finder()->results();
    if (found.isEmpty() && !finder()->isScanning()) {
        QAction *none = menu_->addAction(tr("No interpreters found"));
        none->setEnabled(false);
    }
    for (const auto &c : found) {
        QAction *a = menu_->addAction(InterpreterFinder::label(c));
        a->setData(c.path);
        if (!c.executable.isEmpty() && c.executable != c.path)
            a->setToolTip(tr("sys.executable: %1").arg(c.executable));
        // A failed probe stays listed: it may still be what was meant.
        connect(a, &QAction::triggered, this, [this, path = c.path] {
            if (field_) field_->setText(path);
            Q_EMIT picked(path);
        });
    }
    menu_->addSeparator();
    QAction *again = menu_->addAction(finder()->isScanning() ? tr("Searching...")
                                                             : tr("Search Again"));
    again->setObjectName("interpreterPickerRescan");
    again->setEnabled(!finder()->isScanning());
    connect(again, &QAction::triggered, this, [this] {
        everScanned() = false;
        refresh();
        menu_->popup(mapToGlobal(QPoint(0, height())));
    });
}
