// src/runconfigdialog.h
//
// Run > Edit Configurations, after PyCharm's: the project's run
// configurations on the left, the selected one's fields on the right. Works on
// a copy; nothing reaches the project until OK.
//
// Paths are shown relative to the project root when they are inside it, and
// stored absolute. A blank Working directory is the project root, a blank
// Interpreter the project's.
//
// Run is Script (a .py file) or Module (python -m, PyCharm's "Module name"):
// a dotted name, "sc2" or "sc2.tools.probe", with the working directory first
// on sys.path, so a package in the project root imports as it does from a
// shell there. Switching a package's __main__.py to Module fills in its name.
//
// Attach to a running program is for one started with python -m debugpy
// --listen, here, in a container or on another machine. The local folder and
// the remote one are the same files in two places.
//
// Environment: one KEY=VALUE per line, and an env file (a .env, read at every
// start). Typed ones win over the file's. A secret belongs in the file, kept
// out of git; typed values are saved in .pybenchide/project.json.
#pragma once

#include <QDialog>
#include <QVector>

#include "project.h"

class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QWidget;

class RunConfigDialog : public QDialog {
    Q_OBJECT

public:
    // `newScript`: what + fills in as the script (the current tab), if any.
    RunConfigDialog(const Project &project, const QString &newScript, QWidget *parent = nullptr);

    QVector<Project::RunConfig> configs() const { return configs_; }
    // The configuration selected when OK was pressed; empty if there is none.
    QString selectedName() const;

    // For tests and the window: select by name.
    void select(const QString &name);
    QListWidget *list() const { return list_; }
    QLineEdit *nameField() const { return name_; }
    QLineEdit *scriptField() const { return script_; }
    // Script or Module: what the selected configuration runs.
    QComboBox *kindBox() const { return kind_; }
    QLineEdit *moduleField() const { return module_; }
    QLineEdit *addressField() const { return address_; }
    QLineEdit *remoteField() const { return remote_; }
    QLineEdit *argsField() const { return args_; }
    QLineEdit *cwdField() const { return cwd_; }
    QLineEdit *interpreterField() const { return interp_; }
    QPlainTextEdit *envField() const { return env_; }
    QLineEdit *envFileField() const { return envFile_; }
    QLabel *errorLabel() const { return error_; }
    void addConfig();
    void copyConfig();
    void removeConfig();
    // OK: false (and the reason in errorLabel) if a name is blank or taken
    // twice, or a configuration has no script.
    bool validate();

private:
    void load(int row);
    void store();
    QString shown(const QString &absolute) const;
    QString stored(const QString &typed) const;
    void browseScript();
    void browseCwd();
    void browseEnvFile();
    void updateEnabled();
    enum Kind { Script, Module, Attach };  // kind_'s rows
    void showKind(int kind);

    const Project &project_;
    QString newScript_;
    QVector<Project::RunConfig> configs_;
    int row_ = -1;  // the configuration the fields show
    bool loading_ = false;

    QListWidget *list_ = nullptr;
    QPushButton *copyBtn_ = nullptr;
    QPushButton *removeBtn_ = nullptr;
    QWidget *form_ = nullptr;
    QLineEdit *name_ = nullptr;
    QPlainTextEdit *env_ = nullptr;
    QLineEdit *envFile_ = nullptr;
    QComboBox *kind_ = nullptr;
    QLineEdit *script_ = nullptr;
    QWidget *scriptRow_ = nullptr;
    QLineEdit *module_ = nullptr;
    QLineEdit *address_ = nullptr;
    QLineEdit *remote_ = nullptr;
    QLabel *attachNote_ = nullptr;
    QWidget *cwdRow_ = nullptr;
    QWidget *interpRow_ = nullptr;
    QWidget *envFileRow_ = nullptr;
    QLineEdit *args_ = nullptr;
    QLineEdit *cwd_ = nullptr;
    QLineEdit *interp_ = nullptr;
    QLabel *error_ = nullptr;
    QDialogButtonBox *buttons_ = nullptr;
};
