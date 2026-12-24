// src/pluginsetupdialog.cpp
#include "pluginsetupdialog.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QVersionNumber>

#include "interpreterpicker.h"
#include "messagecolors.h"
#include "projectsetup.h"
#include "terminaltab.h"

namespace {

// All of it is somebody else's text.
QLabel *plain(const QString &text, const char *name, QWidget *parent) {
    auto *l = new QLabel(parent);
    l->setObjectName(QString::fromLatin1(name));
    l->setTextFormat(Qt::PlainText);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->setWordWrap(true);
    l->setText(text);
    return l;
}

}  // namespace

PluginSetupDialog::PluginSetupDialog(const PluginStore &store, const Request &request,
                                     QWidget *parent)
    : QDialog(parent), store_(store), request_(request) {
    setObjectName("pluginSetupDialog");
    const PluginManifest &m = request_.plugin;
    QString title, does, verb;
    switch (request_.kind) {
    case Request::Link:
        verb = tr("&Link");
        title = tr("Link Plugin");
        does = tr("Link %1 %2").arg(m.name, m.version);
        break;
    case Request::Packages:
        verb = tr("&Install");
        title = tr("Plugin Packages");
        does = tr("Install the packages of %1 %2").arg(m.name, m.version);
        break;
    case Request::Add: {
        title = tr("Add Plugin");
        const int order = QVersionNumber::compare(QVersionNumber::fromString(m.version),
                                                  QVersionNumber::fromString(request_.oldVersion));
        if (request_.oldVersion.isEmpty()) {
            verb = tr("&Add");
            does = tr("Add %1 %2").arg(m.name, m.version);
        } else if (m.version == request_.oldVersion) {
            verb = tr("&Replace");
            does = tr("Replace %1 %2 with this copy").arg(m.name, m.version);
        } else {
            verb = tr("&Replace");
            does = (order < 0 ? tr("Replace %1 %2 with the older %3")
                              : tr("Update %1 from %2 to %3"))
                       .arg(m.name, request_.oldVersion, m.version);
            if (order >= 0) verb = tr("&Update");
        }
        break;
    }
    }
    setWindowTitle(title);

    auto *outer = new QVBoxLayout(this);
    heading_ = plain(does, "pluginSetupHeading", this);
    QFont f = heading_->font();
    f.setBold(true);
    heading_->setFont(f);
    outer->addWidget(heading_);

    stack_ = new QStackedWidget(this);
    outer->addWidget(stack_, 1);
    auto *page = new QWidget(stack_);
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(0, 0, 0, 0);
    QStringList text;
    if (!m.description.isEmpty()) text << m.description;
    if (!m.homepage.isEmpty()) text << m.homepage;
    if (!request_.note.isEmpty()) text << request_.note;
    if (request_.kind != Request::Packages)
        text << tr("A plugin is a program. It can do anything you can: read and change your files, "
                   "and use the network. %1 only what you wrote or trust.")
                    .arg(request_.kind == Request::Link ? tr("Link") : tr("Add"));
    if (request_.install)
        text << tr("These packages will be installed for it, in an environment of its own:\n%1")
                    .arg(QStringLiteral("    ") + m.requires_.join(QStringLiteral("\n    ")));
    details_ = plain(text.join(QStringLiteral("\n\n")), "pluginSetupDetails", page);
    col->addWidget(details_);
    if (request_.install) {
        auto *row = new QHBoxLayout;
        auto *label = new QLabel(m.python.isEmpty() ? tr("&Python:")
                                                    : tr("&Python (%1):").arg(m.python),
                                 page);
        python_ = new QLineEdit(QDir::toNativeSeparators(request_.python), page);
        python_->setObjectName("pluginSetupPython");
        label->setBuddy(python_);
        row->addWidget(label);
        row->addWidget(python_, 1);
        row->addWidget(new InterpreterPicker(python_, [] { return QString(); }, page));
        auto *browse = new QPushButton(tr("&Browse..."), page);
        browse->setAutoDefault(false);
        row->addWidget(browse);
        col->addLayout(row);
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString p = QFileDialog::getOpenFileName(
                this, tr("Python Interpreter"), QDir::homePath(), QString(), nullptr,
                QFileDialog::DontResolveSymlinks);
            if (!p.isEmpty()) python_->setText(QDir::toNativeSeparators(p));
        });
        probe_ = new InterpreterProbe(this);
        connect(probe_, &InterpreterProbe::finished, this, [this](const InterpreterProbe::Info &i) {
            if (installing_) return;
            version_ = i.ok ? i.version : QString();
            const bool allowed = i.ok && request_.plugin.allowsPython(version_);
            go_->setEnabled(allowed);
            if (allowed)
                setStatus(tr("Python %1. Installs in %2.")
                              .arg(version_, QDir::toNativeSeparators(
                                                 store_.venvDir(request_.plugin.id))));
            else
                setStatus(i.ok ? tr("%1 needs Python %2, and this is %3.")
                                     .arg(request_.plugin.name, request_.plugin.python, version_)
                               : tr("That Python did not answer: %1").arg(i.error),
                          true);
        });
        typing_.setSingleShot(true);
        typing_.setInterval(300);
        connect(&typing_, &QTimer::timeout, this, &PluginSetupDialog::check);
        connect(python_, &QLineEdit::textChanged, this, [this] {
            probe_->cancel();
            go_->setEnabled(false);
            typing_.start();
        });
    }
    col->addStretch(1);
    stack_->addWidget(page);
    outputPage_ = new QWidget(stack_);
    (new QVBoxLayout(outputPage_))->setContentsMargins(0, 0, 0, 0);
    stack_->addWidget(outputPage_);

    status_ = plain(QString(), "pluginSetupStatus", this);
    outer->addWidget(status_);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    cancel_ = new QPushButton(tr("Cancel"), this);
    go_ = new QPushButton(verb, this);
    go_->setObjectName("pluginSetupGo");
    // Enter must not be the yes to running a stranger's program.
    if (request_.kind == Request::Packages) {
        go_->setDefault(true);
        cancel_->setAutoDefault(false);
    } else {
        cancel_->setDefault(true);
        go_->setAutoDefault(false);
    }
    buttons->addWidget(cancel_);
    buttons->addWidget(go_);
    outer->addLayout(buttons);
    connect(cancel_, &QPushButton::clicked, this, &PluginSetupDialog::reject);
    connect(go_, &QPushButton::clicked, this, &PluginSetupDialog::go);

    QSize size(660, request_.install ? 420 : 260);
    if (const QScreen *s = QGuiApplication::primaryScreen())
        size = size.boundedTo(s->availableSize() - QSize(40, 60));
    resize(size);
    if (request_.install)
        check();
    else
        setStatus(QString());
}

PluginSetupDialog::~PluginSetupDialog() {
    // The app is quitting: the terminal's destructor would call back in here.
    if (!term_) return;
    term_->disconnect(this);
    if (installing_) {
        delete term_;
        store_.abandonVenv(request_.plugin.id);
    }
}

void PluginSetupDialog::setStatus(const QString &text, bool bad) {
    status_->setText(text);
    status_->setStyleSheet(bad ? messagecolors::errorStyle(palette()) : QString());
    status_->setVisible(!text.isEmpty());
}

void PluginSetupDialog::check() {
    go_->setEnabled(false);
    version_.clear();
    const QString p = QDir::fromNativeSeparators(python_->text().trimmed());
    if (p.isEmpty()) {
        setStatus(tr("Pick a Python to install them with."), true);
        return;
    }
    setStatus(tr("Asking that Python its version..."));
    probe_->probe(p);
}

void PluginSetupDialog::failed(const QString &why) {
    setStatus(why, true);
    go_->setEnabled(true);
    if (stack_->currentIndex() != 0) {
        go_->setText(tr("&Try Again"));
        cancel_->setText(tr("Close"));
    }
}

void PluginSetupDialog::go() {
    if (installing_ || !go_->isEnabled()) return;
    QString err;
    if (before_ && !before_(&err)) {
        setStatus(err, true);
        return;
    }
    if (!request_.install) {
        if (commit_ && !commit_(&err))
            failed(err);
        else
            accept();
        return;
    }
    const QString id = request_.plugin.id;
    const QString python = probe_->last().resolved;  // the one that answered
    const QString runner = projectsetup::writeRunner(&err);
    if (runner.isEmpty() || !store_.beginVenv(id, &err)) {
        failed(err);
        return;
    }
    delete term_;
    term_ = new TerminalTab(outputPage_);
    if (style_) style_(term_);
    outputPage_->layout()->addWidget(term_);
    stack_->setCurrentWidget(outputPage_);
    installing_ = true;
    go_->setEnabled(false);
    cancel_->setText(tr("Cancel"));
    setStatus(tr("Installing..."));
    connect(term_, &TerminalTab::finished, this, &PluginSetupDialog::finish, Qt::QueuedConnection);
    const QStringList env{QStringLiteral("PYBENCHIDE_SETUP_STEPS=") +
                              projectsetup::stepsJson(store_.steps(request_.plugin, python)),
                          QStringLiteral("PYTHONUNBUFFERED=1"),
                          QStringLiteral("PIP_DISABLE_PIP_VERSION_CHECK=1")};
    if (!term_->start(python, {runner}, env, QFileInfo(store_.venvDir(id)).absolutePath(), &err)) {
        installing_ = false;
        store_.abandonVenv(id);
        failed(tr("Cannot start %1: %2").arg(QDir::toNativeSeparators(python), err));
    }
}

void PluginSetupDialog::finish(int code) {
    if (!installing_) return;
    installing_ = false;
    QString err;
    if (code != 0) {
        store_.abandonVenv(request_.plugin.id);
        failed(tr("The packages did not install (exit code %1). The output above says why. "
                  "Nothing was changed.")
                   .arg(code));
        return;
    }
    // The plugin before the record: a new plugin with its venv not recorded
    // asks again, an old one with the new one's packages would just run.
    if ((commit_ && !commit_(&err)) || !store_.finishVenv(request_.plugin, version_, &err)) {
        store_.abandonVenv(request_.plugin.id);
        failed(err);
        return;
    }
    accept();
}

void PluginSetupDialog::reject() {
    if (installing_) {
        installing_ = false;
        if (term_) {
            term_->disconnect(this);
            delete term_;  // ends pip, and with it its hold on the files
        }
        store_.abandonVenv(request_.plugin.id);
        stack_->setCurrentIndex(0);
        go_->setEnabled(true);
        setStatus(tr("Stopped. Nothing was changed."));
        return;
    }
    QDialog::reject();
}
