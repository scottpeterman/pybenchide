// src/filetypes.h
//
// Which of the grammar's languages a file is coloured as: settings.json's
// "syntaxAssociations" first, then the names anyeditqt does not know, then its own
// guess from the extension.
#pragma once

#include <QMap>
#include <QString>

namespace filetypes {

// Pattern -> mode. A pattern is a file name or a glob ("*.j2"), matched
// against the name alone, case ignored.
using Map = QMap<QString, QString>;

// The mode for `path`. A pattern without wildcards wins over a glob, and a
// longer glob over a shorter one.
QString modeFor(const QString &path, const Map &map);

// "cisco_ios" -> "Cisco IOS", for a person to read. "" and "text", and a
// mode the grammar does not have (its guess for notes.txt is "txt"), are the
// caller's to call Plain Text.
QString label(const QString &mode);

// The pattern that stands for files like this one: "*.j2", or the name when
// it has no extension.
QString patternFor(const QString &path);

}  // namespace filetypes
