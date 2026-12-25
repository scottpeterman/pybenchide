// src/filetypes.cpp
#include "filetypes.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

#include "aced/grammar.h"

namespace filetypes {

namespace {

QString match(const QString &name, const Map &map) {
    QString best, mode;
    bool bestExact = false;
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        const QString &p = it.key();
        const bool exact = p.compare(name, Qt::CaseInsensitive) == 0;
        if (!exact) {
            if (bestExact || p.size() <= best.size()) continue;
            const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(p),
                                        QRegularExpression::CaseInsensitiveOption);
            if (!re.match(name).hasMatch()) continue;
        }
        best = p;
        mode = it.value();
        bestExact = exact;
    }
    return mode;
}

}  // namespace

QString valueFor(const QString &path, const Map &map) {
    return match(QFileInfo(path).fileName(), map);
}

QString platformKey() {
#if defined(Q_OS_MACOS)
    return QStringLiteral("mac");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#else
    return QStringLiteral("linux");
#endif
}

QString modeFor(const QString &path, const Map &map) {
    const QString name = QFileInfo(path).fileName();
    static const Map builtIn{{"*.j2", "nunjucks"},     {"*.jinja", "nunjucks"},
                             {"*.jinja2", "nunjucks"}, {"*.pyi", "python"},
                             {"dockerfile.*", "dockerfile"}};
    for (const Map *m : {&map, &builtIn})
        if (const QString mode = match(name, *m); !mode.isEmpty()) return mode;
    return QString::fromStdString(aced::Grammar::modeForFilename(name.toStdString()));
}

QString label(const QString &mode) {
    static const QMap<QString, QString> names{
        {"text", "Plain Text"},      {"c_cpp", "C / C++"},        {"cisco_ios", "Cisco IOS"},
        {"cisco_ios_xr", "Cisco IOS XR"}, {"nunjucks", "Jinja / Nunjucks"},
        {"sh", "Shell"},             {"golang", "Go"},            {"csharp", "C#"},
        {"fsharp", "F#"},            {"javascript", "JavaScript"}, {"typescript", "TypeScript"},
        {"batchfile", "Batch"},      {"powershell", "PowerShell"}, {"makefile", "Makefile"},
        {"json", "JSON"},            {"json5", "JSON5"},          {"yaml", "YAML"},
        {"xml", "XML"},              {"html", "HTML"},            {"css", "CSS"},
        {"sql", "SQL"},              {"mysql", "MySQL"},          {"pgsql", "PostgreSQL"},
        {"toml", "TOML"},            {"ini", "INI"},              {"csv", "CSV"},
        {"tsv", "TSV"},              {"rst", "reStructuredText"}, {"php", "PHP"},
        {"vhdl", "VHDL"},            {"tcl", "Tcl"},              {"svg", "SVG"},
        {"latex", "LaTeX"},          {"objectivec", "Objective-C"}, {"r", "R"}};
    const auto it = names.constFind(mode);
    if (it != names.cend()) return *it;
    QStringList words = mode.split(QLatin1Char('_'), Qt::SkipEmptyParts);
    for (QString &w : words) w[0] = w.at(0).toUpper();
    return words.join(QLatin1Char(' '));
}

QString patternFor(const QString &path) {
    const QString name = QFileInfo(path).fileName();
    const int dot = int(name.lastIndexOf(QLatin1Char('.')));
    return dot > 0 && dot + 1 < name.size() ? QLatin1Char('*') + name.mid(dot).toLower() : name;
}

}  // namespace filetypes
