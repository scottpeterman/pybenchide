// src/pluginmanifest.cpp
#include "pluginmanifest.h"

#include "filetypes.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <QVersionNumber>

namespace {

QString tr(const char *text) { return QCoreApplication::translate("PluginManifest", text); }

// One ">=3.10" or "<3.14"; nothing else is understood, and what isn't is
// refused rather than guessed at.
const QRegularExpression &pythonClause() {
    static const QRegularExpression re(QStringLiteral("^\\s*(>=|<)\\s*(\\d+(?:\\.\\d+){0,2})\\s*$"));
    return re;
}

bool oneLine(const QString &s) {
    for (const QChar c : s)
        if (c.category() == QChar::Other_Control || c == QChar::LineSeparator ||
            c == QChar::ParagraphSeparator)
            return false;
    return true;
}

}  // namespace

QString PluginManifest::mainPath() const { return QDir(dir).filePath(main); }

bool PluginManifest::isValidId(const QString &id) {
    static const QRegularExpression ok(QStringLiteral("\\A[a-z0-9][a-z0-9_-]{0,63}\\z"));
    // Names Windows keeps for devices, whatever folder they are in.
    static const QRegularExpression device(QStringLiteral("\\A(con|prn|aux|nul|com\\d|lpt\\d)\\z"));
    return ok.match(id).hasMatch() && !device.match(id).hasMatch();
}

bool PluginManifest::allowsPython(const QString &version) const {
    const QVersionNumber have = QVersionNumber::fromString(version);
    if (python.isEmpty()) return true;
    for (const QString &clause : python.split(QLatin1Char(','))) {
        const auto m = pythonClause().match(clause);
        if (!m.hasMatch()) return false;
        const QVersionNumber want = QVersionNumber::fromString(m.captured(2));
        // Normalized, or 3.10.0 would be newer than 3.10.
        const int order = QVersionNumber::compare(have.normalized(), want.normalized());
        if (m.captured(1) == QLatin1String("<") ? order >= 0 : order < 0) return false;
    }
    return true;
}

bool PluginManifest::canOpen(const QString &path) const {
    filetypes::Map map;
    for (const QString &p : opens) map.insert(p, id);
    return !filetypes::valueFor(path, map).isEmpty();
}

PluginManifest PluginManifest::load(const QString &dir, QString *error) {
    const auto bad = [error](const QString &why) {
        if (error) *error = why;
        return PluginManifest();
    };
    if (error) error->clear();
    const QString root = QDir(dir).absolutePath();
    QFile f(QDir(root).filePath(QStringLiteral("plugin.json")));
    if (!f.open(QIODevice::ReadOnly))
        return bad(tr("There is no plugin.json that can be read in %1.").arg(root));
    if (f.size() > 256 * 1024) return bad(tr("plugin.json is too large to be one."));
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parse);
    if (!doc.isObject())
        return bad(tr("plugin.json is not a JSON object: %1.").arg(parse.errorString()));
    const QJsonObject o = doc.object();

    PluginManifest m;
    m.dir = root;
    // First: the rest may mean something else in another version.
    const QJsonValue protocol = o.value("protocol");
    if (!protocol.isDouble() || protocol.toInt() < 1)
        return bad(tr("plugin.json doesn't say which \"protocol\" it was written for (1)."));
    if (protocol.toInt() > kProtocol)
        return bad(tr("This plugin needs a newer pybenchide: it uses protocol %1, and this one "
                      "speaks %2.").arg(protocol.toInt()).arg(kProtocol));
    // Next, for the same reason: what follows may lean on something newer.
    const QJsonValue app = o.value("pybenchide");
    if (!app.isUndefined()) {
        static const QRegularExpression least(
            QStringLiteral("\\A\\s*>=\\s*(\\d+(?:\\.\\d+){0,2})\\s*\\z"));
        const auto want = least.match(app.toString());
        if (!want.hasMatch())
            return bad(tr("The \"pybenchide\" in plugin.json has to be like \">=0.9.4\"."));
        m.pybenchide = want.captured(1);
        const QString have = QStringLiteral(PYBENCHIDE_VERSION);
        if (QVersionNumber::compare(QVersionNumber::fromString(have).normalized(),
                                    QVersionNumber::fromString(m.pybenchide).normalized()) < 0)
            return bad(tr("This plugin needs pybenchide %1 or newer, and this is %2.")
                           .arg(m.pybenchide, have));
    }
    m.id = o.value("id").toString();
    if (!isValidId(m.id))
        return bad(tr("The \"id\" in plugin.json has to be lower-case letters, digits, - and _, "
                      "at most 64, and not a name Windows reserves."));
    m.name = o.value("name").toString().trimmed();
    if (m.name.isEmpty() || m.name.size() > 60 || !oneLine(m.name))
        return bad(tr("The \"name\" in plugin.json has to be one line of at most 60 characters."));
    m.version = o.value("version").toString().trimmed();
    if (m.version.isEmpty() || m.version.size() > 40 || !oneLine(m.version))
        return bad(tr("plugin.json has no usable \"version\"."));
    m.description = o.value("description").toString().simplified().left(300);
    const QUrl home(o.value("homepage").toString(), QUrl::StrictMode);
    if (home.isValid() && !home.host().isEmpty() &&
        (home.scheme() == QLatin1String("https") || home.scheme() == QLatin1String("http")))
        m.homepage = home.toString();

    m.main = o.value("main").toString();
    const QFileInfo script(m.mainPath());
    if (m.main.isEmpty() || !m.main.endsWith(QLatin1String(".py")) || !script.isFile())
        return bad(tr("The \"main\" in plugin.json has to be a .py file in the plugin's folder."));
    // After links are followed, so neither ".." nor a link leads out.
    if (QDir::isAbsolutePath(m.main) ||
        !script.canonicalFilePath().startsWith(QFileInfo(root).canonicalFilePath() + "/"))
        return bad(tr("The \"main\" in plugin.json is outside the plugin's folder."));

    m.python = o.value("python").toString().trimmed();
    if (!m.python.isEmpty())
        for (const QString &clause : m.python.split(QLatin1Char(',')))
            if (!pythonClause().match(clause).hasMatch())
                return bad(tr("The \"python\" in plugin.json has to be like \">=3.10\" or "
                              "\">=3.10,<3.14\"."));

    const QJsonValue opens = o.value("opens");
    if (!opens.isUndefined() && (!opens.isArray() || opens.toArray().size() > 50))
        return bad(tr("The \"opens\" in plugin.json has to be a list, of at most 50."));
    for (const QJsonValue &v : opens.toArray()) {
        const QString p = v.toString().trimmed();
        if (p.isEmpty() || p.size() > 100 || !oneLine(p) || p.contains(QLatin1Char('/')) ||
            p.contains(QLatin1Char('\\')))
            return bad(tr("The \"opens\" in plugin.json has something that is not a file name or "
                          "a wildcard: \"%1\".").arg(p.left(100)));
        m.opens << p;
    }

    const QJsonValue req = o.value("requires");
    if (!req.isUndefined() && !req.isArray())
        return bad(tr("The \"requires\" in plugin.json has to be a list."));
    for (const QJsonValue &v : req.toArray()) {
        const QString r = v.toString().trimmed();
        // "--index-url ..." in the list would be an option to pip.
        if (r.isEmpty() || r.startsWith(QLatin1Char('-')) || !oneLine(r))
            return bad(tr("The \"requires\" in plugin.json has something that is not a package: "
                          "\"%1\".").arg(r));
        m.requires_ << r;
    }
    return m;
}
