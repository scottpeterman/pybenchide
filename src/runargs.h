// src/runargs.h
//
// A configuration's arguments as the script gets them.
#pragma once

#include <QString>
#include <QStringList>

namespace runargs {

// Splits at spaces, outside quotes.
//
//   "two words"    one argument; three quotes in a row are a quote itself, as
//                  in QProcess::splitCommand(), which this used to be
//   'two words'    one argument, and nothing in it is special
//   "" or ''       an empty argument
//   ~/x            the home folder, as in a shell: a ~ that starts an
//                  argument, outside quotes, and is all of it or is followed
//                  by a slash (a backslash too on Windows). "~/x", --key=~/x
//                  and ~user stay as typed.
//
// A single quote opens only where an argument starts or after an =, and only
// when another one closes it. Anywhere else it is an apostrophe, as in
// C:\Users\O'Brien, where a shell would wait for the rest. A backslash is
// always itself, for the same paths.
QStringList split(const QString &text);

}  // namespace runargs
