// src/codeassist.cpp
#include "codeassist.h"

#include "messagecolors.h"

#include <QApplication>
#include <QFontMetrics>
#include <QHeaderView>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QStatusBar>
#include <QLabel>
#include <QScrollBar>
#include <QTextDocument>
#include <QToolTip>
#include <QTreeWidget>

#include "aced/document.h"
#include "aced/undo.h"
#include "acedqt/editorwidget.h"
#include "debugsession.h"
#include "mainwindow.h"
#include "valueviewer.h"

using acedqt::EditorWidget;

namespace {

bool identByte(char ch) {
    const auto c = static_cast<unsigned char>(ch);
    return c == '_' || std::isalnum(c) || c >= 0x80;
}

QRect caretRect(EditorWidget *ed) {
    // inputMethodQuery is protected on EditorWidget, public on QWidget.
    return static_cast<QWidget *>(ed)->inputMethodQuery(Qt::ImCursorRectangle).toRect();
}

// LSP CompletionItemKind, as one letter in a dim column.
QString kindLetter(int kind) {
    switch (kind) {
    case 2: case 3: case 4: return QStringLiteral("f");   // method, function, constructor
    case 5: case 10: return QStringLiteral("p");          // field, property
    case 6: return QStringLiteral("v");                   // variable
    case 7: case 8: case 22: return QStringLiteral("c");  // class, interface, struct
    case 9: return QStringLiteral("m");                   // module
    case 14: return QStringLiteral("k");                  // keyword
    case 21: return QStringLiteral("C");                  // constant
    default: return QStringLiteral(" ");
    }
}

}  // namespace

CodeAssist::CodeAssist(LanguageService *lang, std::function<DebugSession *()> session,
                       std::function<int()> frameId, QObject *parent)
    : QObject(parent), lang_(lang), session_(std::move(session)), frameId_(std::move(frameId)) {
    autoTimer_.setSingleShot(true);
    autoTimer_.setInterval(150);
    connect(&autoTimer_, &QTimer::timeout, this, [this] {
        // A focus change stops this timer (FocusOut hides everything).
        if (active_) requestCompletion(active_, QString(), false);
    });
}

CodeAssist::~CodeAssist() {
    for (EditorWidget *ed : std::as_const(editors_)) {
        ed->removeEventFilter(this);
        ed->viewport()->removeEventFilter(this);
    }
}

void CodeAssist::setAutoPopup(int minChars, int delayMs) {
    autoChars_ = minChars;
    autoTimer_.setInterval(delayMs);
}

void CodeAssist::attach(EditorWidget *ed) {
    if (!ed || editors_.contains(ed)) return;
    editors_.insert(ed);
    ed->installEventFilter(this);
    ed->viewport()->installEventFilter(this);
    connect(ed, &EditorWidget::cursorMoved, this, [this, ed](int row, int column) {
        if (ed != active_) return;
        if (completionVisible() && (row != start_.row || column < start_.column)) list_->hide();
        if (signatureVisible() && sig_->property("row").toInt() != row) sig_->hide();
    });
    connect(ed, &QObject::destroyed, this, [this, ed] { editors_.remove(ed); });
}

void CodeAssist::detach(EditorWidget *ed) {
    if (!editors_.remove(ed)) return;
    ed->removeEventFilter(this);
    ed->viewport()->removeEventFilter(this);
    ed->disconnect(this);
    if (ed == active_) hidePopups();
}

bool CodeAssist::completionVisible() const { return list_ && list_->isVisible(); }
bool CodeAssist::signatureVisible() const { return sig_ && sig_->isVisible(); }

void CodeAssist::hidePopups() {
    if (list_) list_->hide();
    if (sig_) sig_->hide();
    autoTimer_.stop();
    ++completionGen_;
    ++signatureGen_;
    ++hoverGen_;
    if (!lastHover_.isEmpty()) QToolTip::hideText();
    lastHover_.clear();
}

void CodeAssist::ensureWidgets(EditorWidget *ed) {
    QWidget *vp = ed->viewport();
    if (!list_) {
        list_ = new QTreeWidget(vp);
        list_->setObjectName("completionList");
        list_->setColumnCount(3);
        list_->setHeaderHidden(true);
        list_->setRootIsDecorated(false);
        list_->setUniformRowHeights(true);
        list_->setFocusPolicy(Qt::NoFocus);  // the editor keeps the keyboard
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_->setFrameShape(QFrame::Box);
        list_->hide();
        connect(list_, &QTreeWidget::itemClicked, this, [this] { accept(); });
    }
    if (!sig_) {
        sig_ = new QLabel(vp);
        sig_->setObjectName("signatureTip");
        sig_->setTextFormat(Qt::RichText);
        sig_->setFrameShape(QFrame::Box);
        sig_->setMargin(4);
        sig_->setAutoFillBackground(true);
        sig_->setFocusPolicy(Qt::NoFocus);
        sig_->setAttribute(Qt::WA_TransparentForMouseEvents);
        sig_->hide();
    }
    for (QWidget *w : {static_cast<QWidget *>(list_), static_cast<QWidget *>(sig_)}) {
        if (w->parentWidget() != vp) {
            w->hide();
            w->setParent(vp);
        }
    }
    QPalette tip = QToolTip::palette();
    sig_->setPalette(tip);
    sig_->setForegroundRole(QPalette::ToolTipText);
    sig_->setBackgroundRole(QPalette::ToolTipBase);
    list_->setFont(ed->editorFont());
    sig_->setFont(ed->editorFont());
}

CodeAssist::HoverDoc CodeAssist::parseHover(const QString &text, bool markdown) {
    HoverDoc d;
    QStringList lines = text.split(QLatin1Char('\n'));
    // The signature: everything before the first "---" line; all of it when
    // there is none and the text looks like code, else nothing.
    int sep = -1;
    for (int i = 0; i < lines.size(); ++i)
        if (lines[i].trimmed() == QLatin1String("---")) {
            sep = i;
            break;
        }
    QStringList sig = sep >= 0 ? lines.mid(0, sep) : QStringList();
    QStringList body = sep >= 0 ? lines.mid(sep + 1) : lines;
    if (markdown) {
        sig.erase(std::remove_if(sig.begin(), sig.end(),
                                 [](const QString &l) { return l.trimmed().startsWith("```"); }),
                  sig.end());
    }
    d.signature = sig.join(QLatin1Char('\n')).trimmed();
    // "Full name: x.y.z" at the end.
    while (!body.isEmpty() && body.last().trimmed().isEmpty()) body.removeLast();
    if (!body.isEmpty()) {
        QString last = body.last().trimmed();
        last.remove(QLatin1String("**"));
        if (last.startsWith(QLatin1String("Full name:"))) {
            d.fullName = last.mid(10).trimmed();
            body.removeLast();
        }
    }
    // Paragraphs, with hand-wrapped lines joined back up.
    const auto startsOwnLine = [](const QString &t) {
        static const QRegularExpression numbered(QStringLiteral("^\\d+[.)]\\s"));
        return t.startsWith(':') || t.startsWith(QLatin1String("- ")) ||
               t.startsWith(QLatin1String("* ")) || t.startsWith(QLatin1String(">>>")) ||
               numbered.match(t).hasMatch();
    };
    QStringList para;
    const auto flush = [&] {
        if (!para.isEmpty()) d.paragraphs << para.join(QLatin1Char('\n'));
        para.clear();
    };
    for (const QString &raw : std::as_const(body)) {
        const QString t = raw.trimmed();
        if (t.isEmpty()) {
            flush();
            continue;
        }
        if (para.isEmpty() || startsOwnLine(t)) para << t;
        else para.last() += QLatin1Char(' ') + t;
    }
    flush();
    return d;
}

namespace {

// ``code`` (reST) and `code` to <code>, the rest escaped.
QString inlineHtml(const QString &s) {
    QString out = s.toHtmlEscaped();
    static const QRegularExpression rst(QStringLiteral("``([^`]+)``"));
    out.replace(rst, QStringLiteral("<code>\\1</code>"));
    static const QRegularExpression md(QStringLiteral("`([^`]+)`"));
    out.replace(md, QStringLiteral("<code>\\1</code>"));
    return out;
}

}  // namespace

QString CodeAssist::hoverHtml(const HoverDoc &d, bool brief) {
    QString html;
    if (!d.signature.isEmpty())
        html += QStringLiteral("<p style='font-family:monospace; white-space:pre-wrap'>%1</p>")
                    .arg(d.signature.toHtmlEscaped());
    const QStringList paras = brief ? d.paragraphs.mid(0, 1) : d.paragraphs;
    for (const QString &p : paras)
        html += QStringLiteral("<p>%1</p>").arg(inlineHtml(p).replace('\n', QStringLiteral("<br>")));
    if (brief && d.paragraphs.size() > 1)
        html += QStringLiteral("<p><i>%1</i></p>")
                    .arg(QCoreApplication::translate("CodeAssist", "F1: full documentation"));
    if (!brief && !d.fullName.isEmpty())
        html += QStringLiteral("<p><i>%1</i></p>").arg(d.fullName.toHtmlEscaped());
    return html;
}

QString CodeAssist::hoverPlain(const HoverDoc &d, bool brief) {
    QStringList parts;
    if (!d.signature.isEmpty()) parts << d.signature;
    parts << (brief ? d.paragraphs.mid(0, 1) : d.paragraphs);
    if (brief && d.paragraphs.size() > 1)
        parts << QCoreApplication::translate("CodeAssist", "F1: full documentation");
    if (!brief && !d.fullName.isEmpty())
        parts << QCoreApplication::translate("CodeAssist", "Full name: %1").arg(d.fullName);
    return parts.join(QStringLiteral("\n\n"));
}

void CodeAssist::showDocumentation(EditorWidget *ed, aced::Position at) {
    if (!ed || !lang_->isReady()) return;
    const std::string &line = ed->document()->line(std::clamp(at.row, 0, ed->document()->lineCount() - 1));
    QString name = MainWindow::expressionAt(line, at.column);
    QPointer<EditorWidget> guard(ed);
    lang_->hover(ed, at, [this, guard, name](const QString &text, bool markdown) {
        if (!guard) return;
        if (text.trimmed().isEmpty()) {
            if (auto *mw = qobject_cast<MainWindow *>(guard->window()))
                mw->statusBar()->showMessage(tr("No documentation for %1").arg(name), 4000);
            return;
        }
        const HoverDoc d = parseHover(text, markdown);
        auto *v = new ValueViewer(name.isEmpty() ? tr("documentation") : name, guard->window());
        v->setWindowTitle(tr("Documentation: %1").arg(name));
        v->setFont(QApplication::font());
        v->setValue(hoverPlain(d, false));
        v->show();
        docWindow_ = v;
    });
}

int CodeAssist::identifierStart(const std::string &line, int column) {
    int i = std::clamp(column, 0, static_cast<int>(line.size()));
    while (i > 0 && identByte(line[i - 1])) --i;
    return i;
}

QString CodeAssist::prefix() const {
    if (!active_) return QString();
    const aced::Position c = active_->cursor();
    if (c.row != start_.row || c.column < start_.column) return QString();
    const std::string &line = active_->document()->line(c.row);
    return QString::fromUtf8(line.data() + start_.column, c.column - start_.column);
}

bool CodeAssist::eventFilter(QObject *watched, QEvent *event) {
    auto *ed = qobject_cast<EditorWidget *>(watched);
    if (ed && editors_.contains(ed)) {
        if (event->type() == QEvent::KeyPress) {
            auto *k = static_cast<QKeyEvent *>(event);
            const int key = k->key();
            // Ctrl+Space. On a Mac Qt calls the Control key Meta (and Cmd
            // Control), and Cmd+Space belongs to Spotlight anyway.
            if (key == Qt::Key_Space && (k->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))) {
                complete(ed);
                return true;
            }
            if (completionVisible() && ed == active_) {
                QTreeWidgetItem *cur = list_->currentItem();
                const int row = cur ? list_->indexOfTopLevelItem(cur) : 0;
                const int n = list_->topLevelItemCount();
                const auto select = [&](int r) {
                    list_->setCurrentItem(list_->topLevelItem(std::clamp(r, 0, n - 1)));
                };
                switch (key) {
                case Qt::Key_Down: select(row + 1); return true;
                case Qt::Key_Up: select(row - 1); return true;
                case Qt::Key_PageDown: select(row + 9); return true;
                case Qt::Key_PageUp: select(row - 9); return true;
                case Qt::Key_Return:
                case Qt::Key_Enter:
                case Qt::Key_Tab: accept(); return true;
                case Qt::Key_Escape: list_->hide(); return true;
                case Qt::Key_Left:
                case Qt::Key_Right:
                case Qt::Key_Home:
                case Qt::Key_End: list_->hide(); break;
                default: break;
                }
            }
            if (key == Qt::Key_Escape && signatureVisible()) {
                sig_->hide();
                return true;
            }
            const QString text = k->text();
            if (!text.isEmpty() || key == Qt::Key_Backspace || key == Qt::Key_Delete) {
                QPointer<EditorWidget> guard(ed);
                QTimer::singleShot(0, this, [this, guard, text, key] {
                    if (guard) afterKey(guard, text, key);
                });
            }
        } else if (event->type() == QEvent::FocusOut) {
            // Not when the focus moved into one of our own widgets.
            if (ed == active_) hidePopups();
        }
        return false;
    }
    // The viewport: hover, and a click elsewhere closes the popup.
    QWidget *vp = qobject_cast<QWidget *>(watched);
    auto *owner = vp ? qobject_cast<EditorWidget *>(vp->parentWidget()) : nullptr;
    if (owner && editors_.contains(owner) && owner->viewport() == vp) {
        if (event->type() == QEvent::ToolTip) {
            auto *he = static_cast<QHelpEvent *>(event);
            // Over the marker lane: the breakpoint there, not code.
            const int laneRow = owner->markerLaneRowAt(QPointF(he->pos()));
            if (laneRow >= 0) {
                ++hoverGen_;
                const QString tip = laneTip_ ? laneTip_(owner, laneRow) : QString();
                lastHover_.clear();
                if (tip.isEmpty()) QToolTip::hideText();
                else QToolTip::showText(he->globalPos(), tip, vp);
                return true;
            }
            hoverAt(owner, he->pos(), he->globalPos());
            return true;
        }
        if (event->type() == QEvent::MouseButtonPress && owner == active_) hidePopups();
    }
    return false;
}

void CodeAssist::afterKey(EditorWidget *ed, const QString &text, int key) {
    const aced::Position c = ed->cursor();
    if (c.row >= ed->document()->lineCount()) return;
    const std::string &line = ed->document()->line(c.row);
    if (text == QLatin1String(".")) {
        requestCompletion(ed, text, false);
        return;
    }
    if (text == QLatin1String("(") || text == QLatin1String(",")) requestSignature(ed);
    else if (text == QLatin1String(")") && signatureVisible()) requestSignature(ed);
    if (completionVisible() && ed == active_) {
        if (c.row != start_.row || c.column < start_.column ||
            (text.size() == 1 && !identByte(text.at(0).toLatin1()) && text.at(0).unicode() < 0x80)) {
            list_->hide();
        } else {
            refilter();
        }
        return;
    }
    if (autoChars_ <= 0 || key == Qt::Key_Backspace || key == Qt::Key_Delete) return;
    if (text.size() != 1 || !(text.at(0).isLetterOrNumber() || text.at(0) == '_')) return;
    const int start = identifierStart(line, c.column);
    if (c.column - start < autoChars_ || std::isdigit(static_cast<unsigned char>(line[start])))
        return;
    active_ = ed;
    autoTimer_.start();
}

void CodeAssist::complete(EditorWidget *ed) { requestCompletion(ed, QString(), true); }

void CodeAssist::requestCompletion(EditorWidget *ed, const QString &trigger, bool manual) {
    if (!lang_->isReady() || !lang_->hasEditor(ed)) return;
    autoTimer_.stop();
    const int gen = ++completionGen_;
    active_ = ed;
    const aced::Position at = ed->cursor();
    QPointer<EditorWidget> guard(ed);
    lang_->completion(ed, at, trigger,
                      [this, gen, guard, at, trigger, manual](
                          const QVector<LanguageService::CompletionItem> &items, bool) {
        if (gen != completionGen_ || !guard || guard != active_) return;
        const aced::Position c = guard->cursor();
        if (c.row != at.row) return;
        start_ = {c.row, identifierStart(guard->document()->line(c.row), c.column)};
        items_ = items;
        afterDot_ = trigger == QLatin1String(".");
        manual_ = manual;
        refilter();
    });
}

void CodeAssist::refilter() {
    if (!active_) return;
    ensureWidgets(active_);
    const QString p = prefix();
    if (p.isEmpty() && !afterDot_ && !manual_) {
        list_->hide();
        return;
    }
    QVector<const LanguageService::CompletionItem *> shown;
    for (const auto &it : std::as_const(items_))
        if (p.isEmpty() || it.filterText.startsWith(p, Qt::CaseInsensitive)) shown << &it;
    // Typed case first, then the server's order.
    std::stable_sort(shown.begin(), shown.end(), [&p](const auto *a, const auto *b) {
        const bool ea = a->filterText.startsWith(p), eb = b->filterText.startsWith(p);
        if (ea != eb) return ea;
        return a->sortText < b->sortText;
    });
    if (shown.isEmpty() || (!manual_ && shown.size() == 1 && shown.first()->insertText == p)) {
        list_->hide();
        return;
    }
    list_->clear();
    const int cap = std::min<int>(shown.size(), 300);
    for (int i = 0; i < cap; ++i) {
        const auto *it = shown[i];
        auto *row = new QTreeWidgetItem(list_, QStringList{kindLetter(it->kind), it->label, it->detail});
        row->setData(0, Qt::UserRole, it->insertText);
        row->setForeground(0, list_->palette().color(QPalette::PlaceholderText));
        row->setForeground(2, list_->palette().color(QPalette::PlaceholderText));
        row->setToolTip(1, it->detail);
    }
    list_->setCurrentItem(list_->topLevelItem(0));
    showList();
}

void CodeAssist::showList() {
    EditorWidget *ed = active_;
    if (!ed) return;
    const QFontMetrics fm(list_->font());
    int labelW = 0, detailW = 0;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        labelW = std::max(labelW, fm.horizontalAdvance(list_->topLevelItem(i)->text(1)));
        detailW = std::max(detailW, fm.horizontalAdvance(list_->topLevelItem(i)->text(2)));
    }
    const int kindW = fm.horizontalAdvance(QStringLiteral("W")) + 8;
    labelW += 16;
    detailW = std::min(detailW + 16, 320);
    list_->setColumnWidth(0, kindW);
    list_->setColumnWidth(1, labelW);
    const int hinted = list_->sizeHintForRow(0);
    const int rowH = hinted > 0 ? hinted : fm.height() + 4;
    const int rows = std::min(list_->topLevelItemCount(), 10);
    const int scroll = list_->topLevelItemCount() > rows ? list_->verticalScrollBar()->sizeHint().width() : 0;
    const int w = std::clamp(kindW + labelW + detailW + scroll + 6, 220, 720);
    list_->resize(w, rows * rowH + 2 * list_->frameWidth());
    placeBelowCaret(list_, ed, start_.column);
    list_->show();
    list_->raise();
}

void CodeAssist::placeBelowCaret(QWidget *w, EditorWidget *ed, int prefixColumn) {
    const QRect caret = caretRect(ed);
    const aced::Position c = ed->cursor();
    // Back from the caret to where the name starts, so the list lines up
    // with what it completes.
    int back = 0;
    if (prefixColumn < c.column) {
        const std::string &line = ed->document()->line(c.row);
        back = QFontMetrics(ed->editorFont())
                   .horizontalAdvance(QString::fromUtf8(line.data() + prefixColumn, c.column - prefixColumn));
    }
    const QWidget *vp = ed->viewport();
    int x = std::clamp(caret.left() - back, 0, std::max(0, vp->width() - w->width()));
    int y = caret.bottom() + 2;
    if (y + w->height() > vp->height() && caret.top() - w->height() - 2 >= 0)
        y = caret.top() - w->height() - 2;
    w->move(x, y);
}

void CodeAssist::accept() {
    EditorWidget *ed = active_;
    if (!ed || !list_ || !list_->currentItem()) return;
    const QString text = list_->currentItem()->data(0, Qt::UserRole).toString();
    list_->hide();
    const aced::Position c = ed->cursor();
    if (c.row != start_.row || c.column < start_.column) return;
    // One undo step: the marks close the typing before and the group after.
    ed->undo()->mark();
    ed->document()->replace({start_, c}, text.toStdString());
    ed->undo()->mark();
    ed->setCursor({start_.row, start_.column + static_cast<int>(text.toUtf8().size())});
    ed->viewport()->update();
}

void CodeAssist::requestSignature(EditorWidget *ed) {
    if (!lang_->isReady() || !lang_->hasEditor(ed)) return;
    const int gen = ++signatureGen_;
    active_ = ed;
    QPointer<EditorWidget> guard(ed);
    lang_->signatureHelp(ed, ed->cursor(), [this, gen, guard](const LanguageService::Signature &s) {
        if (gen != signatureGen_ || !guard) return;
        if (s.label.isEmpty()) {
            if (sig_) sig_->hide();
            return;
        }
        showSignature(guard, s);
    });
}

void CodeAssist::showSignature(EditorWidget *ed, const LanguageService::Signature &s) {
    ensureWidgets(ed);
    QString html;
    if (s.activeStart >= 0 && s.activeEnd > s.activeStart && s.activeEnd <= s.label.size())
        html = s.label.left(s.activeStart).toHtmlEscaped() + QStringLiteral("<b>") +
               s.label.mid(s.activeStart, s.activeEnd - s.activeStart).toHtmlEscaped() +
               QStringLiteral("</b>") + s.label.mid(s.activeEnd).toHtmlEscaped();
    else
        html = s.label.toHtmlEscaped();
    // Long signatures (netmiko's send_command runs to a dozen keywords) wrap
    // at the editor's width rather than running off it.
    sig_->setWordWrap(true);
    sig_->setText(html);
    sig_->setProperty("row", ed->cursor().row);
    sig_->setProperty("plain", s.label);
    const int maxW = std::max(200, ed->viewport()->width() - 8);
    const QFontMetrics fm(sig_->font());
    const int natural = fm.horizontalAdvance(s.label) + 2 * sig_->margin() + 2 * sig_->frameWidth() + 4;
    sig_->setFixedWidth(std::min(natural, maxW));
    sig_->setFixedHeight(sig_->heightForWidth(sig_->width()));
    // Above the caret's line, so it does not cover the completion list.
    const QRect caret = caretRect(ed);
    const int x = std::clamp(caret.left() - 40, 0, std::max(0, ed->viewport()->width() - sig_->width()));
    int y = caret.top() - sig_->height() - 2;
    if (y < 0) y = caret.bottom() + 2;
    sig_->move(x, y);
    sig_->show();
    sig_->raise();
}

void CodeAssist::hoverAt(EditorWidget *ed, const QPoint &viewportPos, const QPoint &globalPos) {
    const int gen = ++hoverGen_;
    const aced::Position p = ed->positionForPoint(viewportPos);
    if (p.row < 0 || p.row >= ed->document()->lineCount()) return;
    const std::string &line = ed->document()->line(p.row);
    // Only a name actually under the pointer: positionForPoint clamps a point
    // past the end of the line to its end.
    const bool onName = p.column < static_cast<int>(line.size()) && identByte(line[p.column]);
    const QString expr = onName ? MainWindow::expressionAt(line, p.column) : QString();

    // A diagnostic on the row comes first, whatever else there is.
    QStringList diagHtml, diagPlain;
    const auto docs = lang_->diagnosticsFor(ed);
    const bool dark =
        messagecolors::isDark(QToolTip::palette().color(QPalette::Active, QPalette::ToolTipBase));
    for (const auto &d : docs)
        if (d.range.start.row <= p.row && p.row <= d.range.end.row && d.severity <= 2) {
            const QString t = (d.severity == 1 ? tr("Error: %1") : tr("Warning: %1")).arg(d.message);
            diagPlain << t;
            diagHtml << QStringLiteral("<p style='color:%1'>%2</p>")
                            .arg((d.severity == 1 ? messagecolors::error(dark) : messagecolors::warning(dark)).name(),
                                 t.toHtmlEscaped());
        }
    QPointer<EditorWidget> guard(ed);
    const auto finish = [this, gen, guard, globalPos, diagHtml, diagPlain](const QString &html,
                                                                          const QString &plain) {
        if (gen != hoverGen_ || !guard) return;
        QStringList h = diagHtml, t = diagPlain;
        if (!html.isEmpty()) {
            h << html;
            t << plain;
        }
        if (h.isEmpty()) {
            QToolTip::hideText();
            lastHover_.clear();
            return;
        }
        showHover(guard, globalPos, h.join(QString()), t.join("\n"));
    };
    const auto docsHover = [this, guard, p, finish, onName] {
        if (!guard || !onName || !lang_->isReady()) {
            finish(QString(), QString());
            return;
        }
        lang_->hover(guard, p, [finish](const QString &text, bool markdown) {
            if (text.trimmed().isEmpty()) {
                finish(QString(), QString());
                return;
            }
            // Brief: the signature and the docstring's first paragraph. A
            // whole docstring (netmiko's send_command) fills the screen; F1
            // opens all of it in a window.
            const HoverDoc d = parseHover(text, markdown);
            finish(hoverHtml(d, true), hoverPlain(d, true));
        });
    };
    // Paused: the live value first, the documentation if it will not evaluate
    // here (a name from another frame, or not a value at all).
    DebugSession *session = session_ ? session_() : nullptr;
    if (!expr.isEmpty() && session && session->state() == DebugSession::State::Stopped) {
        session->evaluate(expr, frameId_(), "hover",
                           [expr, finish, docsHover](DebugSession::EvalResult r) {
            if (!r.ok) {
                docsHover();
                return;
            }
            QString value = r.result;
            if (value.size() > 1000) value = value.left(1000) + QStringLiteral("...");
            const QString plain = QStringLiteral("%1 = %2%3")
                                      .arg(expr, value, r.type.isEmpty() ? QString()
                                                                         : QStringLiteral("  (%1)").arg(r.type));
            const QString html =
                QStringLiteral("<p style='white-space:pre-wrap'><b>%1</b> = %2 <i>%3</i></p>")
                    .arg(expr.toHtmlEscaped(), value.toHtmlEscaped(), r.type.toHtmlEscaped());
            finish(html, plain);
        });
        return;
    }
    docsHover();
}

void CodeAssist::showHover(EditorWidget *ed, const QPoint &globalPos, const QString &html,
                           const QString &plain) {
    lastHover_ = plain;
    // QToolTip picks a narrow width for rich text, which breaks a signature
    // or a value every few words. Set one: the longest line, up to about 90
    // characters, then wrap.
    int longest = 0;
    for (const QString &l : plain.split(QLatin1Char('\n'))) longest = std::max(longest, int(l.size()));
    const QFontMetrics fm(QToolTip::font());
    const int width = std::min(longest, 90) * fm.horizontalAdvance(QLatin1Char('n')) + 16;
    QToolTip::showText(globalPos,
                       QStringLiteral("<table width=%1><tr><td>%2</td></tr></table>").arg(width).arg(html),
                       ed->viewport());
}
