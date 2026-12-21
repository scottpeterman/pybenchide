// src/interpreterfinder.h
//
// Finds the Python interpreters on this machine for the interpreter picker
// (Phase 11): on PATH, pyenv's versions, Homebrew, python.org's framework
// builds, uv's managed Pythons, conda installs and their envs, and venvs in
// and beside the project. Each candidate is asked its version and
// sys.executable, a few at a time, off the GUI thread (QProcess), so a slow
// or broken one times out without holding up the rest.
//
// A path that resolves to a file already listed is dropped (python3 and
// python3.12 in /usr/bin are often one file), except for venvs: a venv's
// python is a link to its base, and is still its own interpreter.
#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QProcess;

class InterpreterFinder : public QObject {
    Q_OBJECT

public:
    struct Candidate {
        QString path;        // as found; what goes in an interpreter field
        QString kind;        // "PATH", "pyenv", "Homebrew", "python.org", "uv", "conda", "venv"
        QString version;     // "3.12.3"; empty until probed, or when it failed
        QString executable;  // its sys.executable
        bool probed = false;
        bool ok = false;
    };

    // Where to look. defaultRoots() is this machine; tests point it elsewhere.
    struct Roots {
        QString home;
        QStringList pathDirs;  // PATH, split
        QStringList extraDirs;  // more folders to look in for python3*, kind "PATH"
    };
    static Roots defaultRoots();

    explicit InterpreterFinder(QObject *parent = nullptr);
    ~InterpreterFinder() override;

    // The candidates, unprobed, in the order they will be listed. `projectRoot`
    // adds venvs in it and beside it; may be empty.
    static QVector<Candidate> candidates(const Roots &roots, const QString &projectRoot);

    // Finds and probes. Emits updated() as each answer comes in, then
    // finished(). A scan already running is restarted.
    void scan(const QString &projectRoot, const Roots &roots = defaultRoots());
    bool isScanning() const { return scanning_; }
    // Every candidate found by the last scan, probed or not. Ones that
    // failed to answer stay listed, without a version.
    const QVector<Candidate> &results() const { return results_; }
    void setTimeoutMs(int ms) { timeoutMs_ = ms; }

    // One line for a menu: "3.12.3   /usr/bin/python3.12   (PATH)".
    static QString label(const Candidate &c);

Q_SIGNALS:
    void updated();
    void finished();

private:
    void startNext();
    void onDone(int index, QProcess *p, bool timedOut);

    QVector<Candidate> results_;
    int next_ = 0;
    int running_ = 0;
    int timeoutMs_ = 6000;
    int generation_ = 0;
    bool scanning_ = false;
};
