// src/editorfolds.h
//
// Which folds are closed in an editor, taken out and put back: across a
// reload from disk, and in workspace.json.
#pragma once

#include <QVector>

#include <string>

namespace acedqt {
class EditorWidget;
}

namespace editorfolds {

// Header rows, top down, the ones inside a closed fold included.
QVector<int> closed(const acedqt::EditorWidget *ed);

// Close them again. A row that no longer opens a fold is passed over.
void close(acedqt::EditorWidget *ed, const QVector<int> &rows);

// For text that may have moved: a fold is known by its header's line, and
// closed on the nearest row that still reads the same.
struct Header {
    int row = 0;
    std::string text;
};
QVector<Header> headers(const acedqt::EditorWidget *ed);
void close(acedqt::EditorWidget *ed, const QVector<Header> &headers);

}  // namespace editorfolds
