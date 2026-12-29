// src/pluginstore.cpp
#include "pluginstore.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QThread>
#include <algorithm>

#include "projectsetup.h"

namespace {

QString tr(const char *text) { return QCoreApplication::translate("PluginStore", text); }

// Far more than a plugin is, and far less than a wrong folder can be.
constexpr int kMaxFiles = 5000;
constexpr qint64 kMaxBytes = 200LL * 1024 * 1024;

const char *kStamp = "pybenchide-plugin.json";

// zipfile, because Qt has no public zip reader and there is always a Python.
// It checks every name before it writes the first file. sys.argv: the zip,
// the folder, and the two limits.
const char *kUnzip = R"PY(
import shutil, stat, sys, zipfile
from pathlib import Path

def main(source, target, max_files, max_bytes):
    with zipfile.ZipFile(source) as z:
        files, size = [], 0
        for i in z.infolist():
            name = i.orig_filename
            parts = name.rstrip('/').split('/')
            if parts[0] == '__MACOSX' or parts[-1] == '.DS_Store':
                continue
            if (any(p in ('', '.', '..') or p[-1] in ' .' for p in parts)
                    or any(c in '\\:*?"<>|' or ord(c) < 32 for c in name)):
                sys.exit('The zip has a path that is not allowed: %r. Nothing was added.' % name)
            if stat.S_ISLNK(i.external_attr >> 16):
                sys.exit('The zip has a link in it: %r. Nothing was added.' % name)
            if i.is_dir():
                continue
            files.append((parts, i))
            size += i.file_size
        if len(files) > max_files or size > max_bytes:
            sys.exit('The zip holds more than a plugin should: %d files, %d MB.'
                     % (len(files), size // 2**20))
        tops = {p[0] for p, _ in files}
        skip = 0
        if not any(p == ['plugin.json'] for p, _ in files):
            skip = 1
            if len(tops) != 1 or not any(p[1:] == ['plugin.json'] for p, _ in files):
                sys.exit('There is no plugin.json at the top of the zip, or in the one folder it '
                         'holds.')
        for parts, i in files:
            parts = parts[skip:]
            if any(p in ('.git', '.venv', 'venv', '__pycache__') for p in parts[:-1]):
                continue
            path = Path(target, *parts)
            path.parent.mkdir(parents=True, exist_ok=True)
            with z.open(i) as a, open(path, 'xb') as b:
                shutil.copyfileobj(a, b)

try:
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))
except (OSError, RuntimeError, NotImplementedError, ValueError, zipfile.BadZipFile) as e:
    sys.exit('The zip could not be unpacked: %s' % e)
)PY";

bool leftBehind(const QFileInfo &fi) {
    static const QStringList names{QStringLiteral(".git"), QStringLiteral(".venv"),
                                   QStringLiteral("venv"), QStringLiteral("__pycache__")};
    return names.contains(fi.fileName()) || fi.fileName() == QLatin1String(".DS_Store");
}

struct Copier {
    int files = 0;
    qint64 bytes = 0;
    QString error;

    bool copy(const QString &from, const QString &to) {
        if (!QDir().mkpath(to)) {
            error = tr("Cannot make the folder %1.").arg(QDir::toNativeSeparators(to));
            return false;
        }
        const auto all = QDir(from).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                                  QDir::NoDotAndDotDot);
        for (const QFileInfo &fi : all) {
            if (leftBehind(fi)) continue;
            const QString there = to + "/" + fi.fileName();
            // What it points at may be anywhere, and gone tomorrow.
            if (fi.isSymLink()) {
                error = tr("%1 is a link. A plugin that is added has to hold its own files; Link "
                           "Folder uses one where it is.")
                            .arg(QDir::toNativeSeparators(fi.filePath()));
                return false;
            }
            if (fi.isDir()) {
                if (!copy(fi.filePath(), there)) return false;
                continue;
            }
            bytes += fi.size();
            if (++files > kMaxFiles || bytes > kMaxBytes) {
                error = tr("%1 holds more than a plugin should.").arg(QDir::toNativeSeparators(from));
                return false;
            }
            QFile f(fi.filePath());
            if (!f.copy(there)) {
                error = tr("Cannot copy %1: %2")
                            .arg(QDir::toNativeSeparators(fi.filePath()), f.errorString());
                return false;
            }
            // Or Windows won't let an update take a read-only one away.
            QFile::setPermissions(there, QFile::permissions(there) | QFile::ReadOwner |
                                             QFile::WriteOwner | QFile::ReadUser | QFile::WriteUser);
        }
        return true;
    }
};

bool drop(const QString &dir) { return !QFileInfo::exists(dir) || QDir(dir).removeRecursively(); }

QString inUse(const QString &dir) {
    return tr("Cannot replace %1. If the plugin was just closed, wait a moment and try again.")
        .arg(QDir::toNativeSeparators(dir));
}

bool isPython(const QString &path) {
    const QFileInfo fi(path);  // follows a link: a base Python that has gone is seen
    return fi.isFile() && fi.isExecutable();
}

// The folder of the Python a venv was made from is in its pyvenv.cfg. On
// Windows the venv's own python.exe is there without it, and doesn't start.
bool baseIsThere(const QString &venv) {
    QFile f(venv + "/pyvenv.cfg");
    if (!f.open(QIODevice::ReadOnly)) return false;
    for (const QByteArray &line : f.readAll().split('\n')) {
        const int eq = line.indexOf('=');
        if (eq > 0 && line.left(eq).trimmed() == "home")
            return QFileInfo(QString::fromUtf8(line.mid(eq + 1).trimmed())).isDir();
    }
    return false;
}

}  // namespace

QVector<PluginManifest> PluginStore::installed() const {
    QVector<PluginManifest> out;
    for (const QString &id : QDir(root_).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!PluginManifest::isValidId(id) || !QFileInfo(appDir(id)).isDir()) continue;
        const PluginManifest m = PluginManifest::load(appDir(id), nullptr);
        if (m.isValid() && m.id == id) out << m;
    }
    std::sort(out.begin(), out.end(), [](const PluginManifest &a, const PluginManifest &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return out;
}

PluginStore::Staged PluginStore::stage(const QString &from, const QString &python,
                                       QString *error) const {
    const auto bad = [error](const QString &why) {
        if (error) *error = why;
        return Staged();
    };
    if (error) error->clear();
    const QFileInfo source(from);
    if (source.isDir()) {
        // Before copying what may be someone's home folder.
        QString why;
        if (!PluginManifest::load(from, &why).isValid()) return bad(why);
        if ((root_ + "/").startsWith(source.absoluteFilePath() + "/"))
            return bad(tr("%1 holds pybenchide's own plugins.").arg(QDir::toNativeSeparators(from)));
    } else if (!source.isFile()) {
        return bad(tr("There is no %1.").arg(QDir::toNativeSeparators(from)));
    }
    if (!QDir().mkpath(root_))
        return bad(tr("Cannot make the folder %1.").arg(QDir::toNativeSeparators(root_)));
    Staged s;
    // Beside where it is going, so that a rename puts it there. No plugin's id
    // starts with a dot.
    s.holder = std::make_shared<QTemporaryDir>(root_ + "/.adding-XXXXXX");
    if (!s.holder->isValid()) return bad(s.holder->errorString());
    const QString app = s.holder->filePath("app");
    if (source.isDir()) {
        Copier c;
        if (!c.copy(source.absoluteFilePath(), app)) return bad(c.error);
    } else {
        QDir().mkpath(app);
        QProcess p;
        p.setWorkingDirectory(s.holder->path());
        p.start(python, {QStringLiteral("-I"), QStringLiteral("-X"), QStringLiteral("utf8"),
                         QStringLiteral("-c"), QString::fromUtf8(kUnzip), source.absoluteFilePath(),
                         app, QString::number(kMaxFiles), QString::number(kMaxBytes)});
        if (!p.waitForStarted(10000))
            return bad(tr("A zip is unpacked with Python, and %1 did not start: %2")
                           .arg(python, p.errorString()));
        if (!p.waitForFinished(60000)) {
            p.kill();
            p.waitForFinished(2000);
            return bad(tr("Unpacking the zip took too long."));
        }
        if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
            const QString said = QString::fromUtf8(p.readAllStandardError()).trimmed();
            return bad(said.isEmpty() ? tr("The zip could not be unpacked.")
                                      : said.section(QLatin1Char('\n'), -1).left(400));
        }
    }
    QString why;
    s.plugin = PluginManifest::load(app, &why);
    if (!s.plugin.isValid()) return bad(why);
    return s;
}

bool PluginStore::commit(const Staged &staged, QString *error) const {
    const QString app = appDir(staged.plugin.id), old = app + ".old";
    const auto bad = [error](const QString &why) {
        if (error) *error = why;
        return false;
    };
    if (!staged.isValid()) return bad(tr("There is nothing to add."));
    if (!QDir().mkpath(QFileInfo(app).absolutePath()) || !drop(old)) return bad(inUse(old));
    const bool had = QFileInfo::exists(app);
    if (had && !QDir().rename(app, old)) return bad(inUse(app));
    if (!QDir().rename(staged.plugin.dir, app)) {
        if (had) QDir().rename(old, app);
        return bad(inUse(app));
    }
    drop(old);  // if not now, then at the next update
    return true;
}

bool PluginStore::remove(const QString &id, bool withData, QString *error) const {
    // The id is a folder about to be deleted: never "" or "..".
    if (!PluginManifest::isValidId(id)) return false;
    // app/ last: while it is there the plugin is still listed, and this can
    // be tried again.
    QStringList dirs{venvDir(id), venvDir(id) + ".old", appDir(id) + ".old"};
    if (withData) dirs << dataDir(id);
    dirs << appDir(id);
    for (const QString &d : std::as_const(dirs))
        if (!drop(d)) {
            if (error) *error = inUse(d);
            return false;
        }
    QDir(root_).rmdir(id);  // only if it is empty
    return true;
}

PluginStore::Env PluginStore::env(const PluginManifest &plugin) const {
    Env e;
    // Its author's, for a linked one. Adding leaves them behind.
    for (const char *name : {".venv", "venv"}) {
        const QString py = projectsetup::venvPython(plugin.dir, QString::fromLatin1(name));
        if (!isPython(py)) continue;
        e.state = Env::Ready;
        e.python = py;
        e.own = true;
        return e;
    }
    if (plugin.requires_.isEmpty()) {
        e.state = Env::NotNeeded;
        return e;
    }
    const QString venv = venvDir(plugin.id);
    QFile f(venv + "/" + kStamp);
    if (!f.open(QIODevice::ReadOnly)) return e;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    const QString py = projectsetup::venvPython(QFileInfo(venv).absolutePath(), "venv");
    if (o.value("requires").toArray() != QJsonArray::fromStringList(plugin.requires_) ||
        !plugin.allowsPython(o.value("python").toString())) {
        e.state = Env::Changed;
    } else if (!isPython(py) || !baseIsThere(venv)) {
        e.state = Env::Broken;
    } else {
        e.state = Env::Ready;
        e.python = py;
    }
    return e;
}

QString PluginStore::describe(const Env &env) {
    switch (env.state) {
    case Env::NotNeeded: return tr("None needed");
    case Env::Ready: return env.own ? tr("The venv in its folder") : tr("Installed");
    case Env::Missing: return tr("Not installed yet");
    case Env::Changed: return tr("Need updating: plugin.json has changed");
    case Env::Broken: return tr("Need rebuilding: their Python has gone");
    }
    return QString();
}

bool PluginStore::beginVenv(const QString &id, QString *error) const {
    const QString venv = venvDir(id), old = venv + ".old";
    if (!QDir().mkpath(QFileInfo(venv).absolutePath())) {
        if (error) *error = tr("Cannot make the folder %1.").arg(QDir::toNativeSeparators(venv));
        return false;
    }
    if (!QFileInfo::exists(venv)) return true;
    // An unfinished one isn't worth keeping, and .old may be the good one.
    if (!QFileInfo::exists(venv + "/" + kStamp)) {
        if (drop(venv)) return true;
    } else if (drop(old) && QDir().rename(venv, old)) {
        return true;
    }
    if (error) *error = inUse(venv);
    return false;
}

QVector<QStringList> PluginStore::steps(const PluginManifest &plugin, const QString &python) const {
    const QString venv = venvDir(plugin.id);
    const QString py = projectsetup::venvPython(QFileInfo(venv).absolutePath(), "venv");
    return {{python, QStringLiteral("-m"), QStringLiteral("venv"), venv},
            // --prefer-binary: an older cryptography that has a wheel for this
            // machine, rather than a newer one that needs a Rust compiler.
            QStringList{py, QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"),
                        QStringLiteral("--prefer-binary")} +
                plugin.requires_};
}

bool PluginStore::finishVenv(const PluginManifest &plugin, const QString &pythonVersion,
                             QString *error) const {
    const QString venv = venvDir(plugin.id);
    QSaveFile f(venv + "/" + kStamp);
    const QByteArray text =
        QJsonDocument(QJsonObject{{"plugin", plugin.version},
                                  {"python", pythonVersion},
                                  {"requires", QJsonArray::fromStringList(plugin.requires_)}})
            .toJson();
    if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size() || !f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    drop(venv + ".old");
    return true;
}

void PluginStore::abandonVenv(const QString &id) const {
    const QString venv = venvDir(id), old = venv + ".old";
    // Windows keeps a file for a moment after the process that had it was
    // killed. Given up on at once, the old venv stayed at .old, and a plugin
    // that nothing had changed asked for its packages again.
    QElapsedTimer t;
    t.start();
    while (!(drop(venv) && (!QFileInfo::exists(old) || QDir().rename(old, venv))) && t.elapsed() < 5000)
        QThread::msleep(50);
}
