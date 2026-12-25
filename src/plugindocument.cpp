// src/plugindocument.cpp
#include "plugindocument.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPageSize>
#include <QPdfWriter>
#include <QAbstractTextDocumentLayout>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextFrame>
#include <QToolButton>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

#include "fsutil.h"
#include "messagecolors.h"

namespace {

constexpr int kDeepest = 24;         // blocks inside blocks
constexpr int kTextWidth = 1000;     // past this a line is hard to follow
constexpr qint64 kImageBytes = 32 * 1024 * 1024;

// MOPView's colours, and dark ones to match.
struct Colors {
    const char *text, *muted, *accent, *heading, *head, *stripe, *border, *code, *codeBar, *inlineCode;
    const char *good, *goodBar, *warning, *warningBar, *danger, *dangerBar, *note, *noteBar;
};
constexpr Colors kLight{"#1f2933", "#5f6b7a", "#1f5f9e", "#12324f", "#eaf0f6", "#f7f9fb",
                        "#c5d0db", "#f3f5f8", "#8aa4bf", "#eaeef2", "#eef7f0", "#2f8a4a",
                        "#fdf6e7", "#c68a12", "#fbeeee", "#b83a3a", "#eef4fb", "#1f5f9e"};
constexpr Colors kDark{"#d5dae0", "#93a0ae", "#7ab3ec", "#a9cdf0", "#2c3947", "#23282e",
                       "#46515d", "#1b1f24", "#55718e", "#343b43", "#1d3325", "#4caf6d",
                       "#3a3018", "#d9a53a", "#3d2224", "#e06a6a", "#1e2f41", "#5b9bd8"};

// A file here, by its full path. A Windows share is another machine, which
// only looking at would send the user's name to.
bool isLocalPath(const QString &path) {
    return !path.startsWith(QLatin1String("//")) && !path.startsWith(QLatin1String("\\\\")) &&
           !path.startsWith(QLatin1Char(':')) && QDir::isAbsolutePath(path);
}

}  // namespace

// --- the HTML ----------------------------------------------------------------

struct PluginDocument::Html {
    const Colors &c;
    QString mono;
    double points;
    int width;   // for pictures
    bool paper;  // nothing to click but addresses
    QVector<Link> links;
    double scale;  // the screen's, so that a picture is as sharp as it is
    PictureCache *cache;
    PictureCache used;              // what the next one starts with
    QVector<QPixmap> images;        // "picture:N" in the HTML
    QHash<QString, int> imageAt;    // by path
    QString out;

    static QString esc(const QString &s) { return s.toHtmlEscaped(); }
    QString link(const Link &l) {
        if (paper) return l.kind == Link::Href ? esc(l.text) : QString();
        links << l;
        return QStringLiteral("link:%1").arg(links.size() - 1);
    }

    void inlines(const QJsonArray &runs) {
        for (const QJsonValue &v : runs) run(v);
    }

    void run(const QJsonValue &v) {
        if (v.isString()) {
            out += esc(v.toString());
            return;
        }
        const QJsonObject o = v.toObject();
        if (o.value("break").toBool()) {
            out += QStringLiteral("<br/>");
            return;
        }
        if (o.contains("image")) {
            if (image(o.value("image").toString())) return;
            out += QStringLiteral("<span style=\"color:%1\">[%2]</span>")
                       .arg(QLatin1String(c.muted), esc(o.value("text").toString(QStringLiteral("picture"))));
            return;
        }
        QString text = esc(o.value("text").toString());
        if (o.value("code").toBool())
            text = QStringLiteral("<span style=\"font-family:%1; background-color:%2; white-space:pre-wrap\">%3</span>")
                       .arg(mono, QLatin1String(c.inlineCode), text);
        if (o.value("bold").toBool()) text = "<b>" + text + "</b>";
        if (o.value("italic").toBool()) text = "<i>" + text + "</i>";
        if (o.value("strike").toBool()) text = "<s>" + text + "</s>";
        if (const QString href = o.value("link").toString(); !href.isEmpty())
            text = QStringLiteral("<a href=\"%1\" style=\"color:%2\">%3</a>")
                       .arg(link({Link::Href, href, {}, false}), QLatin1String(c.accent), text);
        out += text;
    }

    bool image(const QString &path) {
        if (!isLocalPath(path)) return false;
        if (!imageAt.contains(path)) {
            const QFileInfo fi(path);
            if (!fi.isFile() || fi.size() > kImageBytes) return false;
            const QString stamp = QStringLiteral("%1 %2 %3 %4").arg(fi.lastModified().toMSecsSinceEpoch())
                                      .arg(fi.size()).arg(width).arg(scale);
            PictureCache::Made made = cache ? cache->made.value(path) : PictureCache::Made();
            if (made.stamp != stamp) {
                QImageReader r(path);
                r.setAutoTransform(true);
                const QSize size = r.size();
                // In the screen's own dots, or each paint would scale it again.
                const double fit = size.isValid() ? std::min(1.0, double(width) / size.width()) : 1.0;
                const double by = std::min(1.0, fit * scale);
                if (size.isValid() && by < 1) r.setScaledSize((QSizeF(size) * by).toSize().expandedTo({1, 1}));
                QImage read = r.read();
                if (read.isNull()) return false;
                read.setDevicePixelRatio(by / fit);
                made = {stamp, QPixmap::fromImage(std::move(read))};
            }
            used.made.insert(path, made);
            imageAt.insert(path, int(images.size()));
            images << made.picture;
        }
        out += QStringLiteral("<img src=\"picture:%1\"/>").arg(imageAt.value(path));
        return true;
    }

    // A bar down the left of something, which is as near as a table gets.
    void barred(const char *bar, const char *back, const std::function<void()> &inside,
                const QString &after = QString()) {
        out += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                              "style=\"margin-top:6px; margin-bottom:12px\"><tr>"
                              "<td width=\"4\" bgcolor=\"%1\"></td>"
                              "<td bgcolor=\"%2\" style=\"padding:7px 12px 7px 12px\">")
                   .arg(QLatin1String(bar), QLatin1String(back));
        inside();
        out += QStringLiteral("</td>") + after + QStringLiteral("</tr></table>");
    }

    void blocks(const QJsonArray &all, int depth, bool close = false) {
        if (depth > kDeepest) return;
        for (int i = 0; i < all.size(); ++i)
            block(all.at(i).toObject(), depth, close || (depth > 0 && i == all.size() - 1));
    }

    // `close`: no space under it, as the last in its box or a list's line.
    void block(const QJsonObject &b, int depth, bool close) {
        const QString type = b.value("type").toString();
        if (type == QLatin1String("heading")) {
            const int level = std::clamp(b.value("level").toInt(1), 1, 6);
            static const double sizes[] = {1.75, 1.4, 1.17, 1.05, 1.0, 1.0};
            out += QStringLiteral("<p style=\"font-size:%1pt; font-weight:600; color:%2; "
                                  "margin-top:%3px; margin-bottom:8px\"><a name=\"%4\"></a>")
                       .arg(points * sizes[level - 1])
                       .arg(QLatin1String(c.heading))
                       .arg(level == 1 ? 6 : level == 2 ? 24 : 16)
                       .arg(esc(b.value("anchor").toString()));
            inlines(b.value("text").toArray());
            out += QStringLiteral("</p>");
        } else if (type == QLatin1String("paragraph")) {
            out += QStringLiteral("<p style=\"margin-top:0px; margin-bottom:%1px\">").arg(close ? 2 : 11);
            inlines(b.value("text").toArray());
            out += QStringLiteral("</p>");
        } else if (type == QLatin1String("code")) {
            const QString text = b.value("text").toString();
            const QString copy = paper ? QString() :
                QStringLiteral("<td bgcolor=\"%1\" align=\"right\" valign=\"top\" width=\"44\" "
                               "style=\"padding:5px 9px 5px 0px\"><a href=\"%2\" style=\"color:%3; "
                               "text-decoration:none; font-size:%4pt\">Copy</a></td>")
                    .arg(QLatin1String(c.code), link({Link::Copy, text, {}, false}),
                         QLatin1String(c.muted))
                    .arg(points * 0.85);
            barred(c.codeBar, c.code, [&] {
                out += QStringLiteral("<pre style=\"margin-top:0px; margin-bottom:0px; white-space:pre-wrap; "
                                      "font-family:%1\">%2</pre>").arg(mono, esc(text));
            }, copy);
        } else if (type == QLatin1String("quote")) {
            const QString tone = b.value("tone").toString();
            const auto inside = [&] { blocks(b.value("blocks").toArray(), depth + 1); };
            if (tone == QLatin1String("good")) barred(c.goodBar, c.good, inside);
            else if (tone == QLatin1String("warning")) barred(c.warningBar, c.warning, inside);
            else if (tone == QLatin1String("danger")) barred(c.dangerBar, c.danger, inside);
            else if (tone == QLatin1String("note")) barred(c.noteBar, c.note, inside);
            else barred(c.border, c.stripe, inside);
        } else if (type == QLatin1String("list")) {
            list(b, depth, close);
        } else if (type == QLatin1String("table")) {
            table(b);
        } else if (type == QLatin1String("rule")) {
            out += QStringLiteral("<hr/>");
        }
    }

    void list(const QJsonObject &b, int depth, bool close) {
        const QJsonArray items = b.value("items").toArray();
        const bool tasks = std::any_of(items.begin(), items.end(), [](const QJsonValue &i) {
            return i.toObject().value("checked").isBool();
        });
        const bool numbers = b.value("ordered").toBool();
        const QString under = QStringLiteral("margin-top:0px; margin-bottom:%1px").arg(close || depth ? 3 : 11);
        if (!tasks) {
            out += numbers ? QStringLiteral("<ol start=\"%1\" style=\"%2\">").arg(b.value("start").toInt(1)).arg(under)
                           : QStringLiteral("<ul style=\"%1\">").arg(under);
            for (const QJsonValue &i : items) {
                out += QStringLiteral("<li>");
                blocks(i.toObject().value("blocks").toArray(), depth + 1, true);
                out += QStringLiteral("</li>");
            }
            out += numbers ? QStringLiteral("</ol>") : QStringLiteral("</ul>");
            return;
        }
        // The box takes the bullet's place, and is a link to be clicked.
        out += QStringLiteral("<table cellspacing=\"0\" cellpadding=\"2\" style=\"margin-left:12px; %1\">").arg(under);
        for (const QJsonValue &v : items) {
            const QJsonObject i = v.toObject();
            const bool task = i.value("checked").isBool(), on = i.value("checked").toBool();
            out += QStringLiteral("<tr><td width=\"24\" valign=\"top\">");
            if (task)
                out += QStringLiteral("<a href=\"%1\" style=\"text-decoration:none; color:%2\">%3</a>")
                           .arg(link({Link::Check, {}, i.value("item"), !on}),
                                QLatin1String(on ? c.goodBar : c.text), on ? QChar(0x2611) : QChar(0x2610));
            else
                out += QChar(0x2022);
            out += on ? QStringLiteral("</td><td style=\"color:%1\">").arg(QLatin1String(c.muted))
                      : QStringLiteral("</td><td>");
            blocks(i.value("blocks").toArray(), depth + 1, true);
            out += QStringLiteral("</td></tr>");
        }
        out += QStringLiteral("</table>");
    }

    void table(const QJsonObject &b) {
        const QJsonArray align = b.value("align").toArray();
        const auto cells = [&](const QJsonArray &row, const char *tag, const char *back) {
            out += QStringLiteral("<tr>");
            for (int i = 0; i < row.size(); ++i) {
                const QString a = align.at(i).toString();
                out += QStringLiteral("<%1 align=\"%2\" valign=\"top\"%3 style=\"padding:5px 10px 5px 10px\">")
                           .arg(QLatin1String(tag),
                                a == QLatin1String("right") || a == QLatin1String("center")
                                    ? a : QStringLiteral("left"),
                                back ? QStringLiteral(" bgcolor=\"%1\"").arg(QLatin1String(back)) : QString());
                inlines(row.at(i).toArray());
                out += QStringLiteral("</%1>").arg(QLatin1String(tag));
            }
            out += QStringLiteral("</tr>");
        };
        out += QStringLiteral("<table width=\"100%\" border=\"1\" cellspacing=\"0\" cellpadding=\"0\" "
                              "style=\"border-collapse:collapse; border-style:solid; border-color:%1; "
                              "margin-top:8px; margin-bottom:14px\">").arg(QLatin1String(c.border));
        out += QStringLiteral("<thead>");
        cells(b.value("header").toArray(), "th", c.head);
        out += QStringLiteral("</thead>");
        const QJsonArray rows = b.value("rows").toArray();
        for (int i = 0; i < rows.size(); ++i) cells(rows.at(i).toArray(), "td", i % 2 ? c.stripe : nullptr);
        out += QStringLiteral("</table>");
    }

    static Html make(const QJsonArray &all, const QFont &code, bool dark, int width,
                     double scale, PictureCache *cache, bool paper = false) {
        // Quoted: a family can have a space in it.
        QString family = code.family();
        family.remove(QLatin1Char('\'')).remove(QLatin1Char('"')).remove(QLatin1Char(';'));
        Html h{dark ? kDark : kLight, "'" + esc(family) + "',monospace", QFontInfo(code).pointSizeF(),
               std::max(width, 200), paper, {}, scale, cache, {}, {}, {}, {}};
        h.out = QStringLiteral("<body style=\"color:%1\">").arg(QLatin1String(h.c.text));
        h.blocks(all, 0);
        h.out += QStringLiteral("</body>");
        return h;
    }
    void into(QTextDocument *doc) const {
        QFont f = QApplication::font();
        f.setPointSizeF(points);
        doc->setDefaultFont(f);
        doc->setHtml(out);
    }
};

// --- the widget ----------------------------------------------------------------

namespace {
QVariant picture(const QVector<QPixmap> &images, const QUrl &url) {
    bool ok = false;
    const int n = url.path().toInt(&ok);
    return ok && url.scheme() == QLatin1String("picture") && n >= 0 && n < images.size()
               ? QVariant(images.at(n))
               : QVariant();
}

// Neither fetches anything: a picture is one that was read already, or none.
class View : public QTextBrowser {
public:
    View(const QVector<QPixmap> *images, QWidget *parent) : QTextBrowser(parent), images_(images) {}
    QVariant loadResource(int, const QUrl &url) override { return picture(*images_, url); }

private:
    const QVector<QPixmap> *images_;
};
class Paper : public QTextDocument {
public:
    explicit Paper(const QVector<QPixmap> *images) : images_(images) {}

protected:
    QVariant loadResource(int, const QUrl &url) override { return picture(*images_, url); }

private:
    const QVector<QPixmap> *images_;
};
}  // namespace

PluginDocument::PluginDocument(QWidget *parent) : QWidget(parent), view_(new View(&images_, this)) {
    auto *col = new QVBoxLayout(this);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    findRow_ = new QWidget(this);
    auto *row = new QHBoxLayout(findRow_);
    row->setContentsMargins(6, 3, 6, 3);
    find_ = new QLineEdit(findRow_);
    find_->setObjectName("documentFind");
    find_->setPlaceholderText(tr("Find"));
    find_->setMaximumWidth(320);
    find_->installEventFilter(this);
    findSays_ = new QLabel(findRow_);
    findSays_->setObjectName("documentFindSays");
    auto *close = new QToolButton(findRow_);
    close->setText(QStringLiteral("\u2715"));
    close->setAutoRaise(true);
    close->setToolTip(tr("Close (Esc)"));
    row->addWidget(find_, 1);
    row->addWidget(findSays_);
    row->addStretch(1);
    row->addWidget(close);
    findRow_->hide();
    col->addWidget(findRow_);

    view_->setObjectName("documentView");
    view_->setOpenLinks(false);
    view_->setFrameShape(QFrame::NoFrame);
    // Always there: coming and going it changes the width, and so what the
    // pictures have to fit, each time the page is drawn.
    view_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    view_->viewport()->installEventFilter(this);
    view_->installEventFilter(this);
    col->addWidget(view_, 1);
    setFocusProxy(view_);

    resized_.setSingleShot(true);
    resized_.setInterval(150);
    connect(&resized_, &QTimer::timeout, this, [this] {
        if (pictureWidth() != drawnFor_) render();
    });
    connect(view_, &QTextBrowser::anchorClicked, this, [this](const QUrl &u) {
        if (u.scheme() == QLatin1String("link")) follow(u.path().toInt());
    });
    connect(view_, &QWidget::customContextMenuRequested, this, [this](const QPoint &p) {
        const std::unique_ptr<QMenu> menu(buildMenu(p));
        menu->exec(view_->viewport()->mapToGlobal(p));
    });
    connect(find_, &QLineEdit::textChanged, this, [this] {
        // From where the last match began, so typing on stays on it.
        QTextCursor c = view_->textCursor();
        c.setPosition(c.selectionStart());
        view_->setTextCursor(c);
        findNext();
    });
    connect(close, &QToolButton::clicked, this, [this] {
        findRow_->hide();
        view_->setFocus(Qt::OtherFocusReason);
    });
}

void PluginDocument::setBlocks(const QJsonArray &blocks) {
    blocks_ = blocks;
    render();
}

void PluginDocument::setLook(const QFont &code, bool dark) {
    if (code == code_ && dark == dark_) return;
    code_ = code;
    dark_ = dark;
    render();
}

int PluginDocument::pictureWidth() const {
    return std::min(view_->viewport()->width() - 60, kTextWidth);
}

void PluginDocument::render() {
    QScrollBar *bar = view_->verticalScrollBar();
    // The place by its paragraph: another font or width moves every pixel.
    const auto topOf = [this](const QTextBlock &b) {
        return int(view_->document()->documentLayout()->blockBoundingRect(b).top());
    };
    const bool atTop = bar->value() == 0;
    const QTextBlock first = view_->cursorForPosition(QPoint(view_->viewport()->width() / 2, 0)).block();
    const int block = first.blockNumber(), into = bar->value() - topOf(first);
    drawnFor_ = pictureWidth();
    const Html h = Html::make(blocks_, code_, dark_, drawnFor_, devicePixelRatioF(), &cache_);
    ++timesDrawn_;
    links_ = h.links;
    images_ = h.images;
    cache_ = h.used;
    view_->document()->clear();
    h.into(view_->document());
    layOut();
    // Filling it leaves the cursor at the end, and being shown scrolls to it.
    view_->moveCursor(QTextCursor::Start);
    QTextBlock now = view_->document()->findBlockByNumber(block);
    if (!now.isValid()) now = view_->document()->lastBlock();
    bar->setValue(atTop ? 0 : topOf(now) + into);
}

void PluginDocument::layOut() {
    QTextFrame *root = view_->document()->rootFrame();
    QTextFrameFormat f = root->frameFormat();
    const int side = std::max(20, (view_->viewport()->width() - kTextWidth) / 2);
    if (int(f.leftMargin()) == side) return;
    f.setMargin(side);
    f.setTopMargin(16);
    f.setBottomMargin(40);
    root->setFrameFormat(f);
}

void PluginDocument::scrollTo(const QString &anchor) {
    if (anchor.isEmpty()) view_->verticalScrollBar()->setValue(0);
    else view_->scrollToAnchor(anchor);
}

void PluginDocument::follow(int n) {
    if (n < 0 || n >= links_.size()) return;
    const Link l = links_.at(n);
    if (l.kind == Link::Copy) {
        QApplication::clipboard()->setText(l.text);
        QToolTip::showText(QCursor::pos(), tr("Copied"), view_);
    } else if (l.kind == Link::Check) {
        Q_EMIT itemChecked(l.item, l.on);
    } else if (l.text.startsWith(QLatin1Char('#'))) {
        scrollTo(QUrl::fromPercentEncoding(l.text.mid(1).toUtf8()));
    } else {
        Q_EMIT linkActivated(l.text);
    }
}

int PluginDocument::linkAt(const QPoint &pos) const {
    const QUrl u(view_->anchorAt(pos));
    return u.scheme() == QLatin1String("link") ? u.path().toInt() : -1;
}

QMenu *PluginDocument::buildMenu(const QPoint &pos) {
    auto *menu = new QMenu(this);
    QAction *copy = menu->addAction(tr("Copy"), view_, &QTextBrowser::copy);
    copy->setObjectName("documentCopy");
    copy->setEnabled(view_->textCursor().hasSelection());
    const int n = linkAt(pos);
    if (n >= 0 && n < links_.size() && links_.at(n).kind == Link::Href)
        menu->addAction(tr("Copy Link"), this, [href = links_.at(n).text] {
            QApplication::clipboard()->setText(href);
        })->setObjectName("documentCopyLink");
    menu->addAction(tr("Select All"), view_, &QTextBrowser::selectAll)->setObjectName("documentSelectAll");
    menu->addSeparator();
    menu->addAction(tr("Find..."), this, &PluginDocument::showFind)->setObjectName("documentFindAction");
    menu->addAction(tr("Save as PDF..."), this, [this] {
        QString path = QFileDialog::getSaveFileName(this, tr("Save as PDF"), QString(), tr("PDF files (*.pdf)"));
        if (path.isEmpty()) return;
        if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".pdf");
        QString why;
        if (!savePdf(path, &why)) QToolTip::showText(QCursor::pos(), why, view_);
    })->setObjectName("documentPdf");
    return menu;
}

// --- find ----------------------------------------------------------------------

void PluginDocument::showFind() {
    findRow_->show();
    if (const QString t = view_->textCursor().selectedText(); !t.isEmpty() && t.size() < 100 &&
                                                              !t.contains(QChar::ParagraphSeparator))
        find_->setText(t);
    find_->setFocus(Qt::ShortcutFocusReason);
    find_->selectAll();
}

bool PluginDocument::findNext(bool backwards) {
    const QString what = find_->text();
    if (what.isEmpty()) {
        findSays_->clear();
        return false;
    }
    const QTextDocument::FindFlags flags =
        backwards ? QTextDocument::FindBackward : QTextDocument::FindFlags();
    bool found = view_->find(what, flags);
    if (!found) {  // round from the other end
        const QTextCursor was = view_->textCursor();
        QTextCursor c = was;
        c.movePosition(backwards ? QTextCursor::End : QTextCursor::Start);
        view_->setTextCursor(c);
        found = view_->find(what, flags);
        if (!found) view_->setTextCursor(was);
    }
    findSays_->setText(found ? QString() : tr("Not found"));
    findSays_->setStyleSheet(messagecolors::errorStyle(palette()));
    return found;
}

// --- on paper --------------------------------------------------------------------

bool PluginDocument::savePdf(const QString &path, QString *error) {
    // Paper is white, whatever the window is.
    QFont f = code_;
    f.setPointSizeF(10);
    const Html h = Html::make(blocks_, f, false, 640, 2, nullptr, true);
    Paper doc(&h.images);
    h.into(&doc);
    // Beside it first: a failure half way leaves the old one.
    const QString part = path + QStringLiteral(".part");
    {
        QPdfWriter pdf(part);
        pdf.setPageSize(QPageSize(QLocale().measurementSystem() == QLocale::ImperialUSSystem
                                      ? QPageSize::Letter : QPageSize::A4));
        pdf.setCreator(QStringLiteral("PyBenchIDE"));
        doc.print(&pdf);
    }
    QFile made(part);
    if (made.size() > 0 && made.open(QIODevice::ReadOnly) &&
        fsutil::saveFileAtomically(path, made.readAll(), error)) {
        made.close();
        made.remove();
        return true;
    }
    made.close();
    made.remove();
    if (error && error->isEmpty()) *error = tr("cannot write %1").arg(QDir::toNativeSeparators(path));
    return false;
}

bool PluginDocument::eventFilter(QObject *watched, QEvent *event) {
    if (watched == view_->viewport()) {
        if (event->type() == QEvent::Resize) {
            QMetaObject::invokeMethod(this, [this] { layOut(); }, Qt::QueuedConnection);
            if (!images_.isEmpty() && pictureWidth() != drawnFor_) resized_.start();
        } else if (event->type() == QEvent::ToolTip) {
            // Where a link goes, which its text need not say.
            const int n = linkAt(static_cast<QHelpEvent *>(event)->pos());
            if (n >= 0 && n < links_.size() && links_.at(n).kind == Link::Href)
                QToolTip::showText(static_cast<QHelpEvent *>(event)->globalPos(),
                                   "<span style='white-space:pre'>" + links_.at(n).text.left(400).toHtmlEscaped() + "</span>", view_);
            else
                QToolTip::hideText();
            return true;
        }
    } else if (event->type() == QEvent::KeyPress) {
        const auto *k = static_cast<QKeyEvent *>(event);
        if (k->key() == Qt::Key_Escape && findRow_->isVisible()) {
            findRow_->hide();
            view_->setFocus(Qt::OtherFocusReason);
            return true;
        }
        if (watched == find_ && (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter)) {
            findNext(k->modifiers() & Qt::ShiftModifier);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
