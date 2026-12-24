// src/pluginsetupdialog.h
//
// Asked before a plugin is added, updated or linked, and before its packages
// are installed again: what it is, what it can do, what pip will fetch. Then
// it makes the plugin's venv (docs/PLUGINS.md) with the output on show, and
// closes when that worked. When it didn't, it stays with the output, and what
// was there before is still there.
#pragma once

#include <QDialog>
#include <QPointer>
#include <functional>

#include "interpreterprobe.h"
#include "pluginstore.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class TerminalTab;

class PluginSetupDialog : public QDialog {
    Q_OBJECT

public:
    struct Request {
        enum Kind { Add, Link, Packages };
        Kind kind = Add;
        PluginManifest plugin;
        QString oldVersion;  // Add: the one it replaces; empty for a new one
        QString note;        // something more to say; may be empty
        bool install = true;  // its venv has to be made
        QString python;       // to make that from, unless another is picked
    };

    PluginSetupDialog(const PluginStore &store, const Request &request, QWidget *parent = nullptr);
    ~PluginSetupDialog() override;

    // Before anything is touched. False, with the reason, to refuse.
    void setBefore(std::function<bool(QString *)> fn) { before_ = std::move(fn); }
    // Its packages are in: put the plugin in place. False, with the reason,
    // and the old packages come back too.
    void setCommit(std::function<bool(QString *)> fn) { commit_ = std::move(fn); }
    void setTerminalStyler(std::function<void(TerminalTab *)> fn) { style_ = std::move(fn); }

    const Request &request() const { return request_; }
    void go();
    bool isInstalling() const { return installing_; }

    QLabel *heading() const { return heading_; }
    QLabel *details() const { return details_; }
    QLabel *statusLabel() const { return status_; }
    QLineEdit *pythonField() const { return python_; }
    QPushButton *goButton() const { return go_; }
    TerminalTab *output() const { return term_; }

    // Escape, the close box and Cancel: stops an install that is under way.
    void reject() override;

private:
    void check();
    void finish(int code);
    void setStatus(const QString &text, bool bad = false);
    void failed(const QString &why);

    PluginStore store_;
    Request request_;
    InterpreterProbe *probe_ = nullptr;
    QString version_;  // of the Python in the field; empty until it answers
    QTimer typing_;
    bool installing_ = false;

    QStackedWidget *stack_ = nullptr;
    QWidget *outputPage_ = nullptr;
    QPointer<TerminalTab> term_;
    QLabel *heading_ = nullptr;
    QLabel *details_ = nullptr;
    QLabel *status_ = nullptr;
    QLineEdit *python_ = nullptr;
    QPushButton *go_ = nullptr;
    QPushButton *cancel_ = nullptr;

    std::function<bool(QString *)> before_;
    std::function<bool(QString *)> commit_;
    std::function<void(TerminalTab *)> style_;
};
