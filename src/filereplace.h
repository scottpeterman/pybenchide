// src/filereplace.h
//
// Replacing text at known places in a file's bytes, for Rename and Replace in
// Files. The rest of the file is not touched: its line endings, its encoding
// and a byte order mark stay as they are.
#pragma once

#include <QByteArray>
#include <QVector>

#include "aced/delta.h"

namespace filereplace {

struct Spot {
    aced::Position at;  // as the editor counts: UTF-8 bytes, no byte order mark
    QByteArray was;     // what has to be there
};

// Where each spot starts in `text`, or -1 for one that is not there any more.
QVector<int> offsets(const QByteArray &text, const QVector<Spot> &spots);

// Puts `to` at every spot. False, with `text` as it was, if one of them no
// longer has what it had, or two overlap.
bool replace(QByteArray *text, const QVector<Spot> &spots, const QByteArray &to);

}  // namespace filereplace
