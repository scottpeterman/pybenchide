// src/ansistrip.h
//
// Takes a terminal's colour codes out of a run's output. A program started
// here writes to a pipe and mostly leaves them out by itself; one attached to
// can have a real terminal, and Python 3.13 and later colour its tracebacks.
//
// Output comes in pieces, so a code cut in two is remembered until the next.
#pragma once

#include <QString>

class AnsiStrip {
public:
    QString feed(const QString &in) {
        if (state_ == Text && !in.contains(QChar(0x1b))) return in;
        QString out;
        out.reserve(in.size());
        for (const QChar ch : in) {
            const ushort c = ch.unicode();
            // None of them goes past the end of a line: one that was never
            // finished costs that line and not the rest of the output.
            if (state_ != Text && (c == '\n' || c == '\r')) state_ = Text;
            if (c == 0x1b && state_ != Osc) {
                state_ = Esc;
                continue;
            }
            switch (state_) {
            case Text: out += ch; break;
            case Esc:
                if (c == '[') state_ = Csi;
                else if (c == ']') state_ = Osc;
                else if (c < 0x20 || c > 0x2f) state_ = Text;  // two characters: ESC 7
                break;  // else one more to come: ESC ( B
            case Csi:
                if (c >= 0x40 && c <= 0x7e) state_ = Text;
                break;
            case Osc:  // a title or a link, up to BEL or ESC backslash
                if (c == 0x07) state_ = Text;
                else if (c == 0x1b) state_ = Esc;
                break;
            }
        }
        return out;
    }
    void reset() { state_ = Text; }

private:
    enum State { Text, Esc, Csi, Osc };
    State state_ = Text;
};
