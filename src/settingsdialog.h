// src/settingsdialog.h
//
// File > Settings (Cmd+, on a Mac, Ctrl+Alt+S elsewhere, PyCharm's keys): a
// tabbed dialog over the settings a person edits.
//
//   Global    settings.json -- the tools interpreter, fonts, the splash --
//             with View > Appearance and the interpreter used without a
//             project (both in QSettings, as before)
//   File Types   settings.json's fileAssociations and syntaxAssociations
//             (src/filetypespage.*)
//   Project   .pybenchide/project.json -- the project's interpreter and its
//             exclusions; with no project open, says how to get one
//
// Each interpreter field has Browse and a line under it saying what that
// interpreter is: its Python version, and whether debugpy and
// jedi-language-server are installed under it where that matters (always for
// the tools interpreter; for the others only when no tools interpreter is
// set, since then they run both). The check runs in the background as the
// field changes.
//
// The dialog edits copies. Apply and OK hand them to the window, which writes
// the files and applies them; settings.json stays the source of truth, and
// View > Open Settings File the way to anything the dialog does not cover.
// More tabs and fields can be added without changing that shape.
#pragma once

#include <QDialog>
#include <QMap>
#include <QStringList>
#include <functional>

#include "appearance.h"
#include "appsettings.h"
#include "interpreterprobe.h"

class FileTypesPage;
class QComboBox;
class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    struct Global {
        AppSettings::Values values;
        appearance::Mode appearance = appearance::Mode::System;
        QString noProjectPython;  // the Python box without a project
        QString settingsPath;
        QStringList languages;    // the grammar's, for File Types
        QMap<QString, QString> plugins;  // id -> name, of those that open files
        QString defaultPython;    // what an empty box runs: python3
    };
    struct ProjectPart {
        bool open = false;
        QString name;
        QString root;
        QString projectFile;
        QString interpreter;  // as typed in project.json
        QString detected;     // .venv/ or venv/ in the root, or empty
        QStringList exclude;
    };

    enum Tab { GlobalTab = 0, ProjectTab = 1, FileTypesTab = 2 };

    SettingsDialog(const Global &g, const ProjectPart &p, QWidget *parent = nullptr);

    Global global() const;
    ProjectPart project() const;

    // Apply and OK call this; OK closes only when it returns true. A false
    // return puts `error` under the tabs.
    void setApplyHandler(std::function<bool(QString *error)> f) { apply_ = std::move(f); }
    // Browse calls this with a title and a starting folder, and takes the
    // path it returns (empty: cancelled). A file dialog by default; tests
    // replace it.
    void setBrowseHandler(std::function<QString(const QString &title, const QString &start)> f) {
        browse_ = std::move(f);
    }

    bool apply();

    QTabWidget *tabs() const { return tabs_; }
    FileTypesPage *fileTypesPage() const { return fileTypes_; }
    QLineEdit *toolsField() const { return tools_; }
    QLineEdit *noProjectField() const { return noProject_; }
    QLineEdit *projectField() const { return projectPy_; }
    QPushButton *toolsBrowse() const { return toolsBrowse_; }
    QPushButton *projectBrowse() const { return projectBrowse_; }
    QLabel *toolsStatus() const { return toolsStatus_; }
    QLabel *noProjectStatus() const { return noProjectStatus_; }
    QLabel *projectStatus() const { return projectStatus_; }
    QPlainTextEdit *excludeEdit() const { return exclude_; }
    QLabel *errorLabel() const { return error_; }
    // Any interpreter check still running.
    bool isChecking() const;

signals:
    // "Open settings.json": the window opens it in a tab; the dialog closes.
    void openSettingsFileRequested();

private:
    QWidget *buildGlobal(const Global &g);
    QWidget *buildProject(const ProjectPart &p);
    void fontRow(QWidget *parent, const AppSettings::FontSpec &spec, QComboBox **family,
                 QDoubleSpinBox **size);
    void browseInto(QLineEdit *field, const QString &title, const QString &fallbackDir);
    void checkAll();
    void check(InterpreterProbe *probe, QLineEdit *field, QLabel *status, bool isTools);
    bool toolsSet() const;

    Global initialGlobal_;
    ProjectPart initialProject_;
    std::function<bool(QString *)> apply_;
    std::function<QString(const QString &, const QString &)> browse_;

    QTabWidget *tabs_ = nullptr;
    QLabel *error_ = nullptr;
    FileTypesPage *fileTypes_ = nullptr;

    QLineEdit *tools_ = nullptr;
    QPushButton *toolsBrowse_ = nullptr;
    QLabel *toolsStatus_ = nullptr;
    InterpreterProbe *toolsProbe_ = nullptr;
    QLineEdit *noProject_ = nullptr;
    QLabel *noProjectStatus_ = nullptr;
    InterpreterProbe *noProjectProbe_ = nullptr;
    QComboBox *appearance_ = nullptr;
    QComboBox *uiFamily_ = nullptr;
    QDoubleSpinBox *uiSize_ = nullptr;
    QComboBox *editorFamily_ = nullptr;
    QDoubleSpinBox *editorSize_ = nullptr;
    QComboBox *termFamily_ = nullptr;
    QDoubleSpinBox *termSize_ = nullptr;
    QCheckBox *splash_ = nullptr;

    QLineEdit *projectPy_ = nullptr;
    QPushButton *projectBrowse_ = nullptr;
    QLabel *projectStatus_ = nullptr;
    InterpreterProbe *projectProbe_ = nullptr;
    QPlainTextEdit *exclude_ = nullptr;
};
