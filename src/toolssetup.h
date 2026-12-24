// src/toolssetup.h
//
// What Help > Set Up Python Tools does, apart from its dialog: which Pythons
// the tools can run on, where their venv goes, and the steps that make it.
// The steps run through projectsetup's runner, like New Project's.
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace toolssetup {

// A Python for the tools venv. debugpy, jedi and jedi-language-server need
// 3.10; 3.11 to 3.13 are what pybenchide has been run with. Raise these when
// the tests have run on a newer one.
enum class Tier {
    Unknown,   // no version: it did not answer, or has not yet
    TooOld,    // listed with the reason, not selectable
    Untested,  // selectable, with a note
    Tested,
};
Tier tierFor(const QString &version);
// What the list says beside it; empty for Tested.
QString tierNote(Tier tier, const QString &version);
// The one to select first: the newest Tested, else the newest Untested that
// is newer, else any Untested. -1 for none. Equal versions keep their order.
int preferred(const QVector<QString> &versions);

// The tools venv: "tools" beside settings.json (~/.pybenchide/tools).
QString venvDir(const QString &settingsPath);
// `path` as tools.python has it: with ~/ when it is in the home folder.
QString homeRelative(const QString &path);

// Make the venv, install debugpy, jedi-language-server and ruff, import them. An
// existing venv there is emptied first (--clear); a folder that is not a
// venv is never emptied.
QVector<QStringList> steps(const QString &python, const QString &venvDir);

// Packages plugins need, put in the same venv after the tools: a linked plugin
// without a venv of its own runs there. `requires_` are plugin.json's; empty
// gives no steps.
QVector<QStringList> pluginSteps(const QString &venvDir, const QStringList &requires_);
// What the SSH plugin requires, from the plugin.json compiled in, so that the
// first run can offer it before any plugin is linked.
QStringList sshPluginRequires();
// "paramiko, cryptography, PyYAML" from pip's requirements, for a label.
QString packageNames(const QStringList &requires_);

}  // namespace toolssetup
