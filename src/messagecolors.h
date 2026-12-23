// src/messagecolors.h
//
// The red and amber that messages are written in, by the background they are
// on: the ones that read on white are dark mud on a dark window.
#pragma once

#include <QColor>
#include <QPalette>
#include <QString>

namespace messagecolors {

inline bool isDark(const QColor &background) { return background.lightness() < 128; }
inline QColor error(bool dark) { return dark ? QColor(0xff, 0x6b, 0x6b) : QColor(0xc6, 0x28, 0x28); }
inline QColor warning(bool dark) {
    return dark ? QColor(0xe5, 0xc0, 0x7b) : QColor(0x9a, 0x6a, 0x00);
}
// A label's style sheet, for a window with palette `p`.
inline QString errorStyle(const QPalette &p) {
    return QStringLiteral("color: %1").arg(error(isDark(p.color(QPalette::Window))).name());
}

}  // namespace messagecolors
