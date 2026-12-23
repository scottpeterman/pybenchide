// src/runargs.cpp
#include "runargs.h"

#include <QDir>
#include <QProcess>

namespace runargs {

QStringList split(const QString &text) {
    QString out;
    bool quoted = false, start = true;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('"')) {
            // splitCommand() reads three in a row as one literal quote, so
            // only what is left over of a run opens or closes.
            qsizetype n = 1;
            while (i + n < text.size() && text.at(i + n) == c) ++n;
            if (n % 3 == 1) quoted = !quoted;
            out += QString(n, c);
            i += n - 1;
            start = false;
            continue;
        }
        if (c == QLatin1Char('~') && start && !quoted) {
            const QChar next = i + 1 < text.size() ? text.at(i + 1) : QChar(QLatin1Char(' '));
            bool home = next.isSpace() || next == QLatin1Char('/');
#ifdef Q_OS_WIN
            home = home || next == QLatin1Char('\\');
#endif
            if (home) {
                // Quoted: a home folder can have a space in it.
                out += QLatin1Char('"') + QDir::toNativeSeparators(QDir::homePath()) +
                       QLatin1Char('"');
                start = false;
                continue;
            }
        }
        start = !quoted && c.isSpace();
        out += c;
    }
    return QProcess::splitCommand(out);
}

}  // namespace runargs
