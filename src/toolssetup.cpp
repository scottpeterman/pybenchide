// src/toolssetup.cpp
#include "toolssetup.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QVersionNumber>

#include "projectsetup.h"

namespace toolssetup {

namespace {
const QVersionNumber kOldest(3, 10);
const QVersionNumber kTestedFrom(3, 11);
const QVersionNumber kTestedTo(3, 13);

QVersionNumber minorOf(const QString &version) {
    const QVersionNumber v = QVersionNumber::fromString(version);
    return v.segmentCount() < 2 ? QVersionNumber()
                                : QVersionNumber(v.majorVersion(), v.minorVersion());
}

QString tr(const char *s) { return QCoreApplication::translate("toolssetup", s); }
}  // namespace

Tier tierFor(const QString &version) {
    const QVersionNumber v = minorOf(version);
    if (v.isNull()) return Tier::Unknown;
    if (v < kOldest) return Tier::TooOld;
    return v < kTestedFrom || v > kTestedTo ? Tier::Untested : Tier::Tested;
}

QString tierNote(Tier tier, const QString &version) {
    switch (tier) {
    case Tier::Unknown:
        return tr("did not answer");
    case Tier::TooOld:
        return tr("too old: %1 or newer is needed").arg(kOldest.toString());
    case Tier::Untested:
        return minorOf(version) > kTestedTo ? tr("newer than pybenchide has been tested with")
                                            : tr("older than pybenchide has been tested with");
    case Tier::Tested:
        break;
    }
    return QString();
}

int preferred(const QVector<QString> &versions) {
    int best = -1;
    // Tested over Untested, then the newer version.
    const auto better = [&](int a, int b) {
        const Tier ta = tierFor(versions[a]), tb = tierFor(versions[b]);
        if (ta != tb) return ta == Tier::Tested;
        return QVersionNumber::fromString(versions[a]) > QVersionNumber::fromString(versions[b]);
    };
    for (int i = 0; i < versions.size(); ++i) {
        const Tier t = tierFor(versions[i]);
        if (t != Tier::Tested && t != Tier::Untested) continue;
        if (best < 0 || better(i, best)) best = i;
    }
    return best;
}

QString venvDir(const QString &settingsPath) {
    return QDir(QFileInfo(settingsPath).absolutePath()).filePath(QStringLiteral("tools"));
}

QString homeRelative(const QString &path) {
    const QString clean = QDir::cleanPath(path);
    const QString home = QDir::cleanPath(QDir::homePath());
    if (home.size() > 1 && clean.startsWith(home + QLatin1Char('/')))
        return QLatin1Char('~') + clean.mid(home.size());
    return clean;
}

QVector<QStringList> steps(const QString &python, const QString &dir) {
    const QFileInfo fi(dir);
    const QString py = projectsetup::venvPython(fi.absolutePath(), fi.fileName());
    QStringList make{python, QStringLiteral("-m"), QStringLiteral("venv")};
    if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral("pyvenv.cfg"))))
        make << QStringLiteral("--clear");
    make << dir;
    return {
        make,
        {py, QStringLiteral("-m"), QStringLiteral("pip"), QStringLiteral("install"),
         QStringLiteral("debugpy"), QStringLiteral("jedi-language-server"),
         QStringLiteral("ruff")},
        // A real import, not find_spec: a package that installed but cannot
        // load on this Python has to fail here, not at the first Debug.
        {py, QStringLiteral("-c"),
         QStringLiteral("import debugpy, jedi_language_server.cli, ruff; print('debugpy, "
                        "jedi-language-server and ruff are ready')")},
    };
}

}  // namespace toolssetup
