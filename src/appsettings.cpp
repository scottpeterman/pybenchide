// src/appsettings.cpp
#include "appsettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include "fsutil.h"

namespace {

QJsonObject specJson(const AppSettings::FontSpec &s) {
    return QJsonObject{{"family", s.family}, {"size", s.size}};
}

bool readSpec(const QJsonObject &fonts, const char *key, AppSettings::FontSpec *out,
              QString *error) {
    const QJsonValue v = fonts.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull()) {
        *out = AppSettings::FontSpec{};  // left out: the system's
        return true;
    }
    if (!v.isObject()) {
        *error = QStringLiteral("fonts.%1 is not an object").arg(QLatin1String(key));
        return false;
    }
    const QJsonObject o = v.toObject();
    const QJsonValue fam = o.value("family");
    const QJsonValue size = o.value("size");
    if (!fam.isUndefined() && !fam.isNull() && !fam.isString()) {
        *error = QStringLiteral("fonts.%1.family is not a string").arg(QLatin1String(key));
        return false;
    }
    if (!size.isUndefined() && !size.isNull() && (!size.isDouble() || size.toDouble() < 0)) {
        *error = QStringLiteral("fonts.%1.size is not a number of points (0 for the default)")
                     .arg(QLatin1String(key));
        return false;
    }
    out->family = fam.toString().trimmed();
    out->size = size.toDouble(0);
    return true;
}

bool readToolsPython(const QJsonObject &root, QString *out, QString *error) {
    const QJsonValue tools = root.value("tools");
    out->clear();
    if (tools.isUndefined() || tools.isNull()) return true;
    if (!tools.isObject()) {
        *error = QStringLiteral("tools is not an object");
        return false;
    }
    const QJsonValue py = tools.toObject().value("python");
    if (py.isUndefined() || py.isNull()) return true;
    if (!py.isString()) {
        *error = QStringLiteral("tools.python is not a string");
        return false;
    }
    QString v = py.toString().trimmed();
    // A control character is never part of an interpreter path. It comes from
    // a Windows path written with single backslashes whose escapes happen to
    // be legal JSON: "C:\tools\new\python.exe" reads as a tab and a newline.
    for (const QChar c : v) {
        if (c.unicode() < 0x20) {
            *error = QStringLiteral("tools.python has a control character in it; write a Windows "
                                    "path with / or with doubled backslashes (C:/Python312/python.exe)");
            return false;
        }
    }
    if (v == QLatin1String("~") || v.startsWith(QLatin1String("~/")) ||
        v.startsWith(QLatin1String("~\\")))
        v = QDir::homePath() + v.mid(1);
    *out = v;
    return true;
}

// JSON wants a backslash doubled, and a Windows path pasted from Explorer has
// single ones. Qt's parser does not reject "C:\Users\me\..." -- \U is not a
// JSON escape, and Qt quietly drops the backslash -- so tools.python became
// "C:Usersme..." and the language server failed on a path that does not exist.
// A file with any escape JSON does not have is therefore read with every
// backslash that is not already \\ or \" taken literally. A file whose escapes
// are all legal is read exactly as written.
bool hasNonJsonEscape(const QByteArray &in) {
    for (int i = 0; i + 1 < in.size(); ++i) {
        if (in.at(i) != '\\') continue;
        const char next = in.at(i + 1);
        if (!QByteArrayLiteral("\"\\/bfnrtu").contains(next)) return true;
        ++i;  // a legal pair, \\ included: skip its second character
    }
    return false;
}

QByteArray literalBackslashes(const QByteArray &in) {
    QByteArray out;
    out.reserve(in.size() + 16);
    for (int i = 0; i < in.size(); ++i) {
        const char c = in.at(i);
        if (c != '\\') {
            out.append(c);
            continue;
        }
        const char next = i + 1 < in.size() ? in.at(i + 1) : '\0';
        if (next == '\\' || next == '"') {
            out.append(c).append(next);
            ++i;
        } else {
            out.append("\\\\");
        }
    }
    return out;
}

}  // namespace

AppSettings::AppSettings(QObject *parent) : QObject(parent) {
    const QString env = qEnvironmentVariable("PYBENCHIDE_SETTINGS");
    path_ = env.isEmpty() ? defaultPath() : QFileInfo(env).absoluteFilePath();
    // Editors save in bursts (truncate then write, or write a temporary file
    // and rename it over), so one change can arrive as several events.
    debounce_.setSingleShot(true);
    debounce_.setInterval(200);
    connect(&debounce_, &QTimer::timeout, this, &AppSettings::onFileEvent);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, [this] { debounce_.start(); });
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { debounce_.start(); });
}

QStringList AppSettings::defaultLintRules() {
    // Unused import; undefined name; local used before it is assigned.
    return {QStringLiteral("F401"), QStringLiteral("F821"), QStringLiteral("F823")};
}

QFont AppSettings::defaultFixedFont() {
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    // On every Windows since Vista, and hinted for small sizes.
    const QString consolas = QStringLiteral("Consolas");
    if (QFontDatabase::families().contains(consolas)) f.setFamilies({consolas});
#endif
    return f;
}

QString AppSettings::defaultPath() {
    return QDir::homePath() + QStringLiteral("/.pybenchide/settings.json");
}

bool AppSettings::load(QString *error) {
    QString err;
    const QFileInfo fi(path_);
    if (!fi.exists()) {
        // The defaults, written out so there is something to edit.
        QDir().mkpath(fi.absolutePath());
        const QJsonObject root{{"fonts", QJsonObject{{"ui", specJson({})},
                                                     {"editor", specJson({})},
                                                     {"terminal", specJson({})}}},
                               {"tools", QJsonObject{{"python", ""}}},
                               {"splash", true}};
        fsutil::saveFileAtomically(path_, QJsonDocument(root).toJson(QJsonDocument::Indented));
        ui_ = editor_ = terminal_ = FontSpec{};
        toolsPython_.clear();
        toolsPythonRaw_.clear();
        splashSeconds_ = kSplashSeconds;
        fileTypes_.clear();
        fileOpeners_.clear();
        lintRules_ = defaultLintRules();
        watch();
        return true;
    }
    watch();
    QFile f(path_);
    if (!f.open(QIODevice::ReadOnly)) {
        err = QStringLiteral("cannot read %1: %2").arg(QDir::toNativeSeparators(path_), f.errorString());
        if (error) *error = err;
        return false;
    }
    const QByteArray raw = f.readAll();
    QJsonParseError pe{};
    const QJsonDocument doc =
        QJsonDocument::fromJson(hasNonJsonEscape(raw) ? literalBackslashes(raw) : raw, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        err = pe.error != QJsonParseError::NoError
                  ? QStringLiteral("%1 does not parse: %2 at offset %3")
                        .arg(QDir::toNativeSeparators(path_), pe.errorString())
                        .arg(pe.offset)
                  : QStringLiteral("%1 is not a JSON object").arg(QDir::toNativeSeparators(path_));
        if (error) *error = err;
        return false;
    }
    const QJsonObject fonts = doc.object().value("fonts").toObject();
    FontSpec ui, editor, terminal;
    if (!readSpec(fonts, "ui", &ui, &err) || !readSpec(fonts, "editor", &editor, &err) ||
        !readSpec(fonts, "terminal", &terminal, &err)) {
        if (error) *error = QDir::toNativeSeparators(path_) + ": " + err;
        return false;
    }
    QString tools;
    if (!readToolsPython(doc.object(), &tools, &err)) {
        if (error) *error = QDir::toNativeSeparators(path_) + ": " + err;
        return false;
    }
    // Missing (a file from before 0.4.0) is on. true or false, or seconds
    // from 0 (off) to 30; anything else is an error.
    const QJsonValue splash = doc.object().value("splash");
    double seconds = kSplashSeconds;
    if (splash.isBool()) {
        seconds = splash.toBool() ? kSplashSeconds : 0;
    } else if (splash.isDouble()) {
        seconds = splash.toDouble();
        if (seconds < 0 || seconds > 30) {
            if (error) *error = QDir::toNativeSeparators(path_) + ": splash seconds must be 0 to 30";
            return false;
        }
    } else if (!splash.isUndefined() && !splash.isNull()) {
        if (error)
            *error = QDir::toNativeSeparators(path_) + ": splash is not true, false or seconds";
        return false;
    }
    filetypes::Map types;
    const QJsonValue ft = doc.object().value("syntaxAssociations");
    if (!ft.isUndefined() && !ft.isNull() && !ft.isObject()) {
        if (error) *error = QDir::toNativeSeparators(path_) + ": syntaxAssociations is not an object";
        return false;
    }
    const QJsonObject fto = ft.toObject();
    for (auto it = fto.begin(); it != fto.end(); ++it) {
        if (!it.value().isString()) {
            if (error)
                *error = QStringLiteral("%1: syntaxAssociations \"%2\" is not the name of a language")
                             .arg(QDir::toNativeSeparators(path_), it.key());
            return false;
        }
        types.insert(it.key(), it.value().toString().trimmed().toLower());
    }
    filetypes::Map openers;
    const QJsonValue fa = doc.object().value("fileAssociations");
    if (!fa.isUndefined() && !fa.isNull() && !fa.isObject()) {
        if (error) *error = QDir::toNativeSeparators(path_) + ": fileAssociations is not an object";
        return false;
    }
    const QJsonObject fao = fa.toObject();
    for (auto it = fao.begin(); it != fao.end(); ++it) {
        QJsonValue v = it.value();
        if (v.isObject()) {
            v = v.toObject().value(filetypes::platformKey());
            if (v.isUndefined()) continue;  // only other platforms'
        }
        if (!v.isString()) {
            if (error)
                *error = QStringLiteral("%1: fileAssociations \"%2\" is not \"editor\", \"system\" "
                                        "or a command")
                             .arg(QDir::toNativeSeparators(path_), it.key());
            return false;
        }
        if (const QString s = v.toString().trimmed(); !s.isEmpty()) openers.insert(it.key(), s);
    }
    QStringList rules = defaultLintRules();
    const QJsonValue lint = doc.object().value("lint");
    static const QRegularExpression rule(QStringLiteral("^[A-Z]+[0-9]*$"));
    bool lintOk = true;
    if (lint.isBool()) {
        if (!lint.toBool()) rules.clear();
    } else if (lint.isArray()) {
        rules.clear();
        for (const QJsonValue &v : lint.toArray()) {
            const QString r = v.toString().trimmed().toUpper();
            lintOk = lintOk && rule.match(r).hasMatch();
            rules << r;
        }
    } else {
        lintOk = lint.isUndefined() || lint.isNull();
    }
    if (!lintOk) {
        if (error)
            *error = QDir::toNativeSeparators(path_) +
                     ": lint is not true, false or a list of ruff rules like [\"F401\", \"F821\"]";
        return false;
    }
    lintRules_ = rules;
    fileTypes_ = types;
    fileOpeners_ = openers;
    ui_ = ui;
    editor_ = editor;
    terminal_ = terminal;
    toolsPython_ = tools;
    toolsPythonRaw_ =
        doc.object().value("tools").toObject().value("python").toString().trimmed();
    splashSeconds_ = seconds;
    return true;
}

AppSettings::Values AppSettings::values() const {
    Values v;
    v.ui = ui_;
    v.editor = editor_;
    v.terminal = terminal_;
    v.toolsPython = toolsPythonRaw_;
    v.splash = splash();
    v.fileTypes = fileTypes_;
    v.fileOpeners = fileOpeners_;
    return v;
}

bool AppSettings::write(const Values &v, QString *error) {
    if (v == values() && QFileInfo::exists(path_)) return true;
    QJsonObject root;
    if (!readRoot(&root, error)) return false;
    QJsonObject fonts = root.value("fonts").toObject();
    fonts.insert("ui", specJson(v.ui));
    fonts.insert("editor", specJson(v.editor));
    fonts.insert("terminal", specJson(v.terminal));
    root.insert("fonts", fonts);
    QJsonObject tools = root.value("tools").toObject();
    tools.insert("python", v.toolsPython.trimmed());
    root.insert("tools", tools);
    // A number of seconds from before stays while the splash stays on.
    if (v.splash != splash() || !root.contains("splash")) root.insert("splash", v.splash);
    if (v.fileTypes != fileTypes_) {
        QJsonObject types;
        for (auto it = v.fileTypes.cbegin(); it != v.fileTypes.cend(); ++it)
            types.insert(it.key(), it.value());
        root.insert("syntaxAssociations", types);
    }
    if (v.fileOpeners != fileOpeners_) {
        // An entry that differs by platform keeps the other platforms' part.
        const QString here = filetypes::platformKey();
        QJsonObject all = root.value("fileAssociations").toObject();
        for (auto it = fileOpeners_.cbegin(); it != fileOpeners_.cend(); ++it) {
            if (v.fileOpeners.contains(it.key())) continue;
            QJsonObject by = all.value(it.key()).toObject();
            by.remove(here);
            if (by.isEmpty()) all.remove(it.key());
            else all.insert(it.key(), by);
        }
        for (auto it = v.fileOpeners.cbegin(); it != v.fileOpeners.cend(); ++it) {
            const QJsonValue was = all.value(it.key());
            if (was.isObject()) {
                QJsonObject by = was.toObject();
                by.insert(here, it.value());
                all.insert(it.key(), by);
            } else {
                all.insert(it.key(), it.value());
            }
        }
        root.insert("fileAssociations", all);
    }

    return saveRoot(root, error);
}

bool AppSettings::setFileType(const QString &pattern, const QString &mode, QString *error) {
    QJsonObject root;
    if (!readRoot(&root, error)) return false;
    QJsonObject types = root.value("syntaxAssociations").toObject();
    if (mode.isEmpty()) types.remove(pattern);
    else types.insert(pattern, mode);
    root.insert("syntaxAssociations", types);
    return saveRoot(root, error);
}

bool AppSettings::readRoot(QJsonObject *root, QString *error) const {
    const QString shown = QDir::toNativeSeparators(path_);
    if (QFileInfo::exists(path_)) {
        QFile in(path_);
        if (!in.open(QIODevice::ReadOnly)) {
            if (error) *error = QStringLiteral("cannot read %1: %2").arg(shown, in.errorString());
            return false;
        }
        const QByteArray raw = in.readAll();
        QJsonParseError pe{};
        const QJsonDocument doc =
            QJsonDocument::fromJson(hasNonJsonEscape(raw) ? literalBackslashes(raw) : raw, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
            if (error)
                *error = QStringLiteral("%1 does not parse, so it was left alone; fix it "
                                        "(View > Open Settings File) and try again")
                             .arg(shown);
            return false;
        }
        *root = doc.object();
    }
    return true;
}

bool AppSettings::saveRoot(const QJsonObject &root, QString *error) {
    const QString shown = QDir::toNativeSeparators(path_);
    QDir().mkpath(QFileInfo(path_).absolutePath());
    const QByteArray out = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QString why;
    if (!fsutil::saveFileAtomically(path_, out, &why)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(shown, why);
        return false;
    }
    return load(error);
}

bool AppSettings::setSplash(bool on, QString *error) {
    const QString shown = QDir::toNativeSeparators(path_);
    QFile in(path_);
    if (!in.exists()) {
        // Nothing to keep: the defaults, then this value in them.
        if (!load(error)) return false;
    }
    if (!in.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot read %1: %2").arg(shown, in.errorString());
        return false;
    }
    const QByteArray raw = in.readAll();
    in.close();
    const QByteArray value = on ? QByteArrayLiteral("true") : QByteArrayLiteral("false");

    QByteArray out;
    static const QRegularExpression key(
        QStringLiteral(R"("splash"\s*:\s*(true|false|null|-?[0-9][0-9.eE+-]*))"));
    const QString text = QString::fromUtf8(raw);
    const QRegularExpressionMatch m = key.match(text);
    if (m.hasMatch()) {
        QString edited = text;
        edited.replace(m.capturedStart(1), m.capturedLength(1), QString::fromLatin1(value));
        out = edited.toUtf8();
    } else {
        // No key yet: first in the object, in the file's own indentation.
        const qsizetype brace = raw.indexOf('{');
        if (brace < 0) {
            if (error) *error = QStringLiteral("%1 is not a JSON object").arg(shown);
            return false;
        }
        qsizetype next = brace + 1;
        while (next < raw.size() && QChar::isSpace(uchar(raw.at(next)))) ++next;
        const bool empty = next < raw.size() && raw.at(next) == '}';
        QByteArray indent = "    ";
        const qsizetype nl = raw.indexOf('\n', brace);
        if (!empty && nl >= 0 && nl < next) indent = raw.mid(nl + 1, next - nl - 1);
        const QByteArray entry = "\n" + indent + "\"splash\": " + value + (empty ? "\n" : ",");
        out = raw.left(brace + 1) + entry + (empty ? raw.mid(next) : raw.mid(nl >= 0 && nl < next ? nl : brace + 1));
    }

    // The edit has to leave a file that reads back with the new value, or
    // nothing is written.
    QJsonParseError pe{};
    const QJsonDocument check =
        QJsonDocument::fromJson(hasNonJsonEscape(out) ? literalBackslashes(out) : out, &pe);
    if (pe.error != QJsonParseError::NoError || !check.isObject() ||
        check.object().value("splash") != QJsonValue(on)) {
        if (error) *error = QStringLiteral("%1 could not be updated; set \"splash\": %2 by hand")
                                .arg(shown, QString::fromLatin1(value));
        return false;
    }
    QString why;
    if (!fsutil::saveFileAtomically(path_, out, &why)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(shown, why);
        return false;
    }
    splashSeconds_ = on ? kSplashSeconds : 0;
    return true;
}

QFont AppSettings::resolve(const FontSpec &spec, const QFont &base) {
    QFont f = base;
    if (!spec.family.isEmpty()) f.setFamily(spec.family);
    if (spec.size > 0) f.setPointSizeF(spec.size);
    return f;
}

void AppSettings::watch() {
    // The folder as well as the file: an editor that saves by renaming a new
    // file over the old one leaves the file watch on a file that is gone.
    const QString dir = QFileInfo(path_).absolutePath();
    if (!watcher_.directories().contains(dir)) watcher_.addPath(dir);
    if (QFileInfo::exists(path_) && !watcher_.files().contains(path_)) watcher_.addPath(path_);
}

void AppSettings::onFileEvent() {
    if (!QFileInfo::exists(path_)) return;  // mid-rename, or deleted: keep what we have
    const FontSpec ui = ui_, editor = editor_, terminal = terminal_;
    const QString tools = toolsPython_;
    const filetypes::Map types = fileTypes_, openers = fileOpeners_;
    const QStringList lint = lintRules_;
    QString err;
    if (!load(&err)) {
        Q_EMIT loadFailed(err);
        return;
    }
    const auto same = [](const FontSpec &a, const FontSpec &b) {
        return a.family == b.family && a.size == b.size;
    };
    if (same(ui, ui_) && same(editor, editor_) && same(terminal, terminal_) &&
        tools == toolsPython_ && types == fileTypes_ && openers == fileOpeners_ &&
        lint == lintRules_)
        return;
    Q_EMIT changed();
}
