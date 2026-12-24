// src/terminalkeys.h
//
// Keys a terminal needs that Qt or pybenchide would otherwise take first.
// For every terminal in the window: the bottom panel's and a plugin's.
// Here rather than in anytermqt, which other projects use as it is.
//
//   Tab, Shift+Tab     Qt moves the focus with them before keyPressEvent()
//                      sees them, so completion in a shell did nothing.
//   Ctrl+letter        Control characters. In the editor area Ctrl+D is
//                      Duplicate Line and Ctrl+R Replace; on a Mac Control+D
//                      and Control+R are Debug and Run, everywhere.
//
// Ctrl+Shift+letter and the function keys stay pybenchide's, except the
// terminal's own Copy, Paste and Select All (Ctrl+Shift+C, V, A).
#pragma once

#include <QObject>

namespace qtpyte {
class TerminalWidget;
}

class TerminalKeys : public QObject {
    Q_OBJECT

public:
    // Lives as long as the terminal.
    explicit TerminalKeys(qtpyte::TerminalWidget *terminal);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    qtpyte::TerminalWidget *term_;
};
