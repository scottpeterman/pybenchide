// src/languageservice.cpp
#include "languageservice.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTextStream>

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

// UTF-8 byte column <-> UTF-16 code-unit column on one line, for a server
// that did not agree to UTF-8.
int utf16FromBytes(const std::string &line, int bytes) {
    bytes = std::clamp(bytes, 0, static_cast<int>(line.size()));
    return static_cast<int>(QString::fromUtf8(line.data(), bytes).size());
}
int bytesFromUtf16(const std::string &line, int units) {
    const QString s = QString::fromUtf8(line.data(), static_cast<int>(line.size()));
    return static_cast<int>(s.left(std::clamp(units, 0, static_cast<int>(s.size()))).toUtf8().size());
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

void LanguageService::stop() { client_.stop(); }

void LanguageService::addEditor(EditorWidget *ed, const QString &path) {
    if (!ed || docs_.contains(ed) || !isPythonPath(path)) return;
    Doc d;
    d.editor = ed;
    d.path = normal(path);
    d.uri = LspClient::uriForPath(d.path);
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
}

void LanguageService::removeEditor(EditorWidget *ed) {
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
    d.fullSync = false;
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
    if (client_.positionEncoding() != QLatin1String("utf-8")) {
        it->fullSync = true;  // see the header
    } else if (!it->fullSync) {
        const auto pos = [](aced::Position p) {
            return QJsonObject{{"line", p.row}, {"character", p.column}};
        };
        const bool insert = delta.action == aced::Delta::Action::Insert;
        const QJsonObject range{{"start", pos(delta.start)},
                                {"end", pos(insert ? delta.start : delta.end)}};
        it->pending.append(QJsonObject{
            {"range", range},
            {"text", insert ? QString::fromStdString(aced::joinLines(delta.lines)) : QString()}});
    }
    flushTimer_.start();
}

void LanguageService::flush() {
    flushTimer_.stop();
    for (Doc &d : docs_) {
        if (!d.opened || !d.editor || (d.pending.isEmpty() && !d.fullSync)) continue;
        QJsonArray changes = d.pending;
        if (d.fullSync) changes = QJsonArray{QJsonObject{{"text", d.editor->text()}}};
        ++d.version;
        client_.notify("textDocument/didChange",
                       QJsonObject{{"textDocument", QJsonObject{{"uri", d.uri}, {"version", d.version}}},
                                   {"contentChanges", changes}});
        d.pending = QJsonArray();
        d.fullSync = false;
    }
}

QJsonObject LanguageService::textPosition(const Doc &d, aced::Position at) const {
    int character = at.column;
    if (client_.positionEncoding() != QLatin1String("utf-8") && d.editor &&
        at.row < d.editor->document()->lineCount())
        character = utf16FromBytes(d.editor->document()->line(at.row), at.column);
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
    const bool utf8 = client_.positionEncoding() == QLatin1String("utf-8");
    client_.request(method, params,
                    [this, done, utf8](const QJsonValue &result, const QJsonObject &error) {
        if (!error.isEmpty()) {
            done({}, error.value("message").toString());
            return;
        }
        // Location, Location[], or LocationLink[]: all three are allowed.
        QJsonArray items;
        if (result.isArray()) items = result.toArray();
        else if (result.isObject()) items.append(result);
        // Lines of files not open in an editor, read once each, for UTF-16.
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
            if (!utf8) {
                loc.range.start.column = bytesFromUtf16(lineOf(loc.path, loc.range.start.row),
                                                        loc.range.start.column);
                loc.range.end.column = bytesFromUtf16(lineOf(loc.path, loc.range.end.row),
                                                      loc.range.end.column);
            }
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
    const bool utf8 = client_.positionEncoding() == QLatin1String("utf-8");
    client_.request("textDocument/documentSymbol",
                    QJsonObject{{"textDocument", QJsonObject{{"uri", d->uri}}}},
                    [done, utf8, ed = d->editor](const QJsonValue &result, const QJsonObject &error) {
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
                    if (!utf8) at.column = bytesFromUtf16(line(at.row), at.column);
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
    QStringList out;
    for (auto it = diagnostics_.cbegin(); it != diagnostics_.cend(); ++it)
        if (!it.value().isEmpty()) out << it.key();
    out.sort();
    return out;
}

void LanguageService::onNotification(const QString &method, const QJsonObject &params) {
    if (method != QLatin1String("textDocument/publishDiagnostics")) return;
    const QString path = normal(LspClient::pathForUri(params.value("uri").toString()));
    if (path.isEmpty()) return;
    const bool utf8 = client_.positionEncoding() == QLatin1String("utf-8");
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
        if (!utf8 && doc && doc->editor) {
            aced::Document *dd = doc->editor->document();
            if (diag.range.start.row < dd->lineCount())
                diag.range.start.column =
                    bytesFromUtf16(dd->line(diag.range.start.row), diag.range.start.column);
            if (diag.range.end.row < dd->lineCount())
                diag.range.end.column =
                    bytesFromUtf16(dd->line(diag.range.end.row), diag.range.end.column);
        }
        diag.severity = o.value("severity").toInt(1);
        diag.message = o.value("message").toString();
        diag.source = o.value("source").toString();
        const QJsonValue code = o.value("code");
        diag.code = code.isDouble() ? QString::number(code.toInt()) : code.toString();
        list.push_back(diag);
    }
    if (list.isEmpty()) diagnostics_.remove(path);
    else diagnostics_.insert(path, list);
    Q_EMIT diagnosticsChanged(path);
}
