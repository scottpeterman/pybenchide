// src/project.h
//
// A project is a folder, as in VS Code and PyCharm. Its settings live in
// <root>/.pybenchide/, created the first time the folder is opened:
//
//   project.json     shareable: interpreter, run configurations, script
//                    arguments for Current File, tree exclusions
//   workspace.json   per user: open tabs and carets, watches, expanded folders
//   .gitignore       lists workspace.json, so committing the folder shares
//                    only project.json
//
// Breakpoints are deliberately not saved. They last as long as their tab.
//
// Paths inside the project are stored relative to the root with forward
// slashes; a file outside it (opened with File > Open) keeps its absolute
// path. The root itself is canonical, as DebugSession::normalizePath() makes
// every editor path, so the two compare directly.
//
// A file that exists but does not parse is reported and then left alone:
// save() does not overwrite it, so a hand edit with a stray comma is not
// replaced by defaults.
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

class Project {
public:
    static constexpr const char *kDirName = ".pybenchide";

    // A run configuration, PyCharm's word: which script Start runs, with what.
    // Paths are absolute here and stored relative to the root. An empty cwd
    // is the project root; an empty interpreter is the project's.
    struct RunConfig {
        QString name;
        // A script's path, or with `module` set (below), empty.
        QString script;
        QString args;
        QString cwd;
        QString interpreter;  // as typed, like Project::interpreter
        // A module run as python -m instead of a script: a dotted name, "sc2"
        // or "sc2.tools.probe". Last, so brace-initialized configurations
        // written before it keep their meaning.
        QString module;
        // Environment variables for the script (src/envvars.h): typed ones,
        // "KEY=VALUE" each, and an env file read at every start (absolute
        // here, relative to the root in project.json). Typed ones win.
        QStringList env;
        QString envFile;
        // "host:port" of a debugpy that is listening, to attach to instead of
        // starting anything. `cwd` is then the local folder that is
        // `remoteRoot` over there; empty if the paths are the same.
        QString attach;
        QString remoteRoot;
        bool operator==(const RunConfig &o) const {
            return name == o.name && script == o.script && module == o.module &&
                   args == o.args && cwd == o.cwd && interpreter == o.interpreter &&
                   env == o.env && envFile == o.envFile &&
                   attach == o.attach && remoteRoot == o.remoteRoot;
        }
    };

    // "host:port", "port" (this machine) or "[::1]:port". False if it is none.
    static bool splitAddress(const QString &address, QString *host, int *port);

    struct OpenFile {
        QString path;  // absolute
        int row = 0;
        int column = 0;
        // Rows whose folds are closed, and the file's length at the time. If it
        // is another length now, the rows are not these rows any more.
        QVector<int> folds = {};
        int lines = 0;
        bool operator==(const OpenFile &o) const {
            return path == o.path && row == o.row && column == o.column
                   && folds == o.folds && lines == o.lines;
        }
    };

    // Loads or creates <root>/.pybenchide/. False only when the folder does
    // not exist or the settings folder cannot be created. A settings file that
    // does not parse is not a failure: its fields keep their defaults and
    // warnings() says why.
    bool open(const QString &root, QString *error = nullptr);
    bool save(QString *error = nullptr) const;

    QString root() const { return root_; }
    QString name() const;
    QString settingsDir() const;
    QStringList warnings() const { return warnings_; }

    // project.json
    QString interpreter;  // as typed: empty, a name on PATH, or a path
    QString args;  // Current File's arguments
    QStringList exclude = defaultExcludes();
    QVector<RunConfig> runConfigs;
    QString currentRun;  // a runConfigs name; empty is Current File

    // workspace.json
    QVector<OpenFile> openFiles;
    QString currentFile;    // absolute
    QStringList watches;
    QStringList expanded;   // absolute folder paths

    static QStringList defaultExcludes();

    // A venv in the root: .venv first, then venv. Empty if neither has an
    // interpreter.
    QString detectedPython() const;
    // What a run should use: the interpreter from project.json made absolute
    // against the root when it is a relative path, else the detected venv,
    // else empty (the caller's default).
    QString effectivePython() const;

    // For one run configuration: its own interpreter (resolved as
    // effectivePython() resolves the project's), else the project's.
    QString effectivePython(const RunConfig &c) const;
    QString effectiveCwd(const RunConfig &c) const;

    // -1 if there is none.
    int runIndex(const QString &name) const;
    int runIndexForScript(const QString &absoluteScript) const;
    // `base`, or "base (2)", "base (3)"... whichever is not taken.
    QString uniqueRunName(const QString &base) const;
    // The configuration for `script`, added (named after the file, with
    // `args`) if there is none yet. Its index.
    int ensureRunConfig(const QString &absoluteScript, const QString &args);
    int runIndexForModule(const QString &module) const;
    // The same for a module run, named after the module.
    int ensureModuleRunConfig(const QString &module);
    // The dotted module a package's __main__.py runs as with python -m: the
    // folders from the root down to it, "sc2" for <root>/sc2/__main__.py.
    // Empty for a file that is not a __main__.py inside a folder of the
    // project, or a folder name that is not a Python identifier.
    QString moduleForMain(const QString &absolutePath) const { return moduleFor(root_, absolutePath); }
    static QString moduleFor(const QString &root, const QString &absolutePath);
    // For a file started from the tree, the editor or Current File: a
    // package's __main__.py as its module (run as a plain script its own
    // imports break), anything else as a script.
    int runIndexForFile(const QString &absolutePath) const;
    int ensureRunConfigForFile(const QString &absolutePath, const QString &args);
    // A file or folder moved in the tree: scripts and working folders follow.
    // True if any configuration changed.
    bool renamePath(const QString &from, const QString &to);

    QString relative(const QString &absolute) const;
    QString absolute(const QString &stored) const;
    bool contains(const QString &absolute) const;

private:
    QString resolveInterpreter(const QString &typed) const;
    QString root_;
    QStringList warnings_;
    bool projectReadable_ = true;    // false: project.json exists but is broken
    bool workspaceReadable_ = true;
};
