// src/interpreterprobe.h
//
// Asks an interpreter what it is, without blocking the window: its version,
// and whether debugpy, jedi-language-server and ruff import under it. The Settings
// dialog shows the answer beside each interpreter field; Phase 11's picker
// can list candidates with it.
//
// One question at a time: asking again cancels the one in flight, so typing
// into a field and browsing to a file never leave an old answer behind.
#pragma once

#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>

class InterpreterProbe : public QObject {
    Q_OBJECT

public:
    struct Info {
        QString asked;     // the path or name as given
        QString resolved;  // what ran: a bare name looked up as runs look it up
        bool ok = false;   // it ran and answered
        QString version;   // "3.13.1"
        QString executable;  // sys.executable
        bool debugpy = false;
        bool jediLanguageServer = false;
        bool ruff = false;
        QString error;     // why not, when !ok
    };

    explicit InterpreterProbe(QObject *parent = nullptr);
    ~InterpreterProbe() override;

    // Starts asking `interpreter` (a path, or a name looked up on PATH as a
    // run would). A relative path is taken against `baseDir` when given.
    void probe(const QString &interpreter, const QString &baseDir = QString());
    void cancel();
    bool isRunning() const { return process_.state() != QProcess::NotRunning; }
    const Info &last() const { return last_; }
    void setTimeoutMs(int ms) { timeout_.setInterval(ms); }

    // One line for a label: "Python 3.13.1 · debugpy ✓ · jedi-language-server ✗ · ruff ✓".
    // With `needTools` false only the version is given.
    static QString describe(const Info &info, bool needTools);

signals:
    void finished(const InterpreterProbe::Info &info);

private:
    void done(const Info &info);

    QProcess process_;
    QTimer timeout_;
    Info pending_;
    Info last_;
};
