// src/packages.cpp
#include "packages.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>

#include "runargs.h"

namespace packages {

namespace {
// Before the JSON, since a sitecustomize or a .pth file can print too.
const char kMark[] = "@@pybenchide-packages ";
}  // namespace

QString normalized(const QString &name) {
    static const QRegularExpression run(QStringLiteral("[-_.]+"));
    return QString(name).replace(run, QStringLiteral("-")).toLower();
}

const Package *Listing::find(const QString &name) const {
    const QString want = normalized(name);
    for (const Package &p : all)
        if (normalized(p.name) == want) return &p;
    return nullptr;
}

QString listScript() {
    // Without the folder it is run in on sys.path: a json.py in a project
    // must not be what is imported here.
    return QStringLiteral(R"PY(
import sys
sys.path[:] = [p for p in sys.path if p]
import json, os, re, sysconfig
try:
    from importlib import metadata, util
except ImportError:
    sys.exit("needs Python 3.8 or newer, and this is " + sys.version.split()[0])
norm = lambda n: re.sub(r"[-_.]+", "-", n).lower()
found = {}
for d in metadata.distributions():
    try:
        name, version = d.metadata["Name"], d.version
        if not name or norm(name) in found:
            continue
        editable = ""
        direct = d.read_text("direct_url.json")
        if direct:
            direct = json.loads(direct)
            if direct.get("dir_info", {}).get("editable"):
                editable = direct.get("url", "")
        needs = []
        for r in d.requires or ():
            r, _, when = r.partition(";")
            m = re.match(r"\s*([A-Za-z0-9][\w.-]*)", r)
            if m and "extra" not in when:
                needs.append(norm(m.group(1)))
        found[norm(name)] = {"name": name, "version": version or "", "editable": editable,
                             "summary": d.metadata["Summary"] or "", "needs": needs}
    except Exception as e:
        sys.stderr.write("%s: %r\n" % (getattr(d, "_path", d), e))
conda = os.path.isdir(os.path.join(sys.prefix, "conda-meta"))
print()
print("@@MARK@@" + json.dumps({
    "version": sys.version.split()[0], "executable": sys.executable,
    "environment": conda or sys.prefix != sys.base_prefix,
    "managed": sys.prefix == sys.base_prefix and os.path.exists(
        os.path.join(sysconfig.get_path("stdlib"), "EXTERNALLY-MANAGED")),
    "pip": util.find_spec("pip") is not None, "packages": list(found.values())}))
)PY").replace(QLatin1String("@@MARK@@"), QLatin1String(kMark));
}

Listing parseListing(const QByteArray &output) {
    Listing l;
    const qsizetype at = output.lastIndexOf(kMark);
    const QByteArray json = at < 0 ? QByteArray() : output.mid(at + qsizetype(sizeof kMark) - 1).split('\n').first();
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    if (o.isEmpty()) {
        l.error = QStringLiteral("is not a working Python");
        return l;
    }
    l.version = o.value("version").toString();
    l.executable = o.value("executable").toString();
    l.environment = o.value("environment").toBool();
    l.managed = o.value("managed").toBool();
    l.hasPip = o.value("pip").toBool();
    QHash<QString, QStringList> neededBy;
    const QJsonArray all = o.value("packages").toArray();
    for (const QJsonValue &v : all) {
        const QJsonObject p = v.toObject();
        for (const QJsonValue &n : p.value("needs").toArray())
            if (QStringList &by = neededBy[n.toString()]; !by.contains(p.value("name").toString()))
                by << p.value("name").toString();
        l.all << Package{p.value("name").toString(), p.value("version").toString(),
                         p.value("summary").toString().simplified(), p.value("editable").toString(), {}};
    }
    for (Package &p : l.all) {
        p.neededBy = neededBy.value(normalized(p.name));
        p.neededBy.removeAll(p.name);  // some name themselves, for their extras
        p.neededBy.sort(Qt::CaseInsensitive);
    }
    std::sort(l.all.begin(), l.all.end(), [](const Package &a, const Package &b) {
        return normalized(a.name) < normalized(b.name);
    });
    return l;
}

Tool toolFor(const Listing &l, const QString &python, const QString &uv) {
    Tool t;
    t.python = python;
    t.uv = uv;
    if (l.hasPip) t.kind = Tool::Pip;
    else if (!uv.isEmpty()) t.kind = Tool::Uv;
    return t;
}

namespace {
QStringList command(const Tool &t, const char *verb) {
    if (t.kind == Tool::Pip) return {t.python, "-m", "pip", QString::fromLatin1(verb)};
    if (t.kind == Tool::Uv) return {t.uv, "pip", QString::fromLatin1(verb), "--python", t.python};
    return {};
}
}  // namespace

QStringList outdatedCommand(const Tool &t) {
    QStringList c = command(t, "list");
    if (c.isEmpty()) return c;
    c << "--outdated" << "--format" << "json";
    if (t.kind == Tool::Pip) c << "--disable-pip-version-check";
    return c;
}

QHash<QString, QString> parseOutdated(const QByteArray &json, bool *ok) {
    QHash<QString, QString> out;
    const QJsonDocument doc = QJsonDocument::fromJson(json.trimmed());
    if (ok) *ok = doc.isArray();
    for (const QJsonValue &v : doc.array())
        if (const QString latest = v.toObject().value("latest_version").toString(); !latest.isEmpty())
            out.insert(normalized(v.toObject().value("name").toString()), latest);
    return out;
}

QStringList installArguments(const QString &typed) {
    static const QRegularExpression pasted(QStringLiteral(
        "\\A\\s*(?:\\$\\s*)?(?:(?:python|py)[\\d.]*\\s+-m\\s+)?(?:uv\\s+)?pip[\\d.]*\\s+install(?:\\s+|\\z)"));
    return runargs::split(QString(typed).remove(pasted));
}

QStringList installCommand(const Tool &t, const QStringList &what, bool upgrade) {
    QStringList c = command(t, "install");
    if (c.isEmpty() || what.isEmpty()) return {};
    if (upgrade) c << "--upgrade";
    return c + what;
}

QStringList uninstallCommand(const Tool &t, const QStringList &names) {
    QStringList c = command(t, "uninstall");
    if (c.isEmpty() || names.isEmpty()) return {};
    if (t.kind == Tool::Pip) c << "-y";
    return c + names;
}

}  // namespace packages
