// src/pluginstore.h
//
// Where added plugins live, and the packages of all of them (docs/PLUGINS.md,
// "On disk"). Under plugins/ beside settings.json, for each id:
//
//   app/    the plugin, copied from a folder or a zip; replaced by an update
//   venv/   made from what plugin.json requires; can be made again any time
//   data/   the plugin's own; survives an update
//
// A linked plugin has no app/ -- it is used where it is -- and the rest here.
//
// NOTHING OF A PLUGIN RUNS here but pip, and that only from steps(). Staging
// copies its files so that they can be read and the user asked first.
//
// WHAT A VENV WAS MADE FOR is written into it when it is finished. One without
// that, or whose plugin.json now requires something else, is made again.
#pragma once

#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>
#include <memory>

#include "pluginmanifest.h"

class PluginStore {
public:
    // `root` is made when something is first put in it.
    explicit PluginStore(const QString &root) : root_(root) {}

    QString root() const { return root_; }
    QString appDir(const QString &id) const { return root_ + "/" + id + "/app"; }
    QString venvDir(const QString &id) const { return root_ + "/" + id + "/venv"; }
    QString dataDir(const QString &id) const { return root_ + "/" + id + "/data"; }

    // Added plugins whose plugin.json can be used, by name.
    QVector<PluginManifest> installed() const;

    // --- adding ---

    // A copy, in a folder that goes when the last pointer to it does.
    struct Staged {
        std::shared_ptr<QTemporaryDir> holder;
        PluginManifest plugin;  // its dir is the copy
        bool isValid() const { return holder && plugin.isValid(); }
    };
    // `from` is a folder with plugin.json in it, or a zip with it at the top
    // or in the one folder there. Venvs, .git and __pycache__ stay behind. A
    // zip is unpacked by `python`, and refused whole for a path that leads
    // out of it or a link.
    Staged stage(const QString &from, const QString &python, QString *error) const;
    // Puts it in place of the one that is there, if any. That one stays when
    // this fails.
    bool commit(const Staged &staged, QString *error) const;
    // Takes away app/ and venv/, and data/ if `withData`.
    bool remove(const QString &id, bool withData, QString *error) const;

    // --- packages ---

    struct Env {
        enum State {
            NotNeeded,  // it requires nothing: any Python will do
            Ready,
            Missing,  // never made, or not finished
            Changed,  // plugin.json requires something else by now
            Broken,   // the Python it was made from has gone
        };
        State state = Missing;
        QString python;  // to run it with; empty unless Ready
        bool own = false;  // .venv or venv in a linked plugin's folder
        bool usable() const { return state == NotNeeded || state == Ready; }
    };
    Env env(const PluginManifest &plugin) const;
    // One line on why it isn't usable, or what it is.
    static QString describe(const Env &env);

    // Moves a venv that is there aside, so that a failure can put it back.
    bool beginVenv(const QString &id, QString *error) const;
    // What makes it, for projectsetup's runner.
    QVector<QStringList> steps(const PluginManifest &plugin, const QString &python) const;
    // It is finished: writes what it was made for, and drops the old one.
    bool finishVenv(const PluginManifest &plugin, const QString &pythonVersion,
                    QString *error) const;
    // It is not: the old one comes back.
    void abandonVenv(const QString &id) const;

private:
    QString root_;
};
