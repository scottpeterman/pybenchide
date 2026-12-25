// src/pluginmanifest.h
//
// A plugin's plugin.json, read and checked. The file is somebody else's: its
// id becomes a folder name, `main` a path and `requires` arguments to pip, so
// each is held to what it may be before anything uses it.
#pragma once

#include <QString>
#include <QStringList>

struct PluginManifest {
    // The version of the protocol this pybenchide speaks.
    static constexpr int kProtocol = 1;

    QString id;           // a folder's name: a-z, 0-9, - and _
    QString name;
    QString version;
    QString description;  // plain text, like name; may be empty
    QString homepage;     // http(s), or empty
    QString main;         // the script, relative to dir
    QStringList requires_;
    QStringList opens;    // the files it can be handed: names or wildcards
    QString python;       // ">=3.10", ">=3.10,<3.14", or empty for any
    QString pybenchide;   // the oldest that can run it, "0.9.4", or empty
    QString dir;          // where plugin.json was, absolute

    bool isValid() const { return !id.isEmpty(); }
    QString mainPath() const;
    // Whether `python` lets an interpreter of this version ("3.13.1") run it.
    bool allowsPython(const QString &version) const;

    // `dir`/plugin.json. Not valid, with *error saying what is wrong in words
    // for the person adding the plugin, when it can't be used.
    static PluginManifest load(const QString &dir, QString *error);
    // Whether `opens` has something for the file's name.
    bool canOpen(const QString &path) const;
    static bool isValidId(const QString &id);
};
