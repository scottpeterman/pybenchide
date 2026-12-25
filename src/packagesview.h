// src/packagesview.h
//
// The Packages tab of the bottom panel: what is installed for the project's
// interpreter, with a field to install more, and Upgrade and Uninstall. It
// lists and asks; MainWindow runs the commands in the Setup tab, so that what
// pip says is there to be read, and has it list again afterwards.
#pragma once

#include <QProcess>
#include <QTimer>
#include <QWidget>
#include <functional>

#include "packages.h"

class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

class PackagesView : public QWidget {
    Q_OBJECT

public:
    enum Column { Name = 0, Version = 1, Latest = 2, Summary = 3 };

    explicit PackagesView(QWidget *parent = nullptr);
    ~PackagesView() override;

    // The interpreter whose packages these are. A new one is listed now if
    // the tab is showing, else when it is shown.
    void setInterpreter(const QString &python);
    QString interpreter() const { return python_; }
    void refresh();          // now if showing, else when shown
    void checkForUpdates();  // asks PyPI, so only when it is asked for
    // `command` has worked: what was typed for it is done with.
    void installed(const QStringList &command);
    // A command is running: nothing can be started.
    void setBusy(bool busy);

    const packages::Listing &listing() const { return listing_; }
    bool isListing() const { return lister_.state() != QProcess::NotRunning; }
    bool isChecking() const { return checker_.state() != QProcess::NotRunning; }
    QStringList selectedNames() const;

    QTreeWidget *list() const { return list_; }
    QLineEdit *filterField() const { return filter_; }
    QLineEdit *installField() const { return install_; }
    QLabel *about() const { return about_; }
    QPushButton *button(const char *name) const;
    QMenu *buildMenu();  // the caller owns it

    // Asked before anything is uninstalled. For the tests.
    void setConfirmHandler(std::function<bool(const QString &text)> f) { confirm_ = std::move(f); }

Q_SIGNALS:
    void commandRequested(const QStringList &command);
    void createVenvRequested();
    void listed();
    void checked();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void startListing();
    void fill(const packages::Listing &listing);
    void applyFilter();
    void sync();  // the buttons and the line at the top
    void say(const QString &text, bool isError = false);
    void installTyped();
    void upgradeSelected();
    void uninstallSelected();
    packages::Tool tool() const;

    QString python_;
    bool stale_ = true;
    bool busy_ = false;
    packages::Listing listing_;
    QHash<QString, QString> latest_;
    QProcess lister_;
    QProcess checker_;
    QTimer timeout_;
    std::function<bool(const QString &)> confirm_;

    QLabel *about_;
    QPushButton *venv_;
    QLineEdit *filter_;
    QTreeWidget *list_;
    QLineEdit *install_;
    QPushButton *installButton_;
    QPushButton *upgrade_;
    QPushButton *uninstall_;
    QPushButton *updates_;
    QPushButton *refresh_;
    QLabel *says_;
};
