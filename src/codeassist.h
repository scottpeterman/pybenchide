// src/codeassist.h
//
// What the editor offers while you type and point, on top of the language
// server and the debugger:
//
//   Completion      a popup at the caret, as you type a name (two letters)
//                   or after ".", or on Ctrl+Space (the Control key on a Mac
//                   too: Cmd+Space is Spotlight). Up/Down choose, Enter or
//                   Tab insert, Esc closes. The insertion replaces the name
//                   typed so far and is one undo step.
//   Signature help  after "(" or ",", the call's signature above the caret
//                   with the parameter being typed in bold.
//   Hover           over a name: while the program is paused, its live value
//                   from debugpy; otherwise its documentation from the
//                   language server. A diagnostic on that row comes first.
//
// None of it needs anything from anyeditqt beyond what it already offers: a
// key and viewport event filter, positionForPoint(), the caret rectangle from
// inputMethodQuery(Qt::ImCursorRectangle), and Document::replace() between
// two UndoManager marks for a single undo step.
#pragma once

#include <QLabel>
#include <QObject>
#include <QTreeWidget>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVector>
#include <functional>

#include "aced/delta.h"
#include "languageservice.h"

class DebugSession;

namespace acedqt {
class EditorWidget;
}

class CodeAssist : public QObject {
    Q_OBJECT

public:
    // `session` gives the debug session hover values come from (the window's
    // selected run; null when there is none), `frameId` its selected frame
    // while paused.
    CodeAssist(LanguageService *lang, std::function<DebugSession *()> session,
               std::function<int()> frameId, QObject *parent = nullptr);
    ~CodeAssist() override;

    // Starts watching an editor's keys and its viewport's tooltips.
    void attach(acedqt::EditorWidget *ed);
    void detach(acedqt::EditorWidget *ed);

    // Completion at the caret, as Ctrl+Space does.
    void complete(acedqt::EditorWidget *ed);
    void hidePopups();

    // Tunables, mostly for tests: typed identifier length that opens the
    // popup by itself (0 turns that off), and its delay.
    void setAutoPopup(int minChars, int delayMs);
    // The marker lane's tooltip: text for a row, or empty for none. The
    // window answers with the breakpoint and its properties.
    void setLaneTip(std::function<QString(acedqt::EditorWidget *, int)> fn) {
        laneTip_ = std::move(fn);
    }

    // For tests and screenshots.
    QTreeWidget *completionList() const { return list_; }
    QLabel *signatureTip() const { return sig_; }
    bool completionVisible() const;
    bool signatureVisible() const;
    // The last hover text shown, plain; empty after it was hidden.
    QString lastHover() const { return lastHover_; }
    // Shows the hover for a viewport point, as a ToolTip event does.
    void hoverAt(acedqt::EditorWidget *ed, const QPoint &viewportPos, const QPoint &globalPos);

    // A language server's hover text, taken apart. jedi-language-server
    // sends plain text: the signature, a "---" line, the docstring, then
    // "Full name: ...". Docstrings are wrapped by hand at about 72 columns;
    // `paragraphs` has those lines joined back together, except where a line
    // starts something of its own (":param", "- ", "* ", ">>>", "1.").
    struct HoverDoc {
        QString signature;
        QStringList paragraphs;
        QString fullName;
    };
    static HoverDoc parseHover(const QString &text, bool markdown);
    // brief: the signature and the first paragraph, with a pointer to F1
    // when there is more. Otherwise everything.
    static QString hoverHtml(const HoverDoc &d, bool brief);
    static QString hoverPlain(const HoverDoc &d, bool brief);

    // Navigate > Quick Documentation (F1): the whole docstring of the name at
    // `at`, in a window of its own.
    void showDocumentation(acedqt::EditorWidget *ed, aced::Position at);
    // The last documentation window opened, for tests.
    QWidget *lastDocWindow() const { return docWindow_; }

    // Python identifier bytes before `column` of `line`: the name the caret is
    // at the end of. Returned as the column it starts at.
    static int identifierStart(const std::string &line, int column);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void afterKey(acedqt::EditorWidget *ed, const QString &text, int key);
    void requestCompletion(acedqt::EditorWidget *ed, const QString &trigger, bool manual);
    void refilter();
    void showList();
    void accept();
    void requestSignature(acedqt::EditorWidget *ed);
    void showSignature(acedqt::EditorWidget *ed, const LanguageService::Signature &s);
    void placeBelowCaret(QWidget *w, acedqt::EditorWidget *ed, int prefixColumn);
    void showHover(acedqt::EditorWidget *ed, const QPoint &globalPos, const QString &html,
                   const QString &plain);
    QString prefix() const;

    LanguageService *lang_;
    std::function<DebugSession *()> session_;
    std::function<int()> frameId_;
    QSet<acedqt::EditorWidget *> editors_;

    // Children of the active editor's viewport, so they scroll and clip with
    // it and never take focus from it. They go when that editor goes, hence
    // the QPointers; ensureWidgets() makes them again.
    QPointer<QTreeWidget> list_;
    QPointer<QLabel> sig_;
    void ensureWidgets(acedqt::EditorWidget *ed);
    QPointer<acedqt::EditorWidget> active_;  // the editor the popup belongs to
    QVector<LanguageService::CompletionItem> items_;
    aced::Position start_;  // where the name being completed starts
    bool afterDot_ = false; // opened by "."; an empty prefix still shows it
    bool manual_ = false;
    int completionGen_ = 0;
    int signatureGen_ = 0;
    int hoverGen_ = 0;
    int autoChars_ = 2;
    QTimer autoTimer_;
    QString lastHover_;
    QPointer<QWidget> docWindow_;
    std::function<QString(acedqt::EditorWidget *, int)> laneTip_;
};
