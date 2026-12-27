// src/editorfolds.cpp
#include "editorfolds.h"

#include "aced/document.h"
#include "acedqt/editorwidget.h"

namespace editorfolds {

QVector<int> closed(const acedqt::EditorWidget *ed) {
    QVector<int> rows;
    const int n = ed->document()->lineCount();
    for (int r = 0; r < n; ++r)
        if (ed->isFolded(r)) rows.append(r);
    return rows;
}

void close(acedqt::EditorWidget *ed, const QVector<int> &rows) {
    for (int r : rows) ed->foldRow(r);
}

QVector<Header> headers(const acedqt::EditorWidget *ed) {
    QVector<Header> out;
    for (int r : closed(ed)) out.append({r, ed->document()->line(r)});
    return out;
}

void close(acedqt::EditorWidget *ed, const QVector<Header> &headers) {
    // How far a header is looked for. Two "else:" further apart than this are
    // more likely to be two different ones.
    constexpr int kReach = 500;
    const int n = ed->document()->lineCount();
    int shift = 0;  // what moved one fold has usually moved those below it
    for (const Header &h : headers) {
        const int from = h.row + shift;
        for (int d = 0; d <= kReach; ++d) {
            const auto take = [&](int r) {
                if (r < 0 || r >= n || ed->document()->line(r) != h.text) return false;
                if (!ed->foldRow(r)) return false;
                shift = r - h.row;
                return true;
            };
            if (take(from + d) || (d > 0 && take(from - d))) break;
        }
    }
}

}  // namespace editorfolds
