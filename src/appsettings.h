// src/appsettings.h
//
// App-wide settings in ~/.pybenchide/settings.json: the three fonts, for the
// app's own widgets, the editor, and the terminals and console; and the
// tools interpreter.
//
//   {
//     "fonts": {
//       "ui":       { "family": "", "size": 0 },
//       "editor":   { "family": "", "size": 0 },
//       "terminal": { "family": "", "size": 0 }
//     },
//     "tools": { "python": "" }
//   }
//
// tools.python is the interpreter that has debugpy and jedi-language-server
// installed: it runs the debug adapter and the language server, so neither
// has to be in a project's venv. The script itself still runs under the
// project's interpreter. Empty means the project's interpreter does both,
// as before. A leading ~/ is the home folder; a bare name is looked up the
// way the Python box's is.
//
// An empty family or a size of 0 means the system's choice: the platform's
// UI font for "ui", its fixed-width font for the other two. Sizes are in
// points and may be fractional.
//
// The file is the source of truth. It is written with the defaults the first
// time; File > Settings edits it through write(), View > Open Settings File
// opens it in a tab, and the window applies a saved change at once. A file that
// does not parse is reported and left alone, never overwritten, and the
// settings in force stay in force. Machine-local state (window layout,
// recents) stays in QSettings; this file is for what a person edits.
//
// PYBENCHIDE_SETTINGS overrides the path, which is how the tests keep away
// from the real one.
#pragma once

#include <QFileSystemWatcher>
#include <QFont>
#include <QObject>
#include <QString>
#include <QTimer>

#include "filetypes.h"

class QJsonObject;

class AppSettings : public QObject {
    Q_OBJECT

public:
    struct FontSpec {
        QString family;  // empty: the system's
        double size = 0; // points; 0: the system's
    };

    explicit AppSettings(QObject *parent = nullptr);

    static QString defaultPath();
    QString path() const { return path_; }

    // Reads the file, writing the defaults first if there is none. False
    // with *error set when it cannot be read or does not parse; the values
    // loaded before are then kept.
    bool load(QString *error = nullptr);

    FontSpec uiFontSpec() const { return ui_; }
    FontSpec editorFontSpec() const { return editor_; }
    FontSpec terminalFontSpec() const { return terminal_; }
    // tools.python as written, with a leading ~/ expanded. Empty: unset.
    QString toolsPython() const { return toolsPython_; }
    // tools.python exactly as written, ~/ and all: what the dialog shows.
    QString toolsPythonAsWritten() const { return toolsPythonRaw_; }

    // "syntaxAssociations": {"*.j2": "nunjucks", "running-config": "cisco_ios"}. The
    // languages are not checked here; the window knows the grammar's.
    filetypes::Map fileTypes() const { return fileTypes_; }
    // "fileAssociations": {"*.png": "system", "*.drawio": "drawio"}: "editor",
    // "system" or a command line, or an object of those by platform, of which
    // this is this platform's. Read from here only, never from a project:
    // one that is cloned must not say what gets run.
    filetypes::Map fileOpeners() const { return fileOpeners_; }
    // "lint": the ruff rules to report. true, or not there, is
    // defaultLintRules(); false is none; a list is those: ["F", "E711"].
    QStringList lintRules() const { return lintRules_; }
    static QStringList defaultLintRules();
    // The fixed-width font used when the settings name none: the system's,
    // except on Windows, where that is Courier New.
    static QFont defaultFixedFont();
    // Adds or changes one, or removes it when `mode` is empty. The file is
    // rewritten as write() does, every other key kept.
    bool setFileType(const QString &pattern, const QString &mode, QString *error = nullptr);

    // Everything the Settings dialog edits, in one piece.
    struct Values {
        FontSpec ui;
        FontSpec editor;
        FontSpec terminal;
        QString toolsPython;  // as written; ~/ is kept
        bool splash = true;
        filetypes::Map fileTypes;    // syntaxAssociations
        filetypes::Map fileOpeners;  // fileAssociations, this platform's
        bool operator==(const Values &o) const {
            return ui.family == o.ui.family && ui.size == o.ui.size &&
                   editor.family == o.editor.family && editor.size == o.editor.size &&
                   terminal.family == o.terminal.family && terminal.size == o.terminal.size &&
                   toolsPython == o.toolsPython && splash == o.splash &&
                   fileTypes == o.fileTypes && fileOpeners == o.fileOpeners;
        }
        bool operator!=(const Values &o) const { return !(*this == o); }
    };
    Values values() const;
    // Writes `v` into the file and loads it back. Keys the dialog does not
    // know (and a splash number, while splash stays on) are kept. The file is
    // rewritten as formatted JSON, so a hand edit's spacing and key order are
    // not; its values are. A file that does not parse is left alone and
    // reported. Nothing is written when `v` is what is in force.
    bool write(const Values &v, QString *error = nullptr);
    // "splash": the launch splash. true (the default) shows it, false turns
    // it off. It stays until OK now, not for a time; a number from before
    // that (0 to 30 seconds) still reads, 0 as off and anything else as on.
    static constexpr double kSplashSeconds = 4.0;
    bool splash() const { return splashSeconds_ > 0; }
    double splashSeconds() const { return splashSeconds_; }
    // Writes "splash": true or false into the file, changing only that
    // value: the rest of the file, its order, spacing and anything a person
    // wrote in it, stays as it was. Added at the top when the key is
    // missing. False (with the reason) if the file does not parse or cannot
    // be written; it is then left alone.
    bool setSplash(bool on, QString *error = nullptr);

    // The spec applied to a base font: `base` with the family and size
    // replaced where the spec gives them.
    static QFont resolve(const FontSpec &spec, const QFont &base);

Q_SIGNALS:
    // After a change on disk was loaded.
    void changed();
    // A change on disk could not be loaded; the old values stay.
    void loadFailed(const QString &error);

private:
    void watch();
    void onFileEvent();
    // The file as it is, for a rewrite. False when it cannot be read or does
    // not parse, with why; no file is an empty object.
    bool readRoot(QJsonObject *root, QString *error) const;
    // Writes it and loads it back.
    bool saveRoot(const QJsonObject &root, QString *error);

    QString path_;
    FontSpec ui_;
    FontSpec editor_;
    FontSpec terminal_;
    QString toolsPython_;
    QString toolsPythonRaw_;
    double splashSeconds_ = kSplashSeconds;
    filetypes::Map fileTypes_;
    filetypes::Map fileOpeners_;
    QStringList lintRules_ = defaultLintRules();
    QFileSystemWatcher watcher_;
    QTimer debounce_;
};
