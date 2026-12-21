// src/newprojectdialog.h
//
// File > New Project, and Create venv for a project already open (the bar
// that offers it, or Project > Create venv). One dialog in two modes: Create
// venv hides the location, name, git and main.py, and "use the interpreter
// as it is".
//
//   Location   parent folder, Browse; the name makes the project folder
//   Interpreter  base interpreter with the picker, and what it is
//   (•) a new venv in the project, named venv   ( ) this interpreter as it is
//   [ ] uv instead of venv and pip (when uv is on PATH)
//   [x] install requirements.txt   [ ] install the project (pip install -e .)
//   [x] git init with a Python .gitignore   [x] main.py and its run configuration
#pragma once

#include <QDialog>

#include "projectsetup.h"

class InterpreterProbe;
class InterpreterPicker;
class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;

class NewProjectDialog : public QDialog {
    Q_OBJECT

public:
    enum class Mode { NewProject, CreateVenv };

    // CreateVenv: `folder` is the open project's root. NewProject: `folder`
    // is the parent folder to start in.
    NewProjectDialog(Mode mode, const QString &folder, QWidget *parent = nullptr);
    ~NewProjectDialog() override;

    Mode mode() const { return mode_; }
    projectsetup::Options options() const;
    // The project folder as the fields say now.
    QString projectFolder() const;

    QLineEdit *locationEdit() const { return location_; }
    QLineEdit *nameEdit() const { return name_; }
    QLineEdit *interpreterEdit() const { return interp_; }
    InterpreterPicker *picker() const { return picker_; }
    QRadioButton *newVenvRadio() const { return newVenv_; }
    QRadioButton *asIsRadio() const { return asIs_; }
    QLineEdit *venvNameEdit() const { return venvName_; }
    QCheckBox *uvBox() const { return uv_; }
    QCheckBox *requirementsBox() const { return reqs_; }
    QCheckBox *installProjectBox() const { return proj_; }
    QCheckBox *gitBox() const { return git_; }
    QCheckBox *mainBox() const { return main_; }
    QPushButton *createButton() const { return ok_; }
    QLabel *folderNote() const { return note_; }
    QLabel *errorLabel() const { return error_; }

private:
    void update();

    Mode mode_;
    QLineEdit *location_ = nullptr;
    QLineEdit *name_ = nullptr;
    QLineEdit *interp_ = nullptr;
    InterpreterPicker *picker_ = nullptr;
    QLabel *interpInfo_ = nullptr;
    InterpreterProbe *probe_ = nullptr;
    QRadioButton *newVenv_ = nullptr;
    QRadioButton *asIs_ = nullptr;
    QLineEdit *venvName_ = nullptr;
    QCheckBox *uv_ = nullptr;
    QCheckBox *reqs_ = nullptr;
    QCheckBox *proj_ = nullptr;
    QCheckBox *git_ = nullptr;
    QCheckBox *main_ = nullptr;
    QLabel *note_ = nullptr;
    QLabel *error_ = nullptr;
    QPushButton *ok_ = nullptr;
    QString venvRoot_;  // CreateVenv: the project root
};
