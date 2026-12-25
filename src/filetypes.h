// src/filetypes.h
//
// What settings.json says about kinds of file: the language each is coloured
// as, and what opens it.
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

// What `map` has for `path`, or empty. How both maps are looked up.
QString valueFor(const QString &path, const Map &map);

// "fileAssociations" values that are not a command line.
inline const QString kOpenInEditor = QStringLiteral("editor");
inline const QString kOpenWithSystem = QStringLiteral("system");
// "plugin:markdown": a plugin's tab, by its id.
inline const QString kOpenInPlugin = QStringLiteral("plugin:");
// The key for this platform where an association differs by platform:
// {"*.drawio": {"mac": "open -a draw.io", "linux": "drawio"}}.
QString platformKey();  // "mac", "windows" or "linux"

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
