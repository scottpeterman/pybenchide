// src/runargs.cpp
#include "runargs.h"

#include <QDir>

namespace runargs {

QStringList split(const QString &text) {
    QStringList out;
    QString arg;
    bool quoted = false;   // inside double quotes
    bool started = false;  // there is an argument, if an empty one
    const auto end = [&] {
        if (started) out << arg;
        arg.clear();
        started = false;
    };
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('"')) {
            qsizetype n = 1;
            while (i + n < text.size() && text.at(i + n) == c) ++n;
            i += n - 1;
            arg += QString(n / 3, c);
            if (n % 3 == 1) quoted = !quoted;
            started = true;
            continue;
        }
        if (quoted) {
            arg += c;
            continue;
        }
        if (c.isSpace()) {
            end();
            continue;
        }
        if (c == QLatin1Char('\'') && (!started || arg.endsWith(QLatin1Char('=')))) {
            const qsizetype close = text.indexOf(c, i + 1);
            if (close > 0) {
                arg += text.mid(i + 1, close - i - 1);
                started = true;
                i = close;
                continue;
            }
        }
        if (c == QLatin1Char('~') && !started) {
            const QChar next = i + 1 < text.size() ? text.at(i + 1) : QChar(QLatin1Char(' '));
            bool home = next.isSpace() || next == QLatin1Char('/');
#ifdef Q_OS_WIN
            home = home || next == QLatin1Char('\\');
#endif
            if (home) {
                arg = QDir::toNativeSeparators(QDir::homePath());
                started = true;
                continue;
            }
        }
        arg += c;
        started = true;
    }
    end();
    return out;
}

}  // namespace runargs
