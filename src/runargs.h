// src/runargs.h
//
// A configuration's arguments as the script gets them.
#pragma once

#include <QString>
#include <QStringList>

namespace runargs {

// QProcess::splitCommand(), after expanding ~ as a shell does: a ~ that
// starts an argument, outside quotes, and is all of it or is followed by a
// slash (a backslash too on Windows) becomes the home folder. "~/x" in
// quotes, --key=~/x and ~user stay as typed, as they do in bash.
QStringList split(const QString &text);

}  // namespace runargs
