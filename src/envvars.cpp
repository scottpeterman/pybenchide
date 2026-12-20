// src/envvars.cpp
#include "envvars.h"

#include <QFile>
#include <QRegularExpression>
#include <QStringDecoder>

namespace envvars {

bool isValidName(const QString &name) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    return re.match(name).hasMatch();
}

namespace {

// One line, already known not to be blank or a comment. False if it is not
// an assignment.
bool parseLine(QString line, QString *key, QString *value) {
    line = line.trimmed();
    if (line.startsWith(QLatin1String("export ")) || line.startsWith(QLatin1String("export\t")))
        line = line.mid(7).trimmed();
    const int eq = int(line.indexOf(QLatin1Char('=')));
    if (eq <= 0) return false;
    const QString k = line.left(eq).trimmed();
    if (!isValidName(k)) return false;
    QString v = line.mid(eq + 1).trimmed();

    if (v.startsWith(QLatin1Char('"'))) {
        // Up to the closing quote that is not escaped; anything after it
        // (a comment) is ignored.
        QString out;
        bool closed = false;
        for (int i = 1; i < v.size(); ++i) {
            const QChar c = v.at(i);
            if (c == QLatin1Char('\\') && i + 1 < v.size()) {
                const QChar n = v.at(++i);
                if (n == QLatin1Char('n')) out += QLatin1Char('\n');
                else if (n == QLatin1Char('t')) out += QLatin1Char('\t');
                else if (n == QLatin1Char('r')) out += QLatin1Char('\r');
                else out += n;  // \" \\ and anything else: the character itself
                continue;
            }
            if (c == QLatin1Char('"')) {
                closed = true;
                break;
            }
            out += c;
        }
        if (!closed) return false;  // a value over several lines: not supported
        v = out;
    } else if (v.startsWith(QLatin1Char('\''))) {
        const int end = int(v.indexOf(QLatin1Char('\''), 1));
        if (end < 0) return false;
        v = v.mid(1, end - 1);
    } else {
        // Unquoted: a comment starts at a # with whitespace before it, so
        // PASSWORD=abc#123 keeps its #.
        static const QRegularExpression comment(QStringLiteral("\\s#"));
        const QRegularExpressionMatch m = comment.match(v);
        if (m.hasMatch()) v = v.left(m.capturedStart()).trimmed();
    }
    *key = k;
    *value = v;
    return true;
}

void put(Vars *vars, const QString &k, const QString &v) {
    for (auto &p : *vars)
        if (p.first == k) {
            p.second = v;
            return;
        }
    vars->append({k, v});
}

}  // namespace

Parsed parse(const QString &text) {
    Parsed out;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines.at(i);
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (i == 0 && line.startsWith(QChar(0xfeff))) line.remove(0, 1);  // a BOM
        const QString t = line.trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1Char('#'))) continue;
        QString k, v;
        if (parseLine(line, &k, &v))
            put(&out.vars, k, v);
        else
            out.warnings << QStringLiteral("line %1: not KEY=VALUE").arg(i + 1);
    }
    return out;
}

bool readFile(const QString &path, Parsed *out, QString *error) {
    QFile f(path);
    if (!f.exists()) {
        if (error) *error = QStringLiteral("no such file");
        return false;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    *out = parse(QString::fromUtf8(f.readAll()));
    return true;
}

Parsed parseLines(const QStringList &lines) { return parse(lines.join(QLatin1Char('\n'))); }

bool resolve(const QStringList &typed, const QString &envFile, const QString &envFileShown,
             Resolved *out, QString *error) {
    *out = {};
    QStringList from;  // parallel to out->vars
    if (!envFile.isEmpty()) {
        Parsed file;
        QString why;
        if (!readFile(envFile, &file, &why)) {
            if (error) *error = QStringLiteral("env file %1: %2").arg(envFileShown, why);
            return false;
        }
        for (const QString &w : file.warnings)
            out->warnings << QStringLiteral("%1, %2").arg(envFileShown, w);
        for (const auto &p : file.vars) {
            put(&out->vars, p.first, p.second);
            from << envFileShown;
        }
    }
    const Parsed own = parseLines(typed);
    for (const QString &w : own.warnings)
        out->warnings << QStringLiteral("Environment, %1").arg(w);
    for (const auto &p : own.vars) {
        int at = -1;
        for (int i = 0; i < out->vars.size(); ++i)
            if (out->vars.at(i).first == p.first) at = i;
        if (at >= 0) {
            out->vars[at].second = p.second;
            from[at].clear();  // typed in the configuration, over the file's
        } else {
            out->vars.append(p);
            from << QString();
        }
    }
    for (int i = 0; i < out->vars.size(); ++i)
        out->sources << (from.at(i).isEmpty()
                             ? out->vars.at(i).first
                             : QStringLiteral("%1 (from %2)").arg(out->vars.at(i).first, from.at(i)));
    return true;
}

QStringList toAssignments(const Vars &vars) {
    QStringList out;
    for (const auto &p : vars) out << p.first + QLatin1Char('=') + p.second;
    return out;
}

}  // namespace envvars
