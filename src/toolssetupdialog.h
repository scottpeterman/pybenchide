// src/toolssetupdialog.h
//
// Set Up Python Tools: shown on the first run, and from the Help menu. Lists
// the Pythons on this machine, makes the tools venv from the one picked and
// installs debugpy, jedi-language-server and ruff in it, with the output in
// the dialog. It is finished only when all import; a failure stays here with
// its output, and nothing is written to settings.json. The packages plugins
// need go in after that, unless unchecked; failing at those leaves the tools
// set up and says so.
//
// The window does what needs the window, through the two handlers.
#pragma once

#include <QDialog>
#include <QPointer>
#include <functional>

#include "interpreterfinder.h"

class InterpreterProbe;
class QCheckBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTreeWidget;
class TerminalTab;

class ToolsSetupDialog : public QDialog {
    Q_OBJECT

public:
    // `venvDir`: where the tools venv goes. `roots`: where to look for Pythons.
    explicit ToolsSetupDialog(const QString &venvDir,
                              const InterpreterFinder::Roots &roots =
                                  InterpreterFinder::defaultRoots(),
                              QWidget *parent = nullptr);
    ~ToolsSetupDialog() override;

    // What the checkbox offers to install as well, as pip takes them. None
    // hides it.
    void setPluginPackages(const QStringList &requires_);

    // Before anything is touched. False, with the reason, to refuse.
    void setBeforeInstall(std::function<bool(QString *)> fn) { before_ = std::move(fn); }
    // The packages import under `python`: put it to use. False, with the
    // reason, if it cannot be saved.
    void setInstalled(std::function<bool(const QString &python, QString *)> fn) {
        installed_ = std::move(fn);
    }
    // The install failed or was stopped.
    void setNotInstalled(std::function<void()> fn) { notInstalled_ = std::move(fn); }
    // Colours and font for the output.
    void setTerminalStyler(std::function<void(TerminalTab *)> fn) { style_ = std::move(fn); }

    // Adds an interpreter by path, checks it and selects it: Browse...
    void addPython(const QString &path);
    QString selectedPython() const;
    void install();
    bool isInstalling() const { return installing_; }
    bool isScanning() const { return finder_->isScanning(); }

    QTreeWidget *list() const { return list_; }
    QPushButton *installButton() const { return install_; }
    QPushButton *closeButton() const { return close_; }
    QCheckBox *pluginsCheck() const { return plugins_; }
    QLabel *statusLabel() const { return status_; }
    TerminalTab *output() const { return term_; }

    // Escape, the close box and the Cancel button. While installing it stops
    // the install and goes back to the list; otherwise it closes.
    void reject() override;

Q_SIGNALS:
    void installFinished(bool ok);

private:
    void rebuild();
    void updateButtons();
    void finishInstall(int code);
    void showList(const QString &message);
    void setStatus(const QString &text, bool bad = false);

    QString venvDir_;
    InterpreterFinder::Roots roots_;
    InterpreterFinder *finder_ = nullptr;
    InterpreterProbe *probe_ = nullptr;
    QVector<InterpreterFinder::Candidate> browsed_;
    bool userPicked_ = false;
    bool installing_ = false;
    bool done_ = false;

    QStackedWidget *stack_ = nullptr;
    QTreeWidget *list_ = nullptr;
    QWidget *outputPage_ = nullptr;
    QPointer<TerminalTab> term_;
    QCheckBox *plugins_ = nullptr;
    QStringList pluginPackages_;
    QLabel *where_ = nullptr;
    QLabel *status_ = nullptr;
    QPushButton *browse_ = nullptr;
    QPushButton *again_ = nullptr;
    QPushButton *install_ = nullptr;
    QPushButton *close_ = nullptr;

    std::function<bool(QString *)> before_;
    std::function<bool(const QString &, QString *)> installed_;
    std::function<void()> notInstalled_;
    std::function<void(TerminalTab *)> style_;
};
