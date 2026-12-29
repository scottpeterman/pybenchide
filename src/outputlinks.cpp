// src/outputlinks.cpp
#include "outputlinks.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTextBlock>

namespace {

// Longer lines are data, not tracebacks, and a progress bar rewrites its one
// line over and over.
constexpr int kMaxLine = 4000;

bool isNetworkPath(const QString &p) {
    return p.startsWith(QLatin1String("//")) || p.startsWith(QLatin1String("\\\\"));
}

}  // namespace

namespace outputlinks {

QVector<Link> find(const QString &line) {
    QVector<Link> out;
    if (line.size() > kMaxLine) return out;
    const auto add = [&](const QRegularExpressionMatch &m) {
        const int number = m.captured(2).toInt();  // 0 when it is out of range
        if (number < 1) return;
        const int start = int(m.capturedStart(1));
        out.append({m.captured(1), number - 1, start, int(m.capturedEnd(2)) - start});
    };
    if (line.contains(QLatin1String("File \""))) {
        static const QRegularExpression traceback(
            QStringLiteral(R"re(\bFile "([^"]+)", line ([0-9]+))re"));
        for (auto it = traceback.globalMatch(line); it.hasNext();) add(it.next());
    } else if (line.contains(QLatin1String(".py"))) {
        static const QRegularExpression leading(QStringLiteral(
            R"re(^\s*((?:[A-Za-z]:)?[^\s:"'<>|*?][^:"<>|*?]*\.pyw?):([0-9]+)(?=[:,\s]|$))re"));
        const auto m = leading.match(line);
        if (m.hasMatch()) add(m);
    }
    return out;
}

QString resolve(const QString &path, const QString &baseDir) {
    if (path.isEmpty() || path.startsWith(QLatin1Char('<'))) return {};
    if (isNetworkPath(path)) {
        const QString base = QDir::fromNativeSeparators(baseDir);
        if (!isNetworkPath(base) ||
            !QDir::cleanPath(QDir::fromNativeSeparators(path))
                 .startsWith(base.endsWith(QLatin1Char('/')) ? base : base + QLatin1Char('/'),
                             Qt::CaseInsensitive))
            return {};
        return QDir::cleanPath(path);
    }
    if (QFileInfo(path).isAbsolute()) return QDir::cleanPath(path);
    if (baseDir.isEmpty()) return {};
    return QDir::cleanPath(QDir(baseDir).filePath(path));
}

QString resolveRemote(const QString &path, const QString &baseDir, const QString &remoteRoot) {
    // Either system's paths, whichever this one is.
    const auto slashes = [](QString p) { return p.replace(QLatin1Char('\\'), QLatin1Char('/')); };
    static const QRegularExpression drive(QStringLiteral("^[A-Za-z]:/"));
    const QString p = slashes(path);
    const bool windows = drive.match(p).hasMatch();
    if (!windows && !p.startsWith(QLatin1Char('/'))) return resolve(path, baseDir);
    QString root = slashes(remoteRoot);
    if (!root.endsWith(QLatin1Char('/'))) root += QLatin1Char('/');
    if (!p.startsWith(root, windows ? Qt::CaseInsensitive : Qt::CaseSensitive)) return {};
    return resolve(p.mid(root.size()), baseDir);
}

}  // namespace outputlinks

OutputLinks::OutputLinks(QPlainTextEdit *view)
    : QSyntaxHighlighter(view->document()), view_(view) {
    view_->viewport()->setMouseTracking(true);
    view_->viewport()->installEventFilter(this);
}

void OutputLinks::setBaseDir(const QString &dir) {
    baseDir_ = dir;
    // Looked for again on each run: a file can have come or gone since.
    files_.clear();
}

void OutputLinks::setRemoteRoot(const QString &dir) {
    remoteRoot_ = dir;
    files_.clear();
}

void OutputLinks::setDark(bool dark) {
    if (dark_ == dark) return;
    dark_ = dark;
    rehighlight();
}

QString OutputLinks::fileFor(const QString &printed) const {
    const auto known = files_.constFind(printed);
    if (known != files_.cend()) return *known;
    QString p = remoteRoot_.isEmpty() ? outputlinks::resolve(printed, baseDir_)
                                      : outputlinks::resolveRemote(printed, baseDir_, remoteRoot_);
    if (!p.isEmpty() && !QFileInfo(p).isFile()) p.clear();
    if (files_.size() > 2000) files_.clear();
    files_.insert(printed, p);
    return p;
}

void OutputLinks::highlightBlock(const QString &text) {
    const auto links = outputlinks::find(text);
    if (links.isEmpty()) return;
    QTextCharFormat f;
    f.setForeground(dark_ ? QColor(0x6c, 0xb6, 0xff) : QColor(0x0b, 0x57, 0xd0));
    f.setFontUnderline(true);
    for (const auto &l : links)
        if (!fileFor(l.path).isEmpty()) setFormat(l.start, l.length, f);
}

bool OutputLinks::linkAt(const QPoint &pos, QString *path, int *row) const {
    const QTextCursor c = view_->cursorForPosition(pos);
    // The nearest position, however far off: past the end of a line, or
    // under the last one, is not on the text.
    const QRect r = view_->cursorRect(c);
    const int slack = view_->fontMetrics().horizontalAdvance(QLatin1Char('M'));
    if (pos.y() < r.top() || pos.y() > r.bottom() || std::abs(pos.x() - r.left()) > slack)
        return false;
    const int at = c.positionInBlock();
    for (const auto &l : outputlinks::find(c.block().text())) {
        if (at < l.start || at > l.start + l.length) continue;
        const QString file = fileFor(l.path);
        if (file.isEmpty()) continue;
        if (path) *path = file;
        if (row) *row = l.row;
        return true;
    }
    return false;
}

bool OutputLinks::eventFilter(QObject *watched, QEvent *event) {
    if (watched != view_->viewport()) return QSyntaxHighlighter::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::MouseMove: {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->buttons() == Qt::NoButton)
            view_->viewport()->setCursor(linkAt(me->position().toPoint(), nullptr, nullptr)
                                             ? Qt::PointingHandCursor
                                             : Qt::IBeamCursor);
        break;
    }
    case QEvent::MouseButtonPress: {
        auto *me = static_cast<QMouseEvent *>(event);
        pressed_ = me->position().toPoint();
        pressOnLink_ = me->button() == Qt::LeftButton && me->modifiers() == Qt::NoModifier &&
                       linkAt(pressed_, nullptr, nullptr);
        break;
    }
    case QEvent::MouseButtonRelease: {
        auto *me = static_cast<QMouseEvent *>(event);
        const QPoint p = me->position().toPoint();
        const bool click = pressOnLink_ && me->button() == Qt::LeftButton &&
                           (p - pressed_).manhattanLength() < QApplication::startDragDistance();
        pressOnLink_ = false;
        QString path;
        int row = 0;
        // Queued: the view finishes its own click first, or it would take the
        // focus back from the editor that opens.
        if (click && linkAt(p, &path, &row))
            QMetaObject::invokeMethod(
                this, [this, path, row] { Q_EMIT activated(path, row); }, Qt::QueuedConnection);
        break;
    }
    default:
        break;
    }
    return QSyntaxHighlighter::eventFilter(watched, event);
}
