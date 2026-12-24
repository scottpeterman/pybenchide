// src/projectsetup.h
//
// What File > New Project and Create venv do, apart from their dialog:
// make the folder, write main.py and a Python .gitignore, run git init, write
// project.json, and work out the setup steps (python -m venv, pip install, or
// uv's equivalents). The steps run in a terminal tab (MainWindow), through
// a small Python runner rather than a shell, so nothing is quoted for sh or
// cmd.exe: each step is an argv, run in turn, stopping at the first failure.
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace projectsetup {

struct Options {
    QString folder;           // the project root, absolute
    QString baseInterpreter;  // as picked or typed; empty means defaultPython()
    bool createVenv = true;   // false: use baseInterpreter as it is
    QString venvName = QStringLiteral("venv");
    bool installRequirements = true;  // requirements.txt, when the folder has one
    bool installProject = false;      // pip install -e ., when it has pyproject.toml
    bool useUv = false;               // uv venv / uv pip install, when uv is on PATH
    bool gitInit = false;
    bool mainPy = false;
};

// "python3", or "python" on Windows: what an empty interpreter field runs.
QString defaultPython();
// An executable on PATH, or empty.
QString findOnPath(const QString &name);

// The interpreter inside a venv folder: venv/bin/python, venv\Scripts\python.exe.
QString venvPython(const QString &folder, const QString &venvName);
// A name for a venv folder: letters, digits, . _ -; not . or ..
bool isValidVenvName(const QString &name);
// A project folder name: not empty, no path separators.
bool isValidProjectName(const QString &name);

// The folder, main.py (kept if there is one), and with gitInit a .gitignore
// (added to, never replaced) and git init (skipped in a folder that has
// .git). False with *error on the first thing that fails.
bool createSkeleton(const Options &o, QString *error);
// The lines New Project's .gitignore has. Public for the tests.
QStringList gitignoreLines(const QString &venvName);

// project.json: the interpreter as it is when no venv is made (a venv is
// found by name, so none is written), and main.py as the first run
// configuration and the selected one.
bool writeProject(const Options &o, QString *error);

// The steps, in order. hasRequirements and hasPyproject say what the folder
// holds when they run.
QVector<QStringList> setupSteps(const Options &o, bool hasRequirements, bool hasPyproject);

// The runner the terminal tab starts: `python <runnerPath>` with the steps in
// PYBENCHIDE_SETUP_STEPS as a JSON array of argv arrays. Prints each command
// before running it and "[pybenchide] setup done" at the end, or the failing
// step's exit code, which is also its own. PYBENCHIDE_SETUP_EXTRA, if set, is
// more steps, run after those: one that fails is said to have, and ends the
// runner with kExtraFailed, so what was set up before it still counts.
constexpr int kExtraFailed = 90;  // not one of pip's
QString runnerScript();
// Writes the runner to the temporary folder and returns its path; empty,
// with *error set, if it cannot.
QString writeRunner(QString *error);
QString stepsJson(const QVector<QStringList> &steps);

}  // namespace projectsetup
