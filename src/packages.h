// src/packages.h
//
// What is installed for an interpreter, and the commands that change it. The
// view is src/packagesview.*, and the commands run in the Setup tab.
//
// The list comes from the interpreter itself (importlib.metadata), not from
// `pip list`: a venv that uv made has no pip, it is quicker, and it says what
// needs what.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace packages {

struct Package {
    QString name;
    QString version;
    QString summary;
    QString editable;      // the folder, of one installed with -e
    QStringList neededBy;  // the installed ones that require it, not as an extra
};

struct Listing {
    QString error;  // why there is none, or empty
    QString version;     // the Python's
    QString executable;
    bool environment = false;  // a venv or a conda one, not a Python itself
    bool managed = false;      // the system's: pip refuses to change it
    bool hasPip = false;
    QVector<Package> all;      // by name
    const Package *find(const QString &name) const;
};

// Prints a Listing as JSON. For Python 3.8 and up.
QString listScript();
Listing parseListing(const QByteArray &output);

// pip where the interpreter has it, else uv from PATH, else neither.
struct Tool {
    enum Kind { None, Pip, Uv } kind = None;
    QString python;
    QString uv;
};
Tool toolFor(const Listing &listing, const QString &python, const QString &uv);

QStringList outdatedCommand(const Tool &tool);
// name -> the latest version, by normalized().
QHash<QString, QString> parseOutdated(const QByteArray &json, bool *ok = nullptr);

// What was typed to be installed, as arguments: names and requirements, with
// quotes as in run parameters. A pasted "pip install" in front is dropped.
QStringList installArguments(const QString &typed);
QStringList installCommand(const Tool &tool, const QStringList &what, bool upgrade = false);
QStringList uninstallCommand(const Tool &tool, const QStringList &names);

// As PyPI compares names: Ruamel.Yaml and ruamel-yaml are one.
QString normalized(const QString &name);

}  // namespace packages
