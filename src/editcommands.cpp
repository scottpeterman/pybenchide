// src/editcommands.cpp
#include "editcommands.h"

#include <QHash>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <climits>
#include <string>
#include <vector>

#include "acedqt/editorwidget.h"
#include "aced/document.h"
#include "aced/undo.h"

using acedqt::EditorWidget;

namespace editcmd {

namespace {

// The corpus's grammars hold tokenizers, not comment syntax, so this is kept
// by hand: ace's own lineCommentStart for each mode, for the modes worth it.
const QHash<QString, QString> &markers() {
    static const QHash<QString, QString> m = [] {
        QHash<QString, QString> h;
        const auto put = [&h](const char *marker, std::initializer_list<const char *> modes) {
            for (const char *mode : modes) h.insert(QString::fromLatin1(mode), QString::fromLatin1(marker));
        };
        put("#", {"python", "sh", "yaml", "toml", "ruby", "perl", "r", "makefile", "dockerfile",
                  "powershell", "gitignore", "nginx", "apache_conf", "terraform", "properties",
                  "julia", "nim", "elixir", "crystal", "tcl", "coffee", "gdscript", "puppet",
                  "raku", "graphqlschema", "nix", "zeek", "robot", "text"});
        put("!", {"cisco_ios", "cisco_ios_xr", "cisco_nxos", "cisco_asa", "cisco_ace"});
        put(";", {"ini", "lisp", "clojure", "scheme", "assembly_x86", "autohotkey"});
        put("//", {"c_cpp", "javascript", "typescript", "jsx", "tsx", "java", "golang", "rust",
                   "csharp", "swift", "kotlin", "scala", "dart", "groovy", "php", "scss", "less",
                   "json5", "objectivec", "protobuf", "glsl", "zig", "odin", "haxe", "d", "vala",
                   "verilog", "hjson", "prisma", "qml", "gdshader", "scad", "actionscript",
                   "apex", "smithy"});
        put("--", {"sql", "mysql", "pgsql", "mariadb", "plsql", "sqlserver", "redshift", "lua",
                   "haskell", "elm", "ada", "vhdl", "partiql", "prql", "pig", "eiffel"});
        put("%", {"latex", "tex", "matlab", "erlang", "prolog", "logtalk"});
        put("'", {"vbscript"});
        return h;
    }();
    return m;
}

int indentOf(const std::string &line) {
    int i = 0;
    while (i < int(line.size()) && (line[i] == ' ' || line[i] == '\t')) ++i;
    return i;
}

bool blank(const std::string &line) { return indentOf(line) == int(line.size()); }

// The rows a command acts on: the selection's, less a last row the selection
// only touches at column 0.
void targetRows(const EditorWidget *ed, int *first, int *last) {
    if (!ed->hasSelection()) {
        *first = *last = ed->cursor().row;
        return;
    }
    const aced::Range s = ed->selection();
    *first = s.start.row;
    *last = s.end.row;
    if (*last > *first && s.end.column == 0) --*last;
}

}  // namespace

QString lineCommentFor(const QString &mode) { return markers().value(mode); }

bool toggleComment(EditorWidget *ed, const QString &markerText) {
    if (!ed || ed->isReadOnly() || markerText.isEmpty()) return false;
    aced::Document *doc = ed->document();
    const std::string marker = markerText.toStdString();
    int first, last;
    targetRows(ed, &first, &last);

    bool any = false, allCommented = true;
    int minIndent = INT_MAX;
    for (int r = first; r <= last; ++r) {
        const std::string line = doc->line(r);
        if (blank(line)) continue;
        any = true;
        const int ind = indentOf(line);
        minIndent = std::min(minIndent, ind);
        if (line.compare(ind, marker.size(), marker) != 0) allCommented = false;
    }
    if (!any) return false;

    // How each row's columns move, to carry the caret and selection across.
    struct Change {
        int at = -1;     // byte column of the edit, -1 for none
        int delta = 0;   // + inserted, - removed
    };
    std::vector<Change> changes(last - first + 1);
    const bool hadSelection = ed->hasSelection();
    const aced::Range sel = ed->selection();
    const aced::Position caret = ed->cursor();

    ed->undo()->mark();
    for (int r = first; r <= last; ++r) {
        const std::string line = doc->line(r);
        if (blank(line)) continue;
        Change &c = changes[r - first];
        if (allCommented) {
            const int at = indentOf(line);
            int len = int(marker.size());
            if (at + len < int(line.size()) && line[at + len] == ' ') ++len;
            doc->remove({{r, at}, {r, at + len}});
            c = {at, -len};
        } else {
            const std::string ins = marker + " ";
            doc->insert({r, minIndent}, ins);
            c = {minIndent, int(ins.size())};
        }
    }
    ed->undo()->mark();

    const auto moved = [&](aced::Position p) {
        if (p.row < first || p.row > last) return p;
        const Change &c = changes[p.row - first];
        if (c.at < 0) return p;
        if (c.delta > 0) {
            if (p.column >= c.at) p.column += c.delta;
        } else if (p.column > c.at) {
            p.column = std::max(c.at, p.column + c.delta);
        }
        return p;
    };
    if (hadSelection) {
        // Keep the selection's direction: the caret end is where it was.
        const bool caretAtEnd = caret == sel.end;
        const aced::Position a = moved(sel.start), b = moved(sel.end);
        ed->setSelection(caretAtEnd ? aced::Range{a, b} : aced::Range{b, a});
    } else {
        ed->setCursor(moved(caret));
    }
    ed->setModified(true);
    ed->viewport()->update();
    return true;
}

bool duplicate(EditorWidget *ed) {
    if (!ed || ed->isReadOnly()) return false;
    aced::Document *doc = ed->document();
    ed->undo()->mark();
    if (ed->hasSelection()) {
        const aced::Range s = ed->selection();
        const std::string text = doc->textInRange(s);
        doc->insert(s.end, text);
        // The copy starts where the original ended.
        const aced::Position copyEnd = doc->offsetToPosition(doc->positionToOffset(s.end) + int(text.size()));
        ed->undo()->mark();
        ed->setSelection({s.end, copyEnd});
    } else {
        const aced::Position c = ed->cursor();
        const std::string line = doc->line(c.row);
        doc->insert({c.row, int(line.size())}, "\n" + line);
        ed->undo()->mark();
        ed->setCursor({c.row + 1, c.column});
    }
    ed->setModified(true);
    ed->ensureCursorVisible();
    ed->viewport()->update();
    return true;
}

namespace {

// A line without what a formatter changes in it: spacing, and the kind of
// quotes. Two lines with one key are one line, before and after.
std::string lineKey(const std::string &line) {
    std::string k;
    for (char c : line)
        if (c != ' ' && c != '\t') k += c == '\'' ? '"' : c;
    return k;
}

// Which lines of `a` and `b` are the same line: pairs in order, as a longest
// common subsequence. Past `kCells` the middle is one changed block, which is
// only less precise.
std::vector<std::pair<int, int>> commonLines(const std::vector<std::string> &a,
                                             const std::vector<std::string> &b) {
    constexpr size_t kCells = 16'000'000;
    std::vector<std::pair<int, int>> out;
    size_t head = 0, tail = 0;
    while (head < a.size() && head < b.size() && a[head] == b[head]) ++head;
    while (tail < a.size() - head && tail < b.size() - head &&
           a[a.size() - 1 - tail] == b[b.size() - 1 - tail])
        ++tail;
    for (size_t i = 0; i < head; ++i) out.emplace_back(int(i), int(i));
    const size_t n = a.size() - head - tail, m = b.size() - head - tail;
    if (n && m && (n + 1) * (m + 1) <= kCells) {
        std::vector<int> len((n + 1) * (m + 1), 0);
        const auto at = [&](size_t i, size_t j) -> int & { return len[i * (m + 1) + j]; };
        for (size_t i = n; i-- > 0;)
            for (size_t j = m; j-- > 0;)
                at(i, j) = a[head + i] == b[head + j] ? at(i + 1, j + 1) + 1
                                                      : std::max(at(i + 1, j), at(i, j + 1));
        for (size_t i = 0, j = 0; i < n && j < m;) {
            if (a[head + i] == b[head + j]) {
                out.emplace_back(int(head + i), int(head + j));
                ++i, ++j;
            } else if (at(i + 1, j) >= at(i, j + 1)) {
                ++i;
            } else {
                ++j;
            }
        }
    }
    for (size_t i = tail; i-- > 0;)
        out.emplace_back(int(a.size() - 1 - i), int(b.size() - 1 - i));
    return out;
}

}  // namespace

int applyText(EditorWidget *ed, const QString &text) {
    if (!ed || ed->isReadOnly()) return 0;
    aced::Document *doc = ed->document();
    std::vector<std::string> from;
    for (int r = 0; r < doc->lineCount(); ++r) from.push_back(doc->line(r));
    const std::vector<std::string> to = aced::splitLines(text.toStdString());
    if (from == to) return 0;

    struct Hunk { int a, an, b, bn; };
    std::vector<Hunk> hunks;
    int a = 0, b = 0;
    std::vector<std::string> fromKeys, toKeys;
    for (const std::string &l : from) fromKeys.push_back(lineKey(l));
    for (const std::string &l : to) toKeys.push_back(lineKey(l));
    auto same = commonLines(fromKeys, toKeys);
    same.emplace_back(int(from.size()), int(to.size()));
    for (const auto &[i, j] : same) {
        if (i > a || j > b) hunks.push_back({a, i - a, b, j - b});
        // The same line, written another way.
        if (i < int(from.size()) && from[i] != to[j]) hunks.push_back({i, 1, j, 1});
        a = i + 1;
        b = j + 1;
    }

    aced::Position caret = ed->cursor();
    int shift = 0;
    for (const Hunk &h : hunks) {
        if (caret.row >= h.a + h.an) shift += h.bn - h.an;
        else if (caret.row >= h.a) { shift += std::min(0, h.bn - 1 - (caret.row - h.a)); break; }
    }

    int changed = 0;
    ed->undo()->mark();
    for (auto h = hunks.rbegin(); h != hunks.rend(); ++h) {
        const int pairs = std::min(h->an, h->bn);
        changed += std::max(h->an, h->bn);
        // Lines added or taken away, after those that are only different.
        const int row = h->a + pairs;
        if (h->bn > pairs) {
            std::string more;
            for (int i = pairs; i < h->bn; ++i) more += to[h->b + i] + "\n";
            if (row < doc->lineCount()) {
                doc->insert({row, 0}, more);
            } else {
                more.pop_back();
                doc->insert(doc->end(), "\n" + more);
            }
        } else if (h->an > pairs) {
            const int end = h->a + h->an;
            if (end < doc->lineCount()) doc->remove({{row, 0}, {end, 0}});
            else if (row > 0) doc->remove({{row - 1, doc->lineLength(row - 1)}, doc->end()});
            else doc->remove({{0, 0}, doc->end()});
        }
        for (int i = pairs - 1; i >= 0; --i) {
            const std::string &was = from[h->a + i], &now = to[h->b + i];
            size_t p = 0, q = 0;
            const size_t least = std::min(was.size(), now.size());
            while (p < least && was[p] == now[p]) ++p;
            while (q < least - p && was[was.size() - 1 - q] == now[now.size() - 1 - q]) ++q;
            // Whole characters only.
            while (p > 0 && p < was.size() && (static_cast<unsigned char>(was[p]) & 0xC0) == 0x80) --p;
            while (p > 0 && p < now.size() && (static_cast<unsigned char>(now[p]) & 0xC0) == 0x80) --p;
            while (q > 0 && (static_cast<unsigned char>(was[was.size() - q]) & 0xC0) == 0x80) --q;
            const int r = h->a + i;
            if (p + q < was.size()) doc->remove({{r, int(p)}, {r, int(was.size() - q)}});
            if (p + q < now.size()) doc->insert({r, int(p)}, now.substr(p, now.size() - q - p));
        }
    }
    ed->undo()->mark();
    caret.row += shift;
    ed->setCursor(doc->clamp(caret));
    ed->setModified(true);
    ed->viewport()->update();
    return changed;
}

bool parseLineSpec(const QString &spec, int *row, int *column) {
    static const QRegularExpression re(QStringLiteral("^\\s*(\\d+)\\s*(?:[:,]\\s*(\\d+)\\s*)?$"));
    const auto m = re.match(spec);
    if (!m.hasMatch()) return false;
    bool ok = false;
    const int line = m.captured(1).toInt(&ok);
    if (!ok) return false;  // too many digits for an int
    const int col = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
    *row = std::max(0, line - 1);
    *column = std::max(0, col - 1);
    return true;
}

}  // namespace editcmd
