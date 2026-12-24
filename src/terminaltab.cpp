// src/terminaltab.cpp
#include "terminaltab.h"

#include <QDir>
#include <QFileInfo>
#include <QVBoxLayout>

#include "acedqt/palette.h"
#include "qtpyte/palette.h"
#include "qtpyte/ptysession.h"
#include "qtpyte/terminalwidget.h"
#include "terminalkeys.h"

namespace {

// Single quotes for a POSIX shell: everything literal, and a quote itself
// closed, escaped and reopened.
QString shQuote(const QString &s) {
    QString out = s;
    out.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

}  // namespace

TerminalTab::TerminalTab(QWidget *parent) : QWidget(parent) {
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    term_ = new qtpyte::TerminalWidget(this);
    term_->setObjectName("terminal");
    term_->setScrollbackSize(5000);
    new TerminalKeys(term_);
    l->addWidget(term_);
    setFocusProxy(term_);
}

TerminalTab::~TerminalTab() {
    if (session_) {
        session_->disconnect(this);
        session_->terminate();
    }
}

bool TerminalTab::start(const QString &program, const QStringList &args,
                        const QStringList &env, const QString &cwd, QString *error) {
    if (started_) {
        if (error) *error = tr("already started");
        return false;
    }
    session_ = qtpyte::PtySession::create(this);
    qtpyte::attach(term_, session_);
    connect(session_, &qtpyte::PtySession::finished, this, [this](int code) {
        exited_ = true;
        exitCode_ = code;
        term_->feed(QStringLiteral("\r\n[process exited with code %1]\r\n").arg(code).toUtf8());
        Q_EMIT finished(code);
    });

    QStringList environment = env;
    const QString previous = QDir::currentPath();
    if (!cwd.isEmpty()) {
        if (!QDir::setCurrent(cwd)) {
            if (error) *error = tr("cannot enter %1").arg(QDir::toNativeSeparators(cwd));
            return false;
        }
        // A shell trusts PWD when it names the directory it starts in; the
        // inherited one names the app's, so it is replaced.
        environment.prepend(QStringLiteral("PWD=") + QDir::currentPath());
    }
    const bool ok = session_->start(program, args, environment, term_->columns(),
                                    term_->terminalRows());
    if (!cwd.isEmpty()) QDir::setCurrent(previous);
    if (!ok) {
        if (error) *error = session_->error();
        return false;
    }
    started_ = true;
    cwd_ = cwd.isEmpty() ? previous : cwd;
    return true;
}

void TerminalTab::send(const QByteArray &data) {
    if (session_) session_->write(data);
}

void TerminalTab::terminate() {
    if (session_) session_->terminate();
}

bool TerminalTab::running() const { return session_ && started_ && !exited_; }

void TerminalTab::setColors(const acedqt::Palette &p, bool dark) { applyColors(term_, p, dark); }

void TerminalTab::applyColors(qtpyte::TerminalWidget *term, const acedqt::Palette &p, bool dark) {
    qtpyte::Palette tp;
    tp.set_foreground(p.foreground());
    tp.set_background(p.background());
    tp.set_cursor(p.cursorColor());
    if (!dark) {
        tp.set_ansi(3, QColor(0x9a, 0x6a, 0x00));   // yellow
        tp.set_ansi(7, QColor(0x5c, 0x5c, 0x5c));   // white
        tp.set_ansi(11, QColor(0xa8, 0x7b, 0x00));  // bright yellow
        tp.set_ansi(15, QColor(0x2e, 0x2e, 0x2e));  // bright white
    }
    term->setTerminalPalette(tp);
}

void TerminalTab::setTerminalFont(const QFont &font) { term_->setTerminalFont(font); }

QString TerminalTab::text() const { return term_->sessionText(); }

void TerminalTab::defaultShell(QString *program, QStringList *args) {
    args->clear();
#ifdef Q_OS_WIN
    const QString comspec = qEnvironmentVariable("ComSpec");
    *program = comspec.isEmpty() ? QStringLiteral("cmd.exe") : comspec;
#else
    const QString shell = qEnvironmentVariable("SHELL");
    *program = shell.isEmpty() ? QStringLiteral("/bin/sh") : shell;
#ifdef Q_OS_MACOS
    *args << QStringLiteral("-l");
#endif
#endif
}

QString TerminalTab::venvForPython(const QString &python) {
    if (python.isEmpty()) return QString();
    // bin/python (POSIX) or Scripts\python.exe (Windows): the venv is the
    // folder above, and pyvenv.cfg is what makes it one.
    const QDir binDir = QFileInfo(python).absoluteDir();
    QDir venv = binDir;
    if (!venv.cdUp()) return QString();
    if (!QFileInfo(venv.filePath(QStringLiteral("pyvenv.cfg"))).isFile()) return QString();
    return venv.absolutePath();
}

QString TerminalTab::activationCommand(const QString &shell, const QString &venv) {
    if (venv.isEmpty()) return QString();
    const QString name = QFileInfo(shell).completeBaseName().toLower();
    const QString native = QDir::toNativeSeparators(venv);
    if (name == QLatin1String("cmd"))
        return QStringLiteral("\"%1\\Scripts\\activate.bat\"").arg(native);
    if (name == QLatin1String("powershell") || name == QLatin1String("pwsh"))
        return QStringLiteral("& '%1\\Scripts\\Activate.ps1'")
            .arg(QString(native).replace(QLatin1Char('\''), QStringLiteral("''")));
    if (name == QLatin1String("fish"))
        return QStringLiteral("source ") + shQuote(venv + QStringLiteral("/bin/activate.fish"));
    if (name == QLatin1String("csh") || name == QLatin1String("tcsh"))
        return QStringLiteral("source ") + shQuote(venv + QStringLiteral("/bin/activate.csh"));
    if (name == QLatin1String("nu") || name == QLatin1String("xonsh")) return QString();
    // sh, bash, zsh, dash, ksh: "." rather than "source", which dash lacks.
    return QStringLiteral(". ") + shQuote(venv + QStringLiteral("/bin/activate"));
}
