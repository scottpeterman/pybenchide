// src/languageservice.h
//
// The editors' side of the language server: which documents it has open and
// at what version, their edits as they happen, and the answers turned into
// paths and aced positions. MainWindow decides what to show; this class only
// keeps the server and the editors in step and asks it questions.
//
// SYNC: every edit reaches the document as an aced::Delta, through a
// Document listener, and becomes one incremental contentChange. A Delta is
// already the shape LSP wants: an Insert is "this text at this position", a
// Remove is "this range, gone", in the coordinates of the document before the
// change. Changes are gathered and sent together on the next pass of the
// event loop, and always before a request, so the server answers about the
// text on screen. Columns are bytes in the editor and whatever was agreed at
// initialize on the wire: characters, with jedi.
//
// Python files only (.py, .pyw, .pyi).
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVector>
#include <functional>

#include "aced/delta.h"
#include "lspclient.h"

namespace acedqt {
class EditorWidget;
}

class LanguageService : public QObject {
    Q_OBJECT

public:
    struct Location {
        QString path;
        aced::Range range;
    };
    struct CompletionItem {
        QString label;
        QString insertText;  // what goes in; the label when the server gives none
        QString filterText;  // what typing is matched against
        QString sortText;
        QString detail;      // a signature or a type, shown dimmed
        int kind = 0;        // LSP CompletionItemKind
    };
    struct Signature {
        QString label;          // "send_command(command_string, expect_string=None, ...)"
        QString documentation;  // plain text
        int activeStart = -1;   // the active parameter, as QString indices into label
        int activeEnd = -1;
    };
    struct Diagnostic {
        aced::Range range;
        int severity = 1;  // 1 error, 2 warning, 3 information, 4 hint
        QString message;
        QString source;  // "jedi", "pyflakes"...
        QString code;
    };

    // A class, function or variable the file defines, and what is inside it.
    struct Symbol {
        QString name;
        int kind = 0;          // LSP SymbolKind
        aced::Position at;     // the name
        int firstRow = 0;      // the whole definition
        int lastRow = 0;
        QVector<Symbol> children;
        bool operator==(const Symbol &o) const {
            return name == o.name && kind == o.kind && at.row == o.at.row &&
                   at.column == o.at.column && firstRow == o.firstRow && lastRow == o.lastRow &&
                   children == o.children;
        }
    };

    explicit LanguageService(QObject *parent = nullptr);
    ~LanguageService() override;

    // (Re)starts the server for `rootDir` under `python` (a path or a bare
    // name), reading packages from `environment` when that is given (see
    // LspClient::start). Open editors are re-opened on it once it is ready.
    // Nothing happens if all three are what it already runs with and it has
    // not failed.
    void start(const QString &python, const QString &rootDir,
               const QString &environment = QString());
    void stop();
    LspClient *client() { return &client_; }
    LspClient::State state() const { return client_.state(); }
    bool isReady() const { return client_.state() == LspClient::State::Ready; }

    static bool isPythonPath(const QString &path);

    // An editor showing `path`. Ignored for files that are not Python.
    void addEditor(acedqt::EditorWidget *ed, const QString &path);
    void removeEditor(acedqt::EditorWidget *ed);
    // After a rename: closed under the old URI, opened under the new.
    void renameEditor(acedqt::EditorWidget *ed, const QString &newPath);
    void editorSaved(acedqt::EditorWidget *ed);
    bool hasEditor(acedqt::EditorWidget *ed) const { return docs_.contains(ed); }

    // Answers with an empty list when there is none, or when the server is
    // not ready (with `error` set).
    using Locations = std::function<void(const QVector<Location> &, const QString &error)>;
    void definition(acedqt::EditorWidget *ed, aced::Position at, Locations done);
    void references(acedqt::EditorWidget *ed, aced::Position at, Locations done);

    // textDocument/hover: the text, and whether it is Markdown. Empty when
    // the server has nothing to say there.
    void hover(acedqt::EditorWidget *ed, aced::Position at,
               std::function<void(const QString &text, bool markdown)> done);
    // textDocument/completion at `at`. `trigger` is the character just typed
    // when it is one the server lists as a trigger (".").
    void completion(acedqt::EditorWidget *ed, aced::Position at, const QString &trigger,
                    std::function<void(const QVector<CompletionItem> &, bool incomplete)> done);
    // textDocument/signatureHelp: the active signature, or an empty label
    // when the caret is not inside a call.
    void signatureHelp(acedqt::EditorWidget *ed, aced::Position at,
                       std::function<void(const Signature &)> done);

    // textDocument/documentSymbol, without the names the file only imports:
    // jedi lists those as if they were defined there. `ok` is false when
    // there was no answer to give.
    void symbols(acedqt::EditorWidget *ed,
                 std::function<void(const QVector<Symbol> &, bool ok)> done);

    QVector<Diagnostic> diagnostics(const QString &path) const { return diagnostics_.value(path); }
    QVector<Diagnostic> diagnosticsFor(acedqt::EditorWidget *ed) const {
        const auto it = docs_.constFind(ed);
        return it == docs_.cend() ? QVector<Diagnostic>() : diagnostics_.value(it->path);
    }
    // What to underline for a problem jedi gives the range `r`: the bracket or
    // the string itself where jedi gives the line up to it, and the statement
    // for an indentation error. `line` is the text of r's first row.
    static aced::Range problemRange(aced::Range r, const QString &message,
                                    const std::string &line);
    // Every file that has any, for the Problems list.
    QStringList pathsWithDiagnostics() const;

    // Sends the edits gathered so far. Called before every request.
    void flush();

Q_SIGNALS:
    void stateChanged(LspClient::State state);
    void diagnosticsChanged(const QString &path);

private:
    struct Doc {
        QPointer<acedqt::EditorWidget> editor;
        QString path;
        QString uri;
        int version = 0;
        int listener = -1;
        bool opened = false;    // didOpen sent to the current server
        QJsonArray pending;     // contentChanges not yet sent
    };

    void openOnServer(Doc &d);
    void closeOnServer(Doc &d);
    void onDelta(acedqt::EditorWidget *ed, const aced::Delta &delta);
    void onNotification(const QString &method, const QJsonObject &params);
    void positionRequest(const QString &method, acedqt::EditorWidget *ed, aced::Position at,
                         const QJsonObject &extra, Locations done);
    QJsonObject textPosition(const Doc &d, aced::Position at) const;
    // The open, synced document behind `ed`, or null. Flushes pending edits.
    Doc *readyDoc(acedqt::EditorWidget *ed);

    LspClient client_;
    QHash<acedqt::EditorWidget *, Doc> docs_;
    QHash<QString, QVector<Diagnostic>> diagnostics_;  // by path
    QTimer flushTimer_;
};
