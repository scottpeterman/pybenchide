// src/project.cpp
#include "project.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include "fsutil.h"

#include "debugsession.h"

namespace {

constexpr int kFormat = 1;

QJsonArray toArray(const QStringList &l) { return QJsonArray::fromStringList(l); }

QStringList toStrings(const QJsonValue &v) {
    QStringList out;
    for (const QJsonValue &e : v.toArray())
        if (e.isString()) out << e.toString();
    return out;
}

// Missing: ok, empty object. Present but unreadable or not a JSON object:
// false, with the reason.
bool readJson(const QString &path, QJsonObject *out, QString *why) {
    *out = {};
    QFile f(path);
    if (!f.exists()) return true;
    if (!f.open(QIODevice::ReadOnly)) {
        *why = f.errorString();
        return false;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError) {
        *why = QStringLiteral("%1 at offset %2").arg(pe.errorString()).arg(pe.offset);
        return false;
    }
    if (!doc.isObject()) {
        *why = QStringLiteral("not a JSON object");
        return false;
    }
    *out = doc.object();
    return true;
}

bool writeJson(const QString &path, const QJsonObject &o, QString *error) {
    QString why;
    if (fsutil::saveFileAtomically(path, QJsonDocument(o).toJson(QJsonDocument::Indented), &why))
        return true;
    if (error) *error = QStringLiteral("%1: %2").arg(path, why);
    return false;
}

bool isExecutableFile(const QString &p) {
    const QFileInfo fi(p);
    return fi.isFile() && fi.isExecutable();
}

}  // namespace

QStringList Project::defaultExcludes() {
    return {".git", "__pycache__", ".venv", "venv", "node_modules", ".pybenchide",
            "*.pyc", ".DS_Store", ".idea", ".vscode", ".mypy_cache", ".pytest_cache"};
}

QString Project::name() const { return QFileInfo(root_).fileName(); }

QString Project::settingsDir() const { return root_ + QLatin1Char('/') + kDirName; }

bool Project::open(const QString &rootPath, QString *error) {
    warnings_.clear();
    const QFileInfo fi(rootPath);
    if (!fi.isDir()) {
        if (error) *error = QStringLiteral("not a folder: %1").arg(rootPath);
        return false;
    }
    root_ = DebugSession::normalizePath(rootPath);
    if (!QDir().mkpath(settingsDir())) {
        if (error) *error = QStringLiteral("cannot create %1").arg(settingsDir());
        return false;
    }

    QJsonObject p, w;
    QString why;
    const QString pPath = settingsDir() + "/project.json";
    const QString wPath = settingsDir() + "/workspace.json";
    projectReadable_ = readJson(pPath, &p, &why);
    if (!projectReadable_)
        warnings_ << QStringLiteral("%1 was not loaded (%2); it will not be overwritten")
                         .arg(pPath, why);
    workspaceReadable_ = readJson(wPath, &w, &why);
    if (!workspaceReadable_)
        warnings_ << QStringLiteral("%1 was not loaded (%2); it will not be overwritten")
                         .arg(wPath, why);

    interpreter = p.value("interpreter").toString();
    args = p.value("args").toString();
    exclude = p.contains("exclude") ? toStrings(p.value("exclude")) : defaultExcludes();
    runConfigs.clear();
    const QJsonObject run = p.value("run").toObject();
    for (const QJsonValue &v : run.value("configs").toArray()) {
        const QJsonObject o = v.toObject();
        RunConfig c;
        c.name = o.value("name").toString().trimmed();
        const QString script = o.value("script").toString();
        const QString module = o.value("module").toString().trimmed();
        const QString attach = o.value("attach").toString().trimmed();
        if (c.name.isEmpty() || (script.isEmpty() && module.isEmpty() && attach.isEmpty()) || runIndex(c.name) >= 0)
            continue;
        c.attach = attach;
        if (!attach.isEmpty()) c.remoteRoot = o.value("remoteRoot").toString().trimmed();
        else if (!module.isEmpty()) c.module = module;
        else c.script = absolute(script);
        c.args = o.value("args").toString();
        const QString cwd = o.value("cwd").toString();
        c.cwd = cwd.isEmpty() ? QString() : absolute(cwd);
        c.interpreter = o.value("interpreter").toString();
        // An object, so a hand edit reads as it does in a .env file. Values
        // are strings; anything else is dropped rather than guessed at.
        const QJsonObject env = o.value("env").toObject();
        for (auto it = env.begin(); it != env.end(); ++it)
            if (it.value().isString()) c.env << it.key() + QLatin1Char('=') + it.value().toString();
        const QString envFile = o.value("envFile").toString();
        c.envFile = envFile.isEmpty() ? QString() : absolute(envFile);
        runConfigs.append(c);
    }
    currentRun = run.value("current").toString();
    if (runIndex(currentRun) < 0) currentRun.clear();

    openFiles.clear();
    for (const QJsonValue &v : w.value("openFiles").toArray()) {
        const QJsonObject o = v.toObject();
        const QString path = o.value("path").toString();
        if (path.isEmpty()) continue;
        OpenFile f{absolute(path), o.value("row").toInt(), o.value("column").toInt()};
        for (const QJsonValue &r : o.value("folds").toArray()) f.folds.append(r.toInt(-1));
        f.lines = o.value("lines").toInt();
        openFiles.append(f);
    }
    const QString cur = w.value("currentFile").toString();
    currentFile = cur.isEmpty() ? QString() : absolute(cur);
    watches = toStrings(w.value("watches"));
    expanded.clear();
    for (const QString &e : toStrings(w.value("expanded"))) expanded << absolute(e);

    // First open: write what there is, so the folder shows what can be set.
    const QString ignore = settingsDir() + "/.gitignore";
    if (!QFileInfo::exists(ignore)) {
        QFile f(ignore);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write("# Per-user state. project.json is meant to be shared.\nworkspace.json\n");
    }
    if (!QFileInfo::exists(pPath) || !QFileInfo::exists(wPath)) save(nullptr);
    return true;
}

bool Project::save(QString *error) const {
    if (root_.isEmpty()) return false;
    bool ok = true;
    if (projectReadable_) {
        QJsonArray configs;
        for (const RunConfig &c : runConfigs) {
            QJsonObject o{{"name", c.name}, {"args", c.args}};
            if (!c.attach.isEmpty()) {
                o.insert("attach", c.attach);
                if (!c.remoteRoot.isEmpty()) o.insert("remoteRoot", c.remoteRoot);
            } else if (!c.module.isEmpty()) o.insert("module", c.module);
            else o.insert("script", relative(c.script));
            if (!c.cwd.isEmpty()) o.insert("cwd", relative(c.cwd));
            if (!c.interpreter.trimmed().isEmpty()) o.insert("interpreter", c.interpreter);
            QJsonObject env;
            for (const QString &line : c.env) {
                const int eq = int(line.indexOf(QLatin1Char('=')));
                if (eq > 0) env.insert(line.left(eq).trimmed(), line.mid(eq + 1));
            }
            if (!env.isEmpty()) o.insert("env", env);
            if (!c.envFile.isEmpty()) o.insert("envFile", relative(c.envFile));
            configs.append(o);
        }
        QJsonObject p{{"version", kFormat},
                      {"interpreter", interpreter},
                      {"args", args},
                      {"run", QJsonObject{{"current", currentRun}, {"configs", configs}}},
                      {"exclude", toArray(exclude)}};
        ok &= writeJson(settingsDir() + "/project.json", p, error);
    }
    if (workspaceReadable_) {
        QJsonArray files;
        for (const OpenFile &f : openFiles) {
            QJsonObject o{{"path", relative(f.path)}, {"row", f.row}, {"column", f.column}};
            if (!f.folds.isEmpty()) {
                QJsonArray rows;
                for (int r : f.folds) rows.append(r);
                o.insert("folds", rows);
                o.insert("lines", f.lines);
            }
            files.append(o);
        }
        QStringList exp;
        for (const QString &e : expanded) exp << relative(e);
        QJsonObject w{{"version", kFormat},
                      {"openFiles", files},
                      {"currentFile", currentFile.isEmpty() ? QString() : relative(currentFile)},
                      {"watches", toArray(watches)},
                      {"expanded", toArray(exp)}};
        ok &= writeJson(settingsDir() + "/workspace.json", w, error);
    }
    return ok;
}

QString Project::detectedPython() const {
    if (root_.isEmpty()) return {};
    for (const char *venv : {".venv", "venv"}) {
#ifdef Q_OS_WIN
        const QString p = root_ + "/" + venv + "/Scripts/python.exe";
#else
        const QString p = root_ + "/" + venv + "/bin/python";
#endif
        if (isExecutableFile(p)) return p;
    }
    return {};
}

QString Project::effectivePython() const {
    const QString i = interpreter.trimmed();
    if (i.isEmpty()) return detectedPython();
    return resolveInterpreter(i);
}

QString Project::effectivePython(const RunConfig &c) const {
    const QString i = c.interpreter.trimmed();
    return i.isEmpty() ? effectivePython() : resolveInterpreter(i);
}

QString Project::effectiveCwd(const RunConfig &c) const {
    return c.cwd.isEmpty() ? root_ : c.cwd;
}

bool Project::splitAddress(const QString &address, QString *host, int *port) {
    const QString a = address.trimmed();
    const int colon = int(a.lastIndexOf(QLatin1Char(':')));
    QString h = colon < 0 ? QString() : a.left(colon);
    if (h.startsWith(QLatin1Char('[')) && h.endsWith(QLatin1Char(']'))) h = h.mid(1, h.size() - 2);
    else if (h.contains(QLatin1Char(':')) || h.contains(QLatin1Char('/'))) return false;
    for (const QChar c : h)
        if (c.isSpace()) return false;
    bool ok = false;
    const int p = a.mid(colon + 1).toInt(&ok);
    if (!ok || p <= 0 || p > 65535) return false;
    if (host) *host = h.isEmpty() ? QStringLiteral("127.0.0.1") : h;
    if (port) *port = p;
    return true;
}

int Project::runIndex(const QString &n) const {
    if (n.isEmpty()) return -1;
    for (int i = 0; i < runConfigs.size(); ++i)
        if (runConfigs[i].name == n) return i;
    return -1;
}

int Project::runIndexForScript(const QString &script) const {
    const QString s = DebugSession::normalizePath(script);
    for (int i = 0; i < runConfigs.size(); ++i)
        if (runConfigs[i].module.isEmpty() && DebugSession::normalizePath(runConfigs[i].script) == s)
            return i;
    return -1;
}

int Project::runIndexForModule(const QString &module) const {
    for (int i = 0; i < runConfigs.size(); ++i)
        if (!module.isEmpty() && runConfigs[i].module == module) return i;
    return -1;
}

int Project::ensureModuleRunConfig(const QString &module) {
    const int i = runIndexForModule(module);
    if (i >= 0) return i;
    RunConfig c;
    c.name = uniqueRunName(module);
    c.module = module;
    runConfigs.append(c);
    return runConfigs.size() - 1;
}

int Project::runIndexForFile(const QString &path) const {
    const QString m = moduleForMain(path);
    return m.isEmpty() ? runIndexForScript(path) : runIndexForModule(m);
}

int Project::ensureRunConfigForFile(const QString &path, const QString &a) {
    const QString m = moduleForMain(path);
    if (m.isEmpty()) return ensureRunConfig(path, a);
    const int i = ensureModuleRunConfig(m);
    if (runConfigs[i].args.isEmpty()) runConfigs[i].args = a;
    return i;
}

QString Project::moduleFor(const QString &root, const QString &path) {
    if (root.isEmpty()) return {};
    const QFileInfo fi(DebugSession::normalizePath(path));
    if (fi.fileName() != QLatin1String("__main__.py")) return {};
    const QString rel = QDir(DebugSession::normalizePath(root)).relativeFilePath(fi.absolutePath());
    if (rel.isEmpty() || rel == QLatin1String(".") || rel.startsWith(QLatin1String("..")) ||
        QDir::isAbsolutePath(rel))
        return {};
    static const QRegularExpression ident(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    const QStringList parts = rel.split(QLatin1Char('/'));
    for (const QString &p : parts)
        if (!ident.match(p).hasMatch()) return {};
    return parts.join(QLatin1Char('.'));
}

QString Project::uniqueRunName(const QString &base) const {
    const QString b = base.trimmed().isEmpty() ? QStringLiteral("Unnamed") : base.trimmed();
    if (runIndex(b) < 0) return b;
    for (int n = 2;; ++n) {
        const QString c = QStringLiteral("%1 (%2)").arg(b).arg(n);
        if (runIndex(c) < 0) return c;
    }
}

int Project::ensureRunConfig(const QString &script, const QString &a) {
    const int i = runIndexForScript(script);
    if (i >= 0) return i;
    RunConfig c;
    c.name = uniqueRunName(QFileInfo(script).completeBaseName());
    c.script = DebugSession::normalizePath(script);
    c.args = a;
    runConfigs.append(c);
    return runConfigs.size() - 1;
}

bool Project::renamePath(const QString &from, const QString &to) {
    const QString f = QDir::cleanPath(from);
    const QString prefix = f + QLatin1Char('/');
    const QString t = QDir::cleanPath(to);
    const auto moved = [&](QString &p) {
        if (p.isEmpty()) return false;
        if (p == f) {
            p = t;
            return true;
        }
        if (p.startsWith(prefix)) {
            p = t + p.mid(f.size());
            return true;
        }
        return false;
    };
    bool any = false;
    for (RunConfig &c : runConfigs) {
        any |= moved(c.script);
        any |= moved(c.cwd);
    }
    return any;
}

QString Project::resolveInterpreter(const QString &i) const {
    // A bare name ("python3.12") is looked up on PATH by the session; only a
    // path with a separator in it is the project's to resolve.
    const bool hasSep = i.contains(QLatin1Char('/')) || i.contains(QLatin1Char('\\'));
    if (!hasSep || QDir::isAbsolutePath(i)) return i;
    return QDir::cleanPath(root_ + QLatin1Char('/') + i);
}

bool Project::contains(const QString &abs) const {
    if (root_.isEmpty() || abs.isEmpty()) return false;
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    const QString r = root_.endsWith(QLatin1Char('/')) ? root_ : root_ + QLatin1Char('/');
    return abs.compare(root_, cs) == 0 || abs.startsWith(r, cs);
}

QString Project::relative(const QString &abs) const {
    if (!contains(abs)) return abs;
    const QString rel = QDir(root_).relativeFilePath(abs);
    return rel.isEmpty() ? QStringLiteral(".") : rel;
}

QString Project::absolute(const QString &stored) const {
    if (stored.isEmpty() || QDir::isAbsolutePath(stored)) return stored;
    return QDir::cleanPath(root_ + QLatin1Char('/') + stored);
}
