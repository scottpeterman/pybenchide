// src/envvars.h
//
// The environment a run configuration adds to its script: variables typed in
// Run > Edit Configurations, and an env file read when the run starts.
//
// Precedence, lowest first, as VS Code's launch.json has it:
//
//   pybenchide's environment (the desktop's, or the shell's that started it)
//   the env file
//   the variables typed in the configuration
//
// so a value typed in the dialog wins over the same name in the file. Applied
// the same way to Run, Debug, and either one in a terminal tab.
//
// The env file is the dotenv format most Python projects already keep beside
// their code (python-dotenv, Docker's --env-file, VS Code's envFile):
//
//   # comment
//   KEY=value
//   export KEY=value          "export " is accepted and ignored
//   KEY="value with spaces"   double quotes: \n \t \" \\ are unescaped
//   KEY='raw $value'          single quotes: taken as written
//   KEY=value # comment       an unquoted value ends at " #"
//   KEY=                      set, and empty
//
// Not supported, and said so here rather than guessed at: ${VAR} expansion
// and values spanning several lines. A line that is not KEY=VALUE is
// reported with its line number and skipped; the rest of the file applies.
//
// Values are never written to the Output panel. The start of a run names the
// variables it set and where each came from, so a missing or misspelt one is
// visible without a secret appearing on screen.
#pragma once

#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

namespace envvars {

using Vars = QList<QPair<QString, QString>>;  // in file order; a later duplicate wins

struct Parsed {
    Vars vars;
    QStringList warnings;  // "line 4: not KEY=VALUE"
};

// A name a shell would take: letters, digits and _, not starting with a digit.
bool isValidName(const QString &name);

// The dotenv text of a file (see above).
Parsed parse(const QString &text);

// The file at path, read and parsed. False with *error set when it cannot be
// read (missing, unreadable); a line that does not parse is a warning, not a
// failure.
bool readFile(const QString &path, Parsed *out, QString *error);

// The configuration's own lines, "KEY=VALUE" each as stored: the same rules
// as the file, one line per variable.
Parsed parseLines(const QStringList &lines);

// What a run gets: the file's variables, then the typed ones over them.
// sources names each variable's origin for the Output line, in the same
// order: "NAME (from .env)" or "NAME".
struct Resolved {
    Vars vars;
    QStringList sources;
    QStringList warnings;
};
bool resolve(const QStringList &typed, const QString &envFile, const QString &envFileShown,
             Resolved *out, QString *error);

// "KEY=VALUE" strings, for a terminal launcher.
QStringList toAssignments(const Vars &vars);

}  // namespace envvars
