// src/languageservice.cpp
#include "languageservice.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTextStream>

#include <algorithm>
#include <cctype>
#include <cstring>

#include "aced/document.h"
#include "acedqt/editorwidget.h"

using acedqt::EditorWidget;

namespace {

// A path as the editors key them: absolute, symlinks resolved where the file
// exists. The same rule as DebugSession::normalizePath, kept local so this
// class does not depend on the debugger.
QString normal(const QString &path) {
    const QFileInfo fi(path);
    const QString canon = fi.canonicalFilePath();
    return canon.isEmpty() ? fi.absoluteFilePath() : canon;
}

// The editor's UTF-8 byte column <-> the server's on one line. Its unit is
// what was agreed at initialize: a character (utf-32), a byte, or a UTF-16
// code unit.
int unitsAt(unsigned char lead, const QString &encoding) {
    if (encoding == QLatin1String("utf-8")) return 1;
    if ((lead & 0xC0) == 0x80) return 0;  // the rest of a character
    return encoding == QLatin1String("utf-32") || lead < 0xF0 ? 1 : 2;
}
int unitsFromBytes(const std::string &line, int bytes, const QString &encoding) {
    const int n = std::clamp(bytes, 0, static_cast<int>(line.size()));
    int units = 0;
    for (int i = 0; i < n; ++i) units += unitsAt(static_cast<unsigned char>(line[i]), encoding);
    return units;
}
// Past the end stays past it, by as much: "expected ':'" is reported there.
int bytesFromUnits(const std::string &line, int units, const QString &encoding) {
    int i = 0;
    const int size = static_cast<int>(line.size());
    for (; i < size && units > 0; ++i)
        units -= unitsAt(static_cast<unsigned char>(line[i]), encoding);
    if (encoding != QLatin1String("utf-8"))
        while (i < size && (static_cast<unsigned char>(line[i]) & 0xC0) == 0x80) ++i;
    return i + std::max(units, 0);
}

}  // namespace

LanguageService::LanguageService(QObject *parent) : QObject(parent) {
    flushTimer_.setSingleShot(true);
    flushTimer_.setInterval(0);
    connect(&flushTimer_, &QTimer::timeout, this, &LanguageService::flush);
    connect(&client_, &LspClient::stateChanged, this, [this](LspClient::State s) {
        if (s == LspClient::State::Ready) {
            for (Doc &d : docs_) {
                d.opened = false;
                d.pending = QJsonArray();
                openOnServer(d);
            }
        } else {
            for (Doc &d : docs_) d.opened = false;
            if (s == LspClient::State::Failed || s == LspClient::State::Stopped) {
                const QStringList paths = diagnostics_.keys();
                diagnostics_.clear();
                for (const QString &p : paths) Q_EMIT diagnosticsChanged(p);
            }
        }
        Q_EMIT stateChanged(s);
    });
    connect(&client_, &LspClient::notificationReceived, this, &LanguageService::onNotification);
}

LanguageService::~LanguageService() {
    for (auto it = docs_.begin(); it != docs_.end(); ++it)
        if (it->editor && it->listener >= 0) it->editor->document()->removeListener(it->listener);
    client_.disconnect(this);
}

bool LanguageService::isPythonPath(const QString &path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("py") || suffix == QLatin1String("pyw") ||
           suffix == QLatin1String("pyi");
}

void LanguageService::start(const QString &python, const QString &rootDir,
                            const QString &environment) {
    const QString env = environment.isEmpty() ? python : environment;
    if (client_.python() == python && client_.rootDir() == rootDir &&
        client_.environment() == env &&
        (client_.state() == LspClient::State::Ready ||
         client_.state() == LspClient::State::Starting))
        return;
    client_.start(python, rootDir, environment);
}

void LanguageService::stop() {
    client_.stop();
    if (linter_) linter_->client_.stop();
}

bool LanguageService::isStopped() const {
    const auto gone = [](const LspClient &c) {
        return c.state() == LspClient::State::Stopped || c.state() == LspClient::State::Failed;
    };
    return gone(client_) && (!linter_ || gone(linter_->client_));
}

void LanguageService::startLinter(const QString &python, const QString &rootDir,
                                  const QStringList &rules) {
    if (!linter_) {
        if (rules.isEmpty()) return;
        linter_ = std::make_unique<LanguageService>();
        linter_->isLinter_ = true;
        connect(linter_.get(), &LanguageService::diagnosticsChanged, this,
                &LanguageService::diagnosticsChanged);
        connect(linter_.get(), &LanguageService::stateChanged, this,
                &LanguageService::linterStateChanged);
        for (const Doc &d : std::as_const(docs_))
            if (d.lint && d.editor) linter_->addEditor(d.editor, d.path);
    }
    LspClient &c = linter_->client_;
    if (rules.isEmpty()) {
        c.stop();
        return;
    }
    if (c.python() == python && c.rootDir() == rootDir && c.ruffRules() == rules &&
        (c.state() == LspClient::State::Ready || c.state() == LspClient::State::Starting))
        return;
    c.startRuff(python, rootDir, rules);
}

QVector<LanguageService::Diagnostic> LanguageService::diagnostics(const QString &path) const {
    QVector<Diagnostic> all = diagnostics_.value(path);
    if (linter_) all += linter_->diagnostics_.value(path);
    return all;
}

QString LanguageService::lintMessage(const QString &message) {
    return message.section(QLatin1String("\n\n"), 0, 0)
        .replace(QLatin1Char('\n'), QLatin1Char(' '))
        .replace(QLatin1Char('`'), QLatin1Char('\''));
}

void LanguageService::addEditor(EditorWidget *ed, const QString &path, bool lint) {
    if (!ed || docs_.contains(ed) || !isPythonPath(path)) return;
    Doc d;
    d.editor = ed;
    d.path = normal(path);
    d.uri = LspClient::uriForPath(d.path);
    d.lint = lint;
    d.listener = ed->document()->addListener(
        [this, ed](const aced::Delta &delta) { onDelta(ed, delta); });
    connect(ed, &QObject::destroyed, this, [this, ed] {
        // The document went with it; its listener needs no removing.
        auto it = docs_.find(ed);
        if (it == docs_.end()) return;
        it->listener = -1;
        closeOnServer(*it);
        docs_.erase(it);
    });
    auto it = docs_.insert(ed, d);
    openOnServer(*it);
    if (linter_ && lint) linter_->addEditor(ed, path);
}

void LanguageService::removeEditor(EditorWidget *ed) {
    if (linter_) linter_->removeEditor(ed);
    auto it = docs_.find(ed);
    if (it == docs_.end()) return;
    if (it->editor && it->listener >= 0) it->editor->document()->removeListener(it->listener);
    ed->disconnect(this);
    closeOnServer(*it);
    // Its diagnostics stay listed: the file still has them on disk, and the
    // Problems list is about files, not tabs. The server sends an update if
    // it changes its mind.
    docs_.erase(it);
}

void LanguageService::renameEditor(EditorWidget *ed, const QString &newPath) {
    auto it = docs_.find(ed);
    if (it == docs_.end()) {
        addEditor(ed, newPath);
        return;
    }
    if (linter_ && it->lint) linter_->renameEditor(ed, newPath);
    const QString old = it->path;
    closeOnServer(*it);
    if (diagnostics_.remove(old)) Q_EMIT diagnosticsChanged(old);
    if (!isPythonPath(newPath)) {
        removeEditor(ed);
        return;
    }
    it->path = normal(newPath);
    it->uri = LspClient::uriForPath(it->path);
    it->version = 0;
    openOnServer(*it);
}

void LanguageService::editorSaved(EditorWidget *ed) {
    auto it = docs_.find(ed);
    if (it == docs_.end() || !it->opened) return;
    flush();
    client_.notify("textDocument/didSave",
                   QJsonObject{{"textDocument", QJsonObject{{"uri", it->uri}}}});
}

void LanguageService::openOnServer(Doc &d) {
    if (d.opened || !d.editor || !isReady()) return;
    d.version = 1;
    d.pending = QJsonArray();
    client_.notify("textDocument/didOpen",
                   QJsonObject{{"textDocument",
                                QJsonObject{{"uri", d.uri},
                                            {"languageId", "python"},
                                            {"version", d.version},
                                            {"text", d.editor->text()}}}});
    d.opened = true;
}

void LanguageService::closeOnServer(Doc &d) {
    if (!d.opened) return;
    client_.notify("textDocument/didClose",
                   QJsonObject{{"textDocument", QJsonObject{{"uri", d.uri}}}});
    d.opened = false;
    d.pending = QJsonArray();
}

void LanguageService::onDelta(EditorWidget *ed, const aced::Delta &delta) {
    auto it = docs_.find(ed);
    if (it == docs_.end() || !it->opened) return;
    const QString enc = client_.positionEncoding();
    // What is before the change on its first line is as it was, and the delta
    // has the text it removed, so its columns can be counted after the fact.
    const int from = unitsFromBytes(ed->document()->line(delta.start.row), delta.start.column, enc);
    const QJsonObject start{{"line", delta.start.row}, {"character", from}};
    QJsonObject end = start;
    const bool insert = delta.action == aced::Delta::Action::Insert;
    if (!insert && !delta.lines.empty()) {
        const std::string &last = delta.lines.back();
        const int units = unitsFromBytes(last, static_cast<int>(last.size()), enc);
        end = QJsonObject{{"line", delta.end.row},
                          {"character", delta.lines.size() == 1 ? from + units : units}};
    }
    it->pending.append(QJsonObject{
        {"range", QJsonObject{{"start", start}, {"end", end}}},
        {"text", insert ? QString::fromStdString(aced::joinLines(delta.lines)) : QString()}});
    flushTimer_.start();
}

void LanguageService::flush() {
    flushTimer_.stop();
    for (Doc &d : docs_) {
        if (!d.opened || !d.editor || d.pending.isEmpty()) continue;
        ++d.version;
        client_.notify("textDocument/didChange",
                       QJsonObject{{"textDocument", QJsonObject{{"uri", d.uri}, {"version", d.version}}},
                                   {"contentChanges", d.pending}});
        d.pending = QJsonArray();
    }
}

QJsonObject LanguageService::textPosition(const Doc &d, aced::Position at) const {
    int character = at.column;
    if (d.editor && at.row < d.editor->document()->lineCount())
        character = unitsFromBytes(d.editor->document()->line(at.row), at.column,
                                   client_.positionEncoding());
    return QJsonObject{{"textDocument", QJsonObject{{"uri", d.uri}}},
                       {"position", QJsonObject{{"line", at.row}, {"character", character}}}};
}

void LanguageService::definition(EditorWidget *ed, aced::Position at, Locations done) {
    positionRequest("textDocument/definition", ed, at, {}, std::move(done));
}

void LanguageService::references(EditorWidget *ed, aced::Position at, Locations done) {
    positionRequest("textDocument/references", ed, at,
                    QJsonObject{{"context", QJsonObject{{"includeDeclaration", true}}}},
                    std::move(done));
}

void LanguageService::positionRequest(const QString &method, EditorWidget *ed, aced::Position at,
                                      const QJsonObject &extra, Locations done) {
    auto it = docs_.find(ed);
    if (it == docs_.end() || !it->opened) {
        done({}, isReady() ? tr("not a Python file") : tr("the language server is not ready"));
        return;
    }
    flush();
    QJsonObject params = textPosition(*it, at);
    for (auto e = extra.begin(); e != extra.end(); ++e) params.insert(e.key(), e.value());
    requestLocations(method, params, std::move(done));
}

void LanguageService::definitionIn(const QString &path, const std::string &line,
                                   aced::Position at, Locations done) {
    if (!isReady()) {
        done({}, tr("the language server is not ready"));
        return;
    }
    flush();
    const int character = unitsFromBytes(line, at.column, client_.positionEncoding());
    requestLocations(
        "textDocument/definition",
        QJsonObject{{"textDocument", QJsonObject{{"uri", LspClient::uriForPath(normal(path))}}},
                    {"position", QJsonObject{{"line", at.row}, {"character", character}}}},
        std::move(done));
}

void LanguageService::requestLocations(const QString &method, const QJsonObject &params,
                                       Locations done) {
    const QString enc = client_.positionEncoding();
    client_.request(method, params,
                    [this, done, enc](const QJsonValue &result, const QJsonObject &error) {
        if (!error.isEmpty()) {
            done({}, error.value("message").toString());
            return;
        }
        // Location, Location[], or LocationLink[]: all three are allowed.
        QJsonArray items;
        if (result.isArray()) items = result.toArray();
        else if (result.isObject()) items.append(result);
        // Lines of files not open in an editor, read once each, to count columns.
        QHash<QString, QStringList> fileLines;
        const auto lineOf = [&](const QString &path, int row) -> std::string {
            for (const Doc &d : std::as_const(docs_))
                if (d.path == path && d.editor && row < d.editor->document()->lineCount())
                    return d.editor->document()->line(row);
            auto f = fileLines.find(path);
            if (f == fileLines.end()) {
                QFile file(path);
                QStringList lines;
                if (file.open(QIODevice::ReadOnly))
                    lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
                f = fileLines.insert(path, lines);
            }
            return row < f->size() ? f->at(row).toStdString() : std::string();
        };
        QVector<Location> out;
        for (const QJsonValue &v : std::as_const(items)) {
            const QJsonObject o = v.toObject();
            const QString uri = o.contains("targetUri") ? o.value("targetUri").toString()
                                                        : o.value("uri").toString();
            const QJsonObject r = o.contains("targetSelectionRange")
                                      ? o.value("targetSelectionRange").toObject()
                                      : o.value("range").toObject();
            Location loc;
            loc.path = normal(LspClient::pathForUri(uri));
            if (loc.path.isEmpty()) continue;
            const QJsonObject s = r.value("start").toObject();
            const QJsonObject e = r.value("end").toObject();
            loc.range.start = {s.value("line").toInt(), s.value("character").toInt()};
            loc.range.end = {e.value("line").toInt(), e.value("character").toInt()};
            loc.range.start.column = bytesFromUnits(lineOf(loc.path, loc.range.start.row),
                                                    loc.range.start.column, enc);
            loc.range.end.column = bytesFromUnits(lineOf(loc.path, loc.range.end.row),
                                                  loc.range.end.column, enc);
            out.push_back(loc);
        }
        done(out, QString());
    });
}

LanguageService::Doc *LanguageService::readyDoc(EditorWidget *ed) {
    auto it = docs_.find(ed);
    if (it == docs_.end() || !it->opened || !isReady()) return nullptr;
    flush();
    return &*it;
}

void LanguageService::hover(EditorWidget *ed, aced::Position at,
                            std::function<void(const QString &, bool)> done) {
    Doc *d = readyDoc(ed);
    if (!d) {
        done(QString(), false);
        return;
    }
    client_.request("textDocument/hover", textPosition(*d, at),
                    [done](const QJsonValue &result, const QJsonObject &error) {
        if (!error.isEmpty() || !result.isObject()) {
            done(QString(), false);
            return;
        }
        // MarkupContent, a MarkedString, or an array of MarkedStrings.
        const QJsonValue c = result.toObject().value("contents");
        if (c.isObject()) {
            const QJsonObject o = c.toObject();
            if (o.contains("kind")) {
                done(o.value("value").toString(), o.value("kind").toString() == "markdown");
                return;
            }
            done(QStringLiteral("```%1\n%2\n```").arg(o.value("language").toString(),
                                                       o.value("value").toString()),
                 true);
            return;
        }
        if (c.isString()) {
            done(c.toString(), true);
            return;
        }
        QStringList parts;
        for (const QJsonValue &v : c.toArray())
            parts << (v.isString() ? v.toString()
                                   : QStringLiteral("```%1\n%2\n```")
                                         .arg(v.toObject().value("language").toString(),
                                              v.toObject().value("value").toString()));
        done(parts.join("\n\n"), true);
    });
}

void LanguageService::completion(
    EditorWidget *ed, aced::Position at, const QString &trigger,
    std::function<void(const QVector<CompletionItem> &, bool)> done) {
    Doc *d = readyDoc(ed);
    if (!d) {
        done({}, false);
        return;
    }
    QJsonObject params = textPosition(*d, at);
    params.insert("context", trigger.isEmpty()
                                 ? QJsonObject{{"triggerKind", 1}}
                                 : QJsonObject{{"triggerKind", 2}, {"triggerCharacter", trigger}});
    client_.request("textDocument/completion", params,
                    [done](const QJsonValue &result, const QJsonObject &error) {
        if (!error.isEmpty()) {
            done({}, false);
            return;
        }
        // CompletionItem[] or CompletionList.
        QJsonArray items;
        bool incomplete = false;
        if (result.isArray()) {
            items = result.toArray();
        } else if (result.isObject()) {
            items = result.toObject().value("items").toArray();
            incomplete = result.toObject().value("isIncomplete").toBool();
        }
        QVector<CompletionItem> out;
        out.reserve(items.size());
        for (const QJsonValue &v : std::as_const(items)) {
            const QJsonObject o = v.toObject();
            CompletionItem c;
            c.label = o.value("label").toString();
            const QJsonObject edit = o.value("textEdit").toObject();
            c.insertText = !edit.isEmpty() ? edit.value("newText").toString()
                                           : o.value("insertText").toString(c.label);
            c.filterText = o.value("filterText").toString(c.label);
            c.sortText = o.value("sortText").toString(c.label);
            c.detail = o.value("detail").toString();
            c.kind = o.value("kind").toInt();
            if (!c.label.isEmpty()) out.push_back(c);
        }
        done(out, incomplete);
    });
}

void LanguageService::signatureHelp(EditorWidget *ed, aced::Position at,
                                    std::function<void(const Signature &)> done) {
    Doc *d = readyDoc(ed);
    if (!d) {
        done({});
        return;
    }
    client_.request("textDocument/signatureHelp", textPosition(*d, at),
                    [done](const QJsonValue &result, const QJsonObject &error) {
        Signature s;
        const QJsonArray sigs = result.toObject().value("signatures").toArray();
        if (!error.isEmpty() || sigs.isEmpty()) {
            done(s);
            return;
        }
        const QJsonObject root = result.toObject();
        const int active = std::clamp(root.value("activeSignature").toInt(0), 0,
                                      static_cast<int>(sigs.size()) - 1);
        const QJsonObject sig = sigs.at(active).toObject();
        s.label = sig.value("label").toString();
        const QJsonValue doc = sig.value("documentation");
        s.documentation = doc.isObject() ? doc.toObject().value("value").toString() : doc.toString();
        const int param = sig.contains("activeParameter") ? sig.value("activeParameter").toInt()
                                                          : root.value("activeParameter").toInt(-1);
        const QJsonArray params = sig.value("parameters").toArray();
        if (param >= 0 && param < params.size()) {
            const QJsonValue l = params.at(param).toObject().value("label");
            if (l.isArray() && l.toArray().size() == 2) {
                // Offsets into the label, in UTF-16 units: QString's own.
                s.activeStart = l.toArray().at(0).toInt();
                s.activeEnd = l.toArray().at(1).toInt();
            } else if (l.isString()) {
                s.activeStart = s.label.indexOf(l.toString());
                if (s.activeStart >= 0) s.activeEnd = s.activeStart + l.toString().size();
            }
        }
        done(s);
    });
}

void LanguageService::symbols(EditorWidget *ed,
                              std::function<void(const QVector<Symbol> &, bool)> done) {
    Doc *d = readyDoc(ed);
    if (!d) {
        done({}, false);
        return;
    }
    const QString enc = client_.positionEncoding();
    client_.request("textDocument/documentSymbol",
                    QJsonObject{{"textDocument", QJsonObject{{"uri", d->uri}}}},
                    [done, enc, ed = d->editor](const QJsonValue &result, const QJsonObject &error) {
        if (!error.isEmpty() || !ed) {
            done({}, false);
            return;
        }
        const auto line = [&](int row) {
            return row >= 0 && row < ed->document()->lineCount() ? ed->document()->line(row)
                                                                 : std::string();
        };
        const std::function<QVector<Symbol>(const QJsonArray &)> read = [&](const QJsonArray &a) {
            QVector<Symbol> out;
            for (const QJsonValue &v : a) {
                const QJsonObject o = v.toObject();
                // DocumentSymbol, or the older flat SymbolInformation.
                const QJsonObject whole = o.contains("range")
                                              ? o.value("range").toObject()
                                              : o.value("location").toObject().value("range").toObject();
                const QJsonObject name =
                    o.contains("selectionRange") ? o.value("selectionRange").toObject() : whole;
                const auto position = [&](const QJsonObject &range, const char *end) {
                    const QJsonObject p = range.value(QLatin1String(end)).toObject();
                    aced::Position at{p.value("line").toInt(), p.value("character").toInt()};
                    at.column = bytesFromUnits(line(at.row), at.column, enc);
                    return at;
                };
                const aced::Position start = position(whole, "start");
                const std::string text = line(start.row);
                const std::string statement =
                    text.substr(std::min(text.size(), static_cast<size_t>(std::max(0, start.column))));
                if (statement.rfind("import ", 0) == 0 || statement.rfind("from ", 0) == 0) continue;
                Symbol s;
                s.name = o.value("name").toString();
                s.kind = o.value("kind").toInt();
                s.at = position(name, "start");
                s.firstRow = start.row;
                s.lastRow = position(whole, "end").row;
                s.children = read(o.value("children").toArray());
                out.push_back(s);
            }
            return out;
        };
        done(read(result.toArray()), true);
    });
}

QStringList LanguageService::pathsWithDiagnostics() const {
    QStringList paths = diagnostics_.keys();
    if (linter_)
        for (auto it = linter_->diagnostics_.cbegin(); it != linter_->diagnostics_.cend(); ++it)
            if (!diagnostics_.contains(it.key())) paths << it.key();
    std::sort(paths.begin(), paths.end());
    return paths;
}

aced::Range LanguageService::problemRange(aced::Range r, const QString &message,
                                          const std::string &line) {
    const int size = static_cast<int>(line.size());
    const auto blank = [&](int i) { return line[i] == ' ' || line[i] == '\t'; };
    int textEnd = size;
    while (textEnd > 0 && (blank(textEnd - 1) || line[textEnd - 1] == '\r')) --textEnd;
    int textStart = 0;
    while (textStart < textEnd && blank(textStart)) ++textStart;
    const auto between = [&](int a, int b) {
        return aced::Range{{r.start.row, a}, {r.start.row, b}};
    };
    // The indentation is wrong; underlining blanks shows little.
    if (message.startsWith(QLatin1String("IndentationError")) ||
        message.startsWith(QLatin1String("TabError")))
        return textStart < textEnd ? between(textStart, textEnd) : r;

    // Python reports some errors as one place, and jedi gives the start of the
    // line up to it: the tokenizer's always, and before 3.12 anything found
    // at the end of a line.
    const int at = r.end.column;
    if (r.start.column == 0 && r.end.row == r.start.row && at > 0 && at <= size &&
        (message.startsWith(QLatin1String("SyntaxError: expected ")) ||
         message == QLatin1String("SyntaxError: invalid syntax") ||
         message.startsWith(QLatin1String("SyntaxError: invalid syntax (")))) {
        // These are about one token, so more than a word is not a real range.
        const auto inWord = [](char c) {
            return c == '_' || static_cast<unsigned char>(c) >= 0x80 ||
                   std::isalnum(static_cast<unsigned char>(c));
        };
        if (line[0] != '"' && line[0] != '\'' &&
            !std::all_of(line.begin(), line.begin() + at, inWord))
            return between(at, at);
    }
    if (r.start.column == 0 && r.end.row == r.start.row && at > 0 && at < size) {
        const auto says = [&](const char *t) { return message.contains(QLatin1String(t)); };
        const char c = line[at];
        const auto isOneOf = [&](const char *set) { return std::strchr(set, c) != nullptr; };
        if (says("unterminated") && isOneOf("'\"fFrRbBuUtT")) return between(at, textEnd);
        const bool bracket = says("was never closed") || says("unmatched '") ||
                             says("does not match opening parenthesis");
        if ((bracket && isOneOf("()[]{}")) || says("invalid character") ||
            says("invalid non-printable character")) {
            int end = at + 1;
            while (end < size && (static_cast<unsigned char>(line[end]) & 0xC0) == 0x80) ++end;
            return between(at, end);
        }
    }
    // A range that starts in the blanks before its text.
    if (r.start.column < textStart &&
        (r.end.row > r.start.row || r.end.column > textStart))
        r.start.column = textStart;
    return r;
}

void LanguageService::onNotification(const QString &method, const QJsonObject &params) {
    if (method != QLatin1String("textDocument/publishDiagnostics")) return;
    const QString path = normal(LspClient::pathForUri(params.value("uri").toString()));
    if (path.isEmpty()) return;
    const QString enc = client_.positionEncoding();
    const Doc *doc = nullptr;
    for (const Doc &d : std::as_const(docs_))
        if (d.path == path) doc = &d;
    QVector<Diagnostic> list;
    for (const QJsonValue &v : params.value("diagnostics").toArray()) {
        const QJsonObject o = v.toObject();
        const QJsonObject r = o.value("range").toObject();
        Diagnostic diag;
        diag.range.start = {r.value("start").toObject().value("line").toInt(),
                            r.value("start").toObject().value("character").toInt()};
        diag.range.end = {r.value("end").toObject().value("line").toInt(),
                          r.value("end").toObject().value("character").toInt()};
        if (doc && doc->editor) {
            aced::Document *dd = doc->editor->document();
            for (aced::Position *at : {&diag.range.start, &diag.range.end})
                if (at->row >= 0 && at->row < dd->lineCount())
                    at->column = bytesFromUnits(dd->line(at->row), at->column, enc);
        }
        diag.severity = o.value("severity").toInt(1);
        diag.message = o.value("message").toString();
        diag.source = o.value("source").toString();
        if (isLinter_) {
            diag.message = lintMessage(diag.message);
            diag.source = QStringLiteral("ruff");
        }
        if (!isLinter_ && doc && doc->editor && diag.range.start.row >= 0 &&
            diag.range.start.row < doc->editor->document()->lineCount())
            diag.range = problemRange(diag.range, diag.message,
                                      doc->editor->document()->line(diag.range.start.row));
        const QJsonValue code = o.value("code");
        diag.code = code.isDouble() ? QString::number(code.toInt()) : code.toString();
        // A package's __init__.py imports names for others to import from it.
        if (isLinter_ && diag.code == QLatin1String("F401") &&
            QFileInfo(path).fileName().startsWith(QLatin1String("__init__.")))
            continue;
        list.push_back(diag);
    }
    if (list.isEmpty()) diagnostics_.remove(path);
    else diagnostics_.insert(path, list);
    Q_EMIT diagnosticsChanged(path);
}
