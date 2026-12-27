// src/filereplace.cpp
#include "filereplace.h"

#include <algorithm>
#include <utility>

namespace filereplace {

QVector<int> offsets(const QByteArray &text, const QVector<Spot> &spots) {
    // Lines end where aced::splitLines() ends them: \n, \r\n, or a lone \r.
    QVector<int> starts{0};
    for (int i = 0; i < text.size(); ++i) {
        const char c = text.at(i);
        if (c == '\n' || (c == '\r' && (i + 1 >= text.size() || text.at(i + 1) != '\n')))
            starts.append(i + 1);
    }
    const int bom = text.startsWith("\xEF\xBB\xBF") ? 3 : 0;
    QVector<int> out;
    out.reserve(spots.size());
    for (const Spot &s : spots) {
        int o = -1;
        if (s.at.row >= 0 && s.at.row < starts.size() && s.at.column >= 0) {
            o = starts[s.at.row] + s.at.column + (s.at.row == 0 ? bom : 0);
            if (text.mid(o, s.was.size()) != s.was || o + s.was.size() > text.size()) o = -1;
        }
        out.append(o);
    }
    return out;
}

bool replace(QByteArray *text, const QVector<Spot> &spots, const QByteArray &to) {
    const QVector<int> at = offsets(*text, spots);
    QVector<std::pair<int, int>> cuts;  // offset, length
    for (int i = 0; i < at.size(); ++i) {
        if (at[i] < 0) return false;
        cuts.append({at[i], int(spots[i].was.size())});
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    // Built once, front to back: ten thousand replacements in one file would
    // otherwise move its tail ten thousand times.
    QByteArray out;
    out.reserve(text->size() + cuts.size() * std::max<qsizetype>(0, to.size()));
    int from = 0;
    for (const auto &[o, n] : cuts) {
        if (o < from) return false;
        out.append(text->constData() + from, o - from);
        out.append(to);
        from = o + n;
    }
    out.append(text->constData() + from, text->size() - from);
    *text = out;
    return true;
}

}  // namespace filereplace
